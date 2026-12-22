#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include "btBulletDynamicsCommon.h"
#include "BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "../src/physics/mesh_hull_source.hpp"
#include "../src/physics/physics_world_snapshot.hpp"
#include "../src/physics/playback_constraint.hpp"
#include "../src/plugins/physics_solver_registry.hpp"

#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace allocation_probe {
thread_local bool enabled = false;
thread_local std::size_t calls = 0, bytes = 0;
}

// This executable counts C++ new calls, excluding Bullet's aligned allocator.
void* operator new(std::size_t size) {
    if (void* memory = std::malloc(size ? size : 1)) {
        if (allocation_probe::enabled) {
            ++allocation_probe::calls;
            allocation_probe::bytes += size;
        }
        return memory;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

int gFailures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

struct MockWorldState {
    std::vector<MmsPhysicsBodyV1> bodies;
    int stepCount = 0;
    int softCount = 0;
};

struct MockInspector {
    int createdCount = 0;
    int destroyedCount = 0, rigidSteps = 0, softSteps = 0;
    bool supportsSoft = false, rejectSoft = false;
    uint32_t lastNodes = 0, lastAnchors = 0;
    float lastPinnedX = 0.f;
    uint32_t lastBodyCount = 0;
    uint32_t lastKinematicCount = 0;
    uint32_t lastDynamicCount = 0;
    float lastKinematicMassSum = 0.f;
    float lastDynamicMassSum = 0.f;
    bool rejectSteps = false;
    float displacement = 1.f;
    std::vector<MmsPhysicsStateV1>* recordedInput = nullptr;
};

MmsResult MMS_CALL MockCreate(void*, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* outWorld) noexcept {
    if (!scene || !outWorld) return MMS_E_ARGUMENT;
    auto* state = new MockWorldState();
    if (scene->bodyCount) state->bodies.assign(scene->bodies, scene->bodies + scene->bodyCount);
    *outWorld = reinterpret_cast<MmsPhysicsWorld>(state);
    return MMS_OK;
}

MmsResult MMS_CALL MockStep(void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) noexcept {
    auto& inspector = *static_cast<MockInspector*>(user);
    if (inspector.rejectSteps) return MMS_E_FAILED;
    auto* state = reinterpret_cast<MockWorldState*>(world);
    if (!state || !step || step->stateCount != state->bodies.size()) return MMS_E_ARGUMENT;
    if (inspector.recordedInput)
        inspector.recordedInput->assign(step->input, step->input + step->stateCount);
    ++state->stepCount;
    ++inspector.rigidSteps;
    for (uint32_t i = 0; i < step->stateCount; ++i) {
        step->output[i] = step->input[i];
        if (state->bodies[i].motion == MMS_PHYSICS_MOTION_DYNAMIC) {
            step->output[i].world[12] += inspector.displacement;
        }
    }
    return MMS_OK;
}

MmsResult MMS_CALL MockSoft(void* user, MmsPhysicsWorld world, const MmsPhysicsSoftStepV1* step) noexcept {
    auto& inspector = *static_cast<MockInspector*>(user);
    auto& state = *reinterpret_cast<MockWorldState*>(world);
    Check(state.bodies.empty() || state.stepCount == state.softCount + 1,
          "each soft callback follows a rigid step on the same world");
    ++state.softCount;
    ++inspector.softSteps;
    inspector.lastNodes = step->nodeCount;
    inspector.lastAnchors = step->anchorCount;
    inspector.lastPinnedX = step->nodes[0].predicted[0];
    for (uint32_t i = 0; i < step->nodeCount; ++i) {
        auto* position = step->positions[i].position;
        std::memcpy(position, step->nodes[i].predicted, 3 * sizeof(float));
        if (step->nodes[i].inverseMass > 0) position[0] += inspector.displacement * .01f;
    }
    for (uint32_t i = 0; i < step->anchorCount; ++i)
        step->anchorReactions[i].impulse[0] = inspector.displacement;
    if (inspector.rejectSoft) step->positions[0].position[0] += 10.f;
    return MMS_OK;
}

void MMS_CALL MockDestroy(void* user, MmsPhysicsWorld world) noexcept {
    ++static_cast<MockInspector*>(user)->destroyedCount;
    delete reinterpret_cast<MockWorldState*>(world);
}

MmsResult MMS_CALL InspectCreate(void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* outWorld) noexcept {
    auto* insp = static_cast<MockInspector*>(user);
    ++insp->createdCount;
    insp->lastBodyCount = scene->bodyCount;
    insp->lastKinematicCount = 0;
    insp->lastDynamicCount = 0;
    insp->lastKinematicMassSum = 0.f;
    insp->lastDynamicMassSum = 0.f;
    for (uint32_t i = 0; i < scene->bodyCount; ++i) {
        if (scene->bodies[i].motion == MMS_PHYSICS_MOTION_KINEMATIC) {
            ++insp->lastKinematicCount;
            insp->lastKinematicMassSum += scene->bodies[i].mass;
        } else if (scene->bodies[i].motion == MMS_PHYSICS_MOTION_DYNAMIC) {
            ++insp->lastDynamicCount;
            insp->lastDynamicMassSum += scene->bodies[i].mass;
        }
    }
    return MockCreate(user, scene, outWorld);
}

struct RegisteredMock {
    MockInspector inspector;
    MmsHandle handle = 0;
    explicit RegisteredMock(float displacement = 1.f, bool supportsSoft = false) {
        inspector.displacement = displacement;
        inspector.supportsSoft = supportsSoft;
        Register();
    }
    void Register() {
        MmsPhysicsSolverV1 table{};
        table.h = {sizeof(table), 1, 0};
        table.capabilities = MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_KINEMATIC | MMS_PHYSICS_CAP_SPRING_6DOF;
        table.user = &inspector;
        table.create = InspectCreate;
        table.step = MockStep;
        table.destroy = MockDestroy;
        if (inspector.supportsSoft) {
            table.capabilities |= MMS_PHYSICS_CAP_SOFT_BODY;
            table.stepSoftWorld = MockSoft;
        }
        Check(mikumikustudio::physics_solver::Register(this, &table, &handle, L"HybridScratchMock") == MMS_OK,
              "register scratch mock");
    }
    void Unregister() {
        if (handle) {
            Check(mikumikustudio::physics_solver::Unregister(this, handle) == MMS_OK, "unregister scratch mock");
            handle = 0;
        }
    }
    ~RegisteredMock() { Unregister(); }
};

struct Fixture {
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    mikumikustudio::DynamicsWorld world{&dispatcher, &broadphase, &solver, &config};
    btSphereShape shape{.5f};
    std::vector<std::unique_ptr<btRigidBody>> bodies;
    std::vector<mikumikustudio::mesh_hull_source::RigidBinding> bindings;
    std::vector<mikumikustudio::mesh_hull_source::Model> models;

    explicit Fixture(std::size_t count) : bindings(count), models(count) {
        world.setGravity(btVector3(0, 0, 0));
        btVector3 inertia;
        shape.calculateLocalInertia(1.f, inertia);
        for (std::size_t i = 0; i < count; ++i) {
            auto body = std::make_unique<btRigidBody>(btRigidBody::btRigidBodyConstructionInfo(1.f, nullptr, &shape, inertia));
            btTransform transform;
            transform.setIdentity();
            transform.setOrigin(btVector3(0, 10, btScalar(i * 4)));
            body->setCenterOfMassTransform(transform);
            body->setActivationState(DISABLE_DEACTIVATION);
            world.addRigidBody(body.get());
            bindings[i].body = body.get();
            models[i].modelIdentity = (std::uint64_t{1} << 48) + i;
            models[i].rigids = &bindings[i];
            models[i].rigidCount = 1;
            bodies.push_back(std::move(body));
        }
    }
    void Step() { world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f); }
    float X(std::size_t i) const { return bodies[i]->getWorldTransform().getOrigin().x(); }
    void ExpectStep(std::initializer_list<float> displacements, const char* message) {
        std::vector<float> before;
        for (std::size_t i = 0; i < displacements.size(); ++i) before.push_back(X(i));
        Step();
        std::size_t i = 0;
        for (float displacement : displacements) {
            Check(std::fabs(X(i) - before[i] - displacement) < 1e-5f, message);
            ++i;
        }
    }
    ~Fixture() {
        mikumikustudio::physics_backend::Release(world);
        for (auto& body : bodies) world.removeRigidBody(body.get());
    }
};

struct Cloth {
    mikumikustudio::DynamicsWorld& world;
    btVector3 points[3];
    btScalar masses[3]{0, 1, 1};
    btSoftBody body;
    Cloth(Fixture& scene, float x, btRigidBody* anchor, bool triangle = false)
        : world(scene.world), points{btVector3(x, 20, 0), btVector3(x + 1, 20, 0), btVector3(x, 20, 1)},
          body(&world.getWorldInfo(), triangle ? 3 : 2, points, masses) {
        body.appendLink(0, 1);
        if (triangle) {
            body.appendLink(1, 2);
            body.appendLink(2, 0);
            body.appendFace(0, 1, 2);
        }
        if (anchor) body.appendAnchor(1, anchor);
        world.addSoftBody(&body);
    }
    ~Cloth() { world.removeSoftBody(&body); }
};

void ClearAssignmentsTick(btDynamicsWorld*, btScalar) { mikumikustudio::physics_backend::ClearModelSolvers(); }

void TestHybridSoftRouting() {
    using namespace mikumikustudio;
    RegisteredMock first(1.f, true), second(2.f, true);
    auto& a = first.inspector;
    auto& b = second.inspector;
    Fixture scene(2);
    mesh_hull_source::Scope source(scene.models);
    Cloth left(scene, -5.f, scene.bodies[0].get()), right(scene, 5.f, scene.bodies[1].get());
    const auto model = scene.models[1].modelIdentity;
    Check(physics_solver::SelectFromHost(first.handle) == MMS_OK, "select global soft solver");
    scene.Step();
    scene.Step();
    Check(a.createdCount == 1 && a.rigidSteps == 2 && a.softSteps == 2 && a.lastNodes == 4 &&
          a.lastAnchors == 2, "global solver handles both cloths in one batch per step");
    physics_backend::SetModelSolver(model, first.handle);
    scene.Step();
    scene.Step();
    Check(a.createdCount == 2 && a.destroyedCount == 1 && a.rigidSteps == 4 && a.softSteps == 4 &&
          a.lastNodes == 4 && a.lastAnchors == 2 && left.body.m_nodes[1].m_x.x() > -4.f &&
          right.body.m_nodes[1].m_x.x() > 6.f, "explicit global assignment preserves soft batches and node writes");
    Check(scene.bodies[0]->getLinearVelocity().x() == 4.f && scene.bodies[1]->getLinearVelocity().x() == 4.f,
          "each anchor reaction reaches its dynamic body exactly once");

    physics_backend::SetModelSolver(model, second.handle);
    scene.ExpectStep({1, 2}, "separate rigid worlds advance once");
    Check(a.softSteps == 5 && b.softSteps == 1 && a.lastNodes == 2 && b.lastNodes == 2 &&
          a.lastPinnedX == -5.f && b.lastPinnedX == 5.f && a.lastAnchors == 1 && b.lastAnchors == 1,
          "different solvers only see their own nodes and anchors");
    Check(scene.bodies[0]->getLinearVelocity().x() == 5.f && scene.bodies[1]->getLinearVelocity().x() == 6.f,
          "split-world reactions use the matching rigid targets");
    b.rejectSoft = true;
    scene.ExpectStep({1, 2}, "soft rejection preserves both accepted rigid steps");
    Check(a.createdCount == 3 && a.destroyedCount == 2 && b.destroyedCount == 1 &&
          right.body.m_nodes[0].m_x.x() == 5.f, "invalid soft output retires only the offending world");
    b.rejectSoft = false;
    scene.Step();
    Check(a.createdCount == 3 && b.createdCount == 2 && b.softSteps == 3, "recreate rejected world on demand");
    b.rejectSteps = true;
    scene.Step();
    Check(a.softSteps == 8 && b.softSteps == 3 && b.destroyedCount == 2,
          "failed rigid owner uses Bullet while the other solver still receives soft input");
    physics_backend::SetModelSolver(model, physics_backend::kModelSolverBuiltin);
    scene.Step();
    Check(a.softSteps == 9 && a.lastNodes == 2 && a.lastPinnedX == -5.f && b.softSteps == 3,
          "a builtin model keeps native cloth without suppressing the successful external world");
    scene.world.setInternalTickCallback(ClearAssignmentsTick);
    scene.Step();
    scene.world.setInternalTickCallback(nullptr);
    Check(a.softSteps == 10 && !physics_backend::HasHybridAssignments(),
          "the in-flight soft batch survives assignment removal during the builtin tick");
    Check(physics_solver::SelectFromHost(0) == MMS_OK && a.destroyedCount == a.createdCount &&
          b.destroyedCount == b.createdCount, "all soft sessions destroyed exactly once on switch");
}

void TestCoupledSoftFallback() {
    using namespace mikumikustudio;
    RegisteredMock first(1.f, true), second(2.f, true);
    Fixture scene(2);
    mesh_hull_source::Scope source(scene.models);
    Cloth left(scene, -5.f, scene.bodies[0].get()), right(scene, 5.f, scene.bodies[1].get(), true);
    physics_backend::SetModelSolver(scene.models[0].modelIdentity, first.handle);
    physics_backend::SetModelSolver(scene.models[1].modelIdentity, second.handle);
    // Inject a deterministic vertex/triangle contact after broadphase dispatch.
    scene.world.setInternalTickCallback([](btDynamicsWorld* base, btScalar) {
        const auto& cloth = static_cast<DynamicsWorld*>(base)->getSoftBodyArray();
        btSoftBody::SContact contact{};
        contact.m_node = &cloth[0]->m_nodes[1];
        contact.m_face = &cloth[1]->m_faces[0];
        contact.m_weights = btVector3(1, 0, 0);
        contact.m_normal = btVector3(0, 1, 0);
        cloth[0]->m_scontacts.push_back(contact);
    });
    scene.ExpectStep({1, 2}, "coupled cloth fallback keeps both accepted rigid steps");
    scene.world.setInternalTickCallback(nullptr);
    Check(!first.inspector.softSteps && !second.inspector.softSteps &&
          first.inspector.destroyedCount == 1 && second.inspector.destroyedCount == 1,
          "a contact spanning two soft worlds stays native and invalidates their private histories");
    scene.Step();
    Check(first.inspector.softSteps == 1 && second.inspector.softSteps == 1 &&
          first.inspector.createdCount == 2 && second.inspector.createdCount == 2,
          "separated cloth resumes on fresh worlds");
    physics_backend::ClearModelSolvers();
}

void TestSoftOnlyAssignment() {
    using namespace mikumikustudio;
    RegisteredMock solver(1.f, true);
    Fixture scene(0);
    Cloth cloth(scene, 1.f, nullptr);
    auto source = std::make_unique<mdl::ModelRecord>();
    source->displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
    auto copy = std::make_unique<mdl::ModelRecord>(*source);
    cloth.body.setUserPointer(copy.get());
    const mdl::ModelRecord* models[] = {copy.get()};
    physics_backend::LiveModelScope live(models, 1);
    const auto id = mdl::KeyPoolIdentity(source->displayKeys);
    physics_backend::SetModelSolver(id, solver.handle);
    scene.Step();
    scene.Step();
    const auto& info = solver.inspector;
    Check(info.createdCount == 1 && info.lastBodyCount == 0 && info.rigidSteps == 0 &&
          info.softSteps == 2 && info.lastAnchors == 0 && cloth.body.m_nodes[1].m_x.x() > 2.f,
          "a cloth-only offline model copy uses its assigned empty rigid world");
    int unrelated = 0;
    cloth.body.setUserPointer(&unrelated);
    scene.Step();
    Check(info.destroyedCount == 1 && info.softSteps == 2, "a foreign pointer cannot identify a model");
    cloth.body.setUserPointer(copy.get());
    scene.Step();
    Check(info.createdCount == 2 && info.softSteps == 3, "a restored model binding creates a fresh soft world");
    physics_backend::SetModelSolver(id, physics_backend::kModelSolverBuiltin);
    scene.Step();
    Check(info.destroyedCount == 2 && info.softSteps == 3, "cloth-only builtin switch retires its soft world");
    physics_backend::ClearModelSolvers();
    cloth.body.setUserPointer(nullptr);
    mdl::KeyPoolDestroy(source->displayKeys);
}

void TestHybridSoftMembership() {
    using namespace mikumikustudio;
    RegisteredMock first(1.f, true), second(2.f, true);
    const auto& a = first.inspector;
    const auto& b = second.inspector;
    Fixture scene(1);
    auto records = std::make_unique<mdl::ModelRecord[]>(2);
    mdl::RigidRecord rigid{};
    rigid.body = scene.bodies[0].get();
    records[0].rigidTable = &rigid;
    records[0].rigidCount = 1;
    records[0].displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
    records[1].displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
    const mdl::ModelRecord* models[] = {&records[0], &records[1]};
    physics_backend::LiveModelScope live(models, 2);
    Cloth left(scene, -5.f, nullptr), right(scene, 5.f, nullptr);
    left.body.setUserPointer(&records[0]);
    right.body.setUserPointer(&records[1]);
    const auto generation = scene.world.TopologyGeneration();
    Check(physics_solver::SelectFromHost(second.handle) == MMS_OK, "select global cloth owner");
    physics_backend::SetModelSolver(mdl::KeyPoolIdentity(records[0].displayKeys), first.handle);
    scene.ExpectStep({1}, "explicit rigid owner stays fixed");
    Check(a.createdCount == 1 && b.createdCount == 1 && a.lastPinnedX == -5.f && b.lastPinnedX == 5.f,
          "each cloth starts with its own history");

    left.body.setUserPointer(&records[1]);
    right.body.setUserPointer(&records[0]);
    scene.ExpectStep({1}, "swapping cloth bindings preserves rigid routing");
    Check(a.createdCount == 2 && b.createdCount == 2 && a.destroyedCount == 1 && b.destroyedCount == 1 &&
          a.lastPinnedX == 5.f && b.lastPinnedX == -5.f,
          "same-size node replacements retire both private histories");
    right.body.setUserPointer(&records[1]);
    scene.ExpectStep({1}, "rigid owner survives an empty cloth batch");
    Check(a.createdCount == 3 && a.destroyedCount == 2 && a.softSteps == 2 &&
          b.createdCount == 3 && b.destroyedCount == 2 && b.lastNodes == 4,
          "removing the final cloth resets the continuing rigid world");

    Check(physics_solver::SelectFromHost(first.handle) == MMS_OK, "merge the global cloth batch");
    scene.ExpectStep({1}, "merged cloth shares a fresh world with the rigid step");
    scene.ExpectStep({1}, "stable merged cloth preserves the world");
    Check(scene.world.TopologyGeneration() == generation && a.createdCount == 4 && a.destroyedCount == 3 &&
          a.softSteps == 4 && a.lastNodes == 4 && b.destroyedCount == 3 && b.softSteps == 3,
          "global routing changes reset node history exactly once without a topology edit");
    physics_backend::ClearModelSolvers();
    Check(physics_solver::SelectFromHost(0) == MMS_OK && a.destroyedCount == a.createdCount,
          "release the merged world exactly once");
    mdl::KeyPoolDestroy(records[0].displayKeys);
    mdl::KeyPoolDestroy(records[1].displayKeys);
}

void TestPassiveJointRouting() {
    using namespace mikumikustudio;
    RegisteredMock solver(2.f);
    Fixture scene(3);
    mesh_hull_source::Scope source(scene.models);
    auto& a = *scene.bodies[0];
    auto& b = *scene.bodies[1];
    const int flags = a.getCollisionFlags();
    a.setCollisionFlags(flags | btCollisionObject::CF_KINEMATIC_OBJECT);
    b.setCollisionFlags(b.getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
    btPoint2PointConstraint point(a, b, btVector3(0,0,2), btVector3(0,0,-2));
    scene.world.addConstraint(&point);
    Check(physics_solver::SelectFromHost(solver.handle) == MMS_OK, "select global joint solver");
    scene.ExpectStep({0, 0, 2}, "a passive point joint does not block the global solver");
    physics_backend::SetModelSolver(scene.models[2].modelIdentity, solver.handle);
    scene.ExpectStep({0, 0, 2}, "explicit global assignment keeps the same passive joint behavior");
    Check(solver.inspector.rigidSteps == 2, "both routes ran the external solver");

    std::vector<MmsPhysicsBodyV1> bodies;
    std::vector<MmsPhysicsStateV1> states;
    std::vector<MmsPhysicsJointV1> joints;
    std::vector<const btRigidBody*> native;
    const auto capture = [&] {
        return physics_backend::CaptureRigidWorld(scene.world, bodies, states, joints, native, 3, 1);
    };
    Check(capture() == MMS_E_UNSUPPORTED, "full snapshots still reject unsupported passive joints");
    physics_backend::ClearModelSolvers();
    scene.ExpectStep({0, 0, 2}, "return to the global solver with a passive joint");
    a.setCollisionFlags(flags);
    scene.Step();
    Check(solver.inspector.rigidSteps == 3, "a newly dynamic endpoint restores the joint capability check");
    a.setCollisionFlags(flags | btCollisionObject::CF_KINEMATIC_OBJECT);
    scene.world.removeConstraint(&point);
    PlaybackSpringConstraint spring(a, b, btTransform::getIdentity(), btTransform::getIdentity(), true);
    scene.world.addConstraint(&spring);
    Check(capture() == MMS_OK && joints.size() == 1 && joints[0].bodyA == 0 && joints[0].bodyB == 1,
          "full snapshots preserve supported passive joints");
    scene.world.removeConstraint(&spring);
    Check(physics_solver::SelectFromHost(0) == MMS_OK, "restore the builtin solver");
}

void TestHybridJointOwnership() {
    using namespace mikumikustudio;
    RegisteredMock first(2.f), second(1.f);
    Fixture scene(4);
    mesh_hull_source::Scope source(scene.models);
    physics_backend::SetModelSolver(scene.models[2].modelIdentity, first.handle);
    physics_backend::SetModelSolver(scene.models[3].modelIdentity, second.handle);
    btPoint2PointConstraint local(*scene.bodies[0], *scene.bodies[1], btVector3(0,0,2), btVector3(0,0,-2));
    scene.world.addConstraint(&local);
    scene.ExpectStep({0, 0, 2, 1}, "builtin point joint does not block unrelated solvers");
    btPoint2PointConstraint fixed(*scene.bodies[0], btVector3(0,0,0));
    scene.world.addConstraint(&fixed);
    scene.ExpectStep({0, 0, 2, 1}, "builtin fixed-end joint stays local");
    Check(first.inspector.createdCount == 1 && second.inspector.createdCount == 1,
          "adding an unrelated constraint does not recreate external worlds");
    scene.world.removeConstraint(&fixed);
    btPoint2PointConstraint split(*scene.bodies[1], *scene.bodies[2], btVector3(4,0,4), btVector3(0,0,0));
    scene.world.addConstraint(&split);
    scene.ExpectStep({0, 0, 0, 1}, "cross-owner joint stays coupled in Bullet without blocking the third owner");
    Check(first.inspector.destroyedCount == 1 && second.inspector.createdCount == 1,
          "only the coupled solver retires");
    scene.world.removeConstraint(&split);
    scene.ExpectStep({0, 0, 2, 1}, "external solver resumes when the coupled joint is removed");
    scene.world.removeConstraint(&local);
    auto& end = *scene.bodies[3];
    const int flags = end.getCollisionFlags();
    end.setCollisionFlags(flags | btCollisionObject::CF_KINEMATIC_OBJECT);
    PlaybackSpringConstraint spring(*scene.bodies[2], end, btTransform::getIdentity(), btTransform::getIdentity(), true);
    scene.world.addConstraint(&spring);
    scene.ExpectStep({0, 0, 2, 0}, "a read-only kinematic endpoint is a supported joint proxy");
    const int beforeFirst = first.inspector.rigidSteps, beforeSecond = second.inspector.rigidSteps;
    end.setCollisionFlags(flags);
    scene.Step();
    Check(first.inspector.rigidSteps == beforeFirst && second.inspector.rigidSteps == beforeSecond,
          "a newly dynamic endpoint invalidates the cached proxy and both owners fall back together");
    scene.world.removeConstraint(&spring);
    physics_backend::ClearModelSolvers();
}

void ThrowBuiltinTick(btDynamicsWorld*, btScalar) { throw std::runtime_error("test builtin interruption"); }
void TestHybridStepInputs() {
    using namespace mikumikustudio;
    RegisteredMock first(.25f), second(.5f);
    Fixture scene(2);
    mesh_hull_source::Scope source(scene.models);
    physics_backend::SetModelSolver(scene.models[0].modelIdentity, first.handle);
    physics_backend::SetModelSolver(scene.models[1].modelIdentity, second.handle);
    std::vector<MmsPhysicsStateV1> firstFrame, secondFrame;
    first.inspector.recordedInput = &firstFrame;
    second.inspector.recordedInput = &secondFrame;
    for (int frame = 1; frame <= 2; ++frame) {
        auto& body = *scene.bodies[0];
        body.clearForces();
        body.applyCentralForce(btVector3(float(frame), 0, 0));
        body.applyTorque(btVector3(0, float(frame + 1), 0));
        body.setAngularVelocity(btVector3(0, 0, float(frame)));
        const float x = scene.X(0);
        scene.Step();
        if (firstFrame.size() != 2 || secondFrame.size() != 2) {
            Check(false, "both solvers received both model bodies");
            break;
        }
        Check(std::memcmp(firstFrame.data(), secondFrame.data(), 2 * sizeof(firstFrame[0])) == 0,
              "both solvers read identical pre-writeback states");
        const auto& state = firstFrame[0];
        Check(state.world[12] == x && state.force[0] == frame && state.torque[1] == frame + 1 &&
              state.angularVelocity[2] == frame, "each step sees current dynamic pose, forces and velocity");
    }
    physics_backend::ClearModelSolvers();
}
void ReleaseWorldTick(btDynamicsWorld* world, btScalar) {
    mikumikustudio::physics_backend::Release(*static_cast<btDiscreteDynamicsWorld*>(world));
}

void TestScratchLifecycle() {
    using namespace mikumikustudio;
    RegisteredMock first, second(2.f);
    Fixture mainWorld(3), otherWorld(2);
    mesh_hull_source::Scope source(mainWorld.models);
    const auto builtinId = mainWorld.models[0].modelIdentity;
    const auto firstId = mainWorld.models[1].modelIdentity;
    const auto secondId = mainWorld.models[2].modelIdentity;
    physics_backend::SetModelSolver(builtinId, physics_backend::kModelSolverBuiltin);
    physics_backend::SetModelSolver(firstId, first.handle);
    physics_backend::SetModelSolver(secondId, second.handle);
    mainWorld.ExpectStep({0, 1, 2}, "initial multi-solver routing");
    std::swap(mainWorld.bindings[1].body, mainWorld.bindings[2].body);
    mainWorld.ExpectStep({0, 2, 1}, "in-place binding changes are observed within a published scope");
    std::swap(mainWorld.bindings[1].body, mainWorld.bindings[2].body);
    const auto lastBody = mainWorld.bindings[2].body;
    mainWorld.bindings[2].body = nullptr;
    mainWorld.ExpectStep({0, 1, 0}, "removing a trailing binding invalidates its cached owner");
    mainWorld.bindings[2].body = lastBody;
    auto& changing = *mainWorld.bodies[1];
    const int oldFlags = changing.getCollisionFlags();
    changing.setCollisionFlags(oldFlags | btCollisionObject::CF_KINEMATIC_OBJECT);
    mainWorld.ExpectStep({0, 0, 2}, "a kinematic body is excluded from external writeback");
    changing.setCollisionFlags(oldFlags);
    mainWorld.ExpectStep({0, 1, 2}, "motion changes do not require a binding or topology change");
    {
        mesh_hull_source::Scope otherSource(otherWorld.models);
        otherWorld.ExpectStep({0, 1}, "separate world scratch");
    }
    mainWorld.ExpectStep({0, 1, 2}, "first world survives another world step");
    {
        auto reordered = mainWorld.models;
        std::swap(reordered[0].rigids, reordered[1].rigids);
        mesh_hull_source::Scope reorderedSource(std::move(reordered));
        mainWorld.ExpectStep({1, 0, 2}, "model mapping rebuilt after reorder without topology change");
    }
    mainWorld.ExpectStep({0, 1, 2}, "published mapping restored after reorder");
    {
        auto records = std::make_unique<mdl::ModelRecord[]>(4);
        mdl::RigidRecord rigids[3]{};
        for (int i = 0; i < 4; ++i) {
            if (i < 3) rigids[i].body = mainWorld.bodies[i].get();
            records[i].rigidTable = &rigids[i % 3];
            records[i].rigidCount = 1;
            records[i].displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
        }
        const auto identity = mdl::KeyPoolIdentity(records[0].displayKeys);
        const auto otherIdentity = mdl::KeyPoolIdentity(records[2].displayKeys);
        physics_backend::SetModelSolver(identity, first.handle);
        physics_backend::SetModelSolver(otherIdentity, second.handle);
        const mdl::ModelRecord* live[] = {&records[1], &records[0], &records[2]};
        physics_backend::LiveModelScope liveSource(live, 3);
        mainWorld.ExpectStep({1, 0, 2}, "live records take priority over published mapping");
        {
            physics_backend::LiveModelScope emptyLive(nullptr, 0);
            mainWorld.ExpectStep({0, 1, 2}, "empty live scope falls back to published mapping");
        }
        mainWorld.ExpectStep({1, 0, 2}, "nested live scope restored");
        std::swap(rigids[0].body, rigids[2].body);
        mainWorld.ExpectStep({2, 0, 1}, "same live record pointers with new rigid bodies");
        std::swap(rigids[0].body, rigids[2].body);
        std::swap(live[0], live[1]);
        mainWorld.ExpectStep({1, 0, 2}, "slot reordering preserves model ownership");
        live[0] = &records[3];
        Check(physics_backend::GetModelSolver(mdl::KeyPoolIdentity(records[3].displayKeys)) ==
              physics_backend::kModelSolverFollowGlobal, "replacement does not inherit the removed model's solver");
        mainWorld.ExpectStep({0, 0, 2}, "replacement in the same slot follows global");
        Check(mdl::DisplayKeyPoolEnsure(records[0], 2) &&
              mdl::KeyPoolIdentity(records[0].displayKeys) == identity, "display-key growth preserves identity");
        live[0] = &records[0];
        mainWorld.ExpectStep({1, 0, 2}, "undo restores retained model ownership");
        live[0] = &records[3];
        mainWorld.ExpectStep({0, 0, 2}, "redo restores replacement model ownership");
        auto offline = std::make_unique<mdl::ModelRecord>(records[0]);
        live[0] = offline.get();
        mainWorld.ExpectStep({1, 0, 2}, "offline model copies inherit the source solver");
        physics_backend::SetModelSolver(identity, physics_backend::kModelSolverFollowGlobal);
        physics_backend::SetModelSolver(otherIdentity, physics_backend::kModelSolverFollowGlobal);
        for (int i = 0; i < 4; ++i) mdl::KeyPoolDestroy(records[i].displayKeys);
    }
    {
        auto duplicate = mainWorld.models;
        duplicate[0].rigids = duplicate[1].rigids;
        mesh_hull_source::Scope duplicateSource(std::move(duplicate));
        mainWorld.ExpectStep({0, 0, 2}, "duplicate body mapping preserves first model ownership");
    }
    {
        mesh_hull_source::Scope emptySource(std::vector<mesh_hull_source::Model>{});
        mainWorld.ExpectStep({0, 0, 0}, "empty mapping does not reuse old pending writes or owners");
    }
    mainWorld.world.removeRigidBody(mainWorld.bodies[2].get());
    {
        auto removed = mainWorld.models;
        removed.pop_back();
        mesh_hull_source::Scope removedSource(std::move(removed));
        mainWorld.ExpectStep({0, 1, 0}, "model and rigid removal rebuilds current ownership");
    }
    mainWorld.world.addRigidBody(mainWorld.bodies[2].get());
    mainWorld.ExpectStep({0, 1, 2}, "model and rigid reinserted in world");
    first.inspector.rejectSteps = true;
    mainWorld.ExpectStep({0, 0, 2}, "one failed solver falls back without stale writes");
    second.inspector.rejectSteps = true;
    mainWorld.ExpectStep({0, 0, 0}, "all failed solvers fall back without stale writes");
    first.inspector.rejectSteps = second.inspector.rejectSteps = false;
    mainWorld.ExpectStep({0, 1, 2}, "solvers recover after failure");
    second.Unregister();
    mainWorld.ExpectStep({0, 1, 0}, "unloaded solver falls back without stale ownership");
    second.Register();
    physics_backend::SetModelSolver(secondId, second.handle);
    mainWorld.ExpectStep({0, 1, 2}, "replacement solver uses new registration");
    physics_backend::SetModelSolver(firstId, physics_backend::kModelSolverFollowGlobal);
    Check(physics_solver::SelectFromHost(second.handle) == MMS_OK, "select global solver");
    mainWorld.ExpectStep({0, 2, 2}, "follow-global assignment tracks current provider");
    Check(physics_solver::SelectFromHost(0) == MMS_OK, "clear global solver");
    mainWorld.ExpectStep({0, 0, 2}, "follow-global returns to builtin");
    physics_backend::SetModelSolver(firstId, first.handle);

    auto& externalBody = *mainWorld.bodies[1];
    const auto mass = externalBody.getInvMass();
    const auto inertia = externalBody.getInvInertiaDiagLocal();
    const int flags = externalBody.getCollisionFlags();
    const int activation = externalBody.getActivationState();
    externalBody.setDeactivationTime(.25f);
    mainWorld.world.setInternalTickCallback(ThrowBuiltinTick);
    bool threw = false;
    try { mainWorld.Step(); } catch (const std::runtime_error&) { threw = true; }
    mainWorld.world.setInternalTickCallback(nullptr);
    Check(threw, "builtin tick interruption reached restore guard");
    Check(externalBody.getInvMass() == mass && externalBody.getInvInertiaDiagLocal() == inertia &&
          externalBody.getCollisionFlags() == flags && externalBody.getActivationState() == activation &&
          externalBody.getDeactivationTime() == .25f, "builtin interruption restores full rigid state");
    mainWorld.ExpectStep({0, 1, 2}, "next step clears pending writes after builtin interruption");
    mainWorld.world.setInternalTickCallback(ClearAssignmentsTick);
    mainWorld.ExpectStep({0, 1, 2}, "in-flight writeback survives assignment reset during builtin callback");
    mainWorld.world.setInternalTickCallback(nullptr);
    Check(externalBody.getInvMass() == mass && externalBody.getCollisionFlags() == flags,
          "assignment reset during builtin callback still restores rigid state");
    mainWorld.ExpectStep({0, 0, 0}, "following step uses cleared assignments");
    physics_backend::SetModelSolver(builtinId, physics_backend::kModelSolverBuiltin);
    physics_backend::SetModelSolver(firstId, first.handle);
    physics_backend::SetModelSolver(secondId, second.handle);
    mainWorld.world.setInternalTickCallback(ReleaseWorldTick);
    mainWorld.ExpectStep({0, 1, 2}, "in-flight writeback survives world release during builtin callback");
    mainWorld.world.setInternalTickCallback(nullptr);
    mainWorld.ExpectStep({0, 1, 2}, "released world creates fresh scratch on next step");
    physics_backend::ClearModelSolvers();
}

int RunProbe(int argc, char** argv) {
    using namespace mikumikustudio;
    if (argc != 6 && argc != 7) {
        std::fprintf(stderr, "usage: hybrid_physics_backend_tests --benchmark|--allocations BODIES SOLVERS STEPS external|mixed [LIVE_MODELS]\n");
        return 2;
    }
    const int bodyCount = std::atoi(argv[2]), solverCount = std::atoi(argv[3]), steps = std::atoi(argv[4]);
    const bool mixed = std::strcmp(argv[5], "mixed") == 0;
    if (bodyCount < 2 || solverCount < 1 || solverCount > bodyCount - 1 || steps < 1 ||
        (!mixed && std::strcmp(argv[5], "external") != 0)) return 2;
    const int liveCount = argc == 7 ? std::atoi(argv[6]) : 0;
    if (argc == 7 && (liveCount < solverCount + int(mixed) || liveCount > bodyCount || liveCount > 256)) return 2;
    std::vector<std::unique_ptr<RegisteredMock>> solvers;
    for (int i = 0; i < solverCount; ++i)
        solvers.push_back(std::make_unique<RegisteredMock>(liveCount ? float(i + 1) / 1024.f : 0.f));
    Fixture fixture(static_cast<std::size_t>(bodyCount));
    mesh_hull_source::Scope source(fixture.models);
    std::vector<mdl::ModelRecord> records(liveCount);
    std::vector<const mdl::ModelRecord*> live(liveCount);
    std::vector<mdl::RigidRecord> rigids(liveCount ? bodyCount : 0);
    for (int i = 0; i < (liveCount ? liveCount : bodyCount); ++i) {
        auto identity = fixture.models[i].modelIdentity;
        if (liveCount) {
            auto& record = records[i];
            live[i] = &record;
            record.displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
            identity = mdl::KeyPoolIdentity(record.displayKeys);
            const auto first = std::size_t(i) * bodyCount / liveCount;
            const auto end = std::size_t(i + 1) * bodyCount / liveCount;
            record.rigidTable = &rigids[first];
            record.rigidCount = static_cast<std::uint32_t>(end - first);
            for (auto j = first; j < end; ++j) rigids[j].body = fixture.bodies[j].get();
        }
        physics_backend::SetModelSolver(identity, mixed && i == 0 ? physics_backend::kModelSolverBuiltin :
                                       solvers[static_cast<std::size_t>(i % solverCount)]->handle);
    }
    physics_backend::LiveModelScope liveSource(live.data(), live.size());
    for (int i = 0; i < 128; ++i) fixture.Step();
    allocation_probe::calls = allocation_probe::bytes = 0;
    const bool timed = std::strcmp(argv[1], "--benchmark") == 0;
    const auto start = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    allocation_probe::enabled = !timed;
    for (int i = 0; i < steps; ++i) fixture.Step();
    allocation_probe::enabled = false;
    const double milliseconds = timed ? std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count() : 0.;
    double checksum = 0.;
    for (int i = 0; i < bodyCount; ++i) checksum += fixture.X(static_cast<std::size_t>(i));
    std::printf("{\"bodies\":%d,\"solvers\":%d,\"steps\":%d,\"mode\":\"%s\",\"timed\":%s,\"allocation_probe\":%s,"
                "\"host_mock_step_ms\":%.9f,\"cpp_new_calls\":%zu,\"cpp_new_bytes\":%zu,\"checksum\":%.9f}\n",
                bodyCount, solverCount, steps, argv[5], timed ? "true" : "false", timed ? "false" : "true", milliseconds / steps,
                allocation_probe::calls, allocation_probe::bytes, checksum);
    physics_backend::ClearModelSolvers();
    for (auto& record : records) mdl::KeyPoolDestroy(record.displayKeys);
    return gFailures ? 1 : 0;
}

struct BulletHostPlugin {
    HMODULE module = nullptr;
    MmsPluginApiV1 api{};
    void* instance = nullptr;
    MmsHandle handle = 0;

    static MmsResult MMS_CALL Register(void* user, const MmsPhysicsSolverV1* table, MmsHandle* out) {
        auto& self = *static_cast<BulletHostPlugin*>(user);
        const auto result = mikumikustudio::physics_solver::Register(user, table, out, L"Bullet3HostSyncProbe");
        if (result == MMS_OK) self.handle = *out;
        return result;
    }
    static MmsResult MMS_CALL Query(void* user, MmsHandle value, MmsPhysicsSolverInfoV1* out) {
        return mikumikustudio::physics_solver::Query(user, value, out);
    }
    static MmsResult MMS_CALL Select(void* user, MmsHandle value) {
        return mikumikustudio::physics_solver::Select(user, value);
    }
    static MmsResult MMS_CALL Unregister(void* user, MmsHandle value) {
        const auto result = mikumikustudio::physics_solver::Unregister(user, value);
        auto& self = *static_cast<BulletHostPlugin*>(user);
        if (result == MMS_OK && self.handle == value) self.handle = 0;
        return result;
    }
    static MmsResult MMS_CALL Service(void* user, MmsString id, uint32_t major, uint32_t minor,
                                     uint32_t bytes, void* output) {
        if (!output || !id.data || major != 1 || minor != 0 || bytes < sizeof(MmsPhysicsBackendApiV1) ||
            id.bytes != std::strlen(MMS_PHYSICS_BACKEND_SERVICE) ||
            std::memcmp(id.data, MMS_PHYSICS_BACKEND_SERVICE, id.bytes) != 0) return MMS_E_UNSUPPORTED;
        *static_cast<MmsPhysicsBackendApiV1*>(output) =
            {{sizeof(MmsPhysicsBackendApiV1), 1, 0}, user, Register, Query, Select, Unregister};
        return MMS_OK;
    }
    bool Load(const char* path) {
        module = LoadLibraryW(std::filesystem::absolute(std::filesystem::path(path)).c_str());
        if (!module) return false;
        auto get = reinterpret_cast<MmsResult(MMS_CALL*)(uint32_t, uint32_t, uint32_t, MmsPluginApiV1*)>(
            GetProcAddress(module, "MMSPluginGetApi"));
        MmsHostV1 host{{sizeof(host), 1, 0}, this, Service};
        MmsCreateInfoV1 info{{sizeof(info), 1, 0}};
        return get && get(1, 0, sizeof(api), &api) == MMS_OK &&
            api.create(&host, &info, &instance) == MMS_OK && instance && api.start(instance) == MMS_OK && handle;
    }
    ~BulletHostPlugin() {
        if (instance) { api.stop(instance); api.destroy(instance); }
        mikumikustudio::physics_solver::RevokeOwner(this);
        if (module) FreeLibrary(module);
    }
};

struct BulletHostScene {
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    mikumikustudio::DynamicsWorld world{&dispatcher, &broadphase, &solver, &config};
    btBoxShape shape{btVector3(.2f, .2f, .2f)};
    std::vector<std::unique_ptr<btRigidBody>> bodies;

    explicit BulletHostScene(int count) {
        world.setGravity(btVector3(0, 0, 0));
        world.getSolverInfo().m_numIterations = 1;
        world.getSolverInfo().m_erp = .2f;
        world.getSolverInfo().m_globalCfm = 0.f;
        shape.setMargin(0.f);
        bodies.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            const bool dynamic = i % 4 >= 2;
            auto body = std::make_unique<btRigidBody>(btRigidBody::btRigidBodyConstructionInfo(
                dynamic ? 1.f : 0.f, nullptr, &shape, dynamic ? btVector3(.04f, .04f, .04f) : btVector3(0, 0, 0)));
            btTransform transform;
            transform.setIdentity();
            transform.setOrigin(btVector3(btScalar(i * 3), 0, 0));
            body->setCenterOfMassTransform(transform);
            body->setDamping(.13f, .37f);
            body->setFriction(.5f);
            if (i % 4 == 1)
                body->setCollisionFlags((body->getCollisionFlags() & ~btCollisionObject::CF_STATIC_OBJECT) |
                                        btCollisionObject::CF_KINEMATIC_OBJECT);
            body->setActivationState(DISABLE_DEACTIVATION);
            world.addRigidBody(body.get(), 1, 0);
            bodies.push_back(std::move(body));
        }
    }
    ~BulletHostScene() {
        mikumikustudio::physics_backend::Release(world);
        for (auto& body : bodies) world.removeRigidBody(body.get());
    }
};

int RunBulletHostProbe(int argc, char** argv) {
    using namespace mikumikustudio;
    if (argc != 5) {
        std::fprintf(stderr, "usage: bullet_host_sync_benchmark --bullet-host-benchmark DLL 1000|6000 FRAMES\n");
        return 2;
    }
    const int count = std::atoi(argv[3]), frames = std::atoi(argv[4]);
    if ((count != 1000 && count != 6000) || frames < 1 || frames > 100000) return 2;
    allocation_probe::enabled = false;
    BulletHostPlugin plugin;
    if (!plugin.Load(argv[2])) {
        std::fprintf(stderr, "FAIL: load solver %s (%lu)\n", argv[2], GetLastError());
        return 1;
    }
    const bool defaults = std::strcmp(argv[1], "--solver-host-benchmark") == 0;
    Check(physics_solver::Select(&plugin, plugin.handle) == MMS_OK, "select solver in host registry");
    if (!defaults) Check(physics_solver::ApplyEngineSettings(plugin.handle,
        "{\"collisionShape\":\"primitive\",\"contactThickness\":0,\"maxSubsteps\":1}") == MMS_OK,
        "apply fixed host probe settings");
    if (gFailures) return 1;
    physics_backend::ClearModelSolvers();
    BulletHostScene scene(count);
    if (defaults) {
        for (int index = 2; index < count; index += 4)
            scene.bodies[index]->setLinearVelocity(btVector3(0.f, .25f, 0.f));
    }
    // The real host override bypasses persisted settings, keeping the explicit
    // benchmark settings above fixed while using normal Session synchronization.
    physics_backend::EngineOverride selected;
    selected.active = true;
    selected.solver = plugin.handle;
    selected.skipPersistedSettings = true;
    const physics_backend::StepTiming timing{1.f, 60, 60, 0.f};
    constexpr int warmup = 16;
    double elapsed = 0., finalChecksum = 0.;
    std::uint64_t trajectoryHash = 14695981039346656037ull;
    bool finite = true;
    for (int frame = 0; frame < frames + warmup; ++frame) {
        const auto start = std::chrono::steady_clock::now();
        const bool handled = physics_backend::Step(scene.world, 1.f / 60.f, timing, selected);
        const auto end = std::chrono::steady_clock::now();
        if (!handled) {
            std::fprintf(stderr, "FAIL: real host rejected solver step %d\n", frame);
            return 1;
        }
        if (frame < warmup) continue;
        elapsed += std::chrono::duration<double, std::milli>(end - start).count();
        finalChecksum = 0.;
        for (const auto& body : scene.bodies) {
            float state[22];
            body->getWorldTransform().getOpenGLMatrix(state);
            for (int axis = 0; axis < 3; ++axis) {
                state[16 + axis] = body->getLinearVelocity()[axis];
                state[19 + axis] = body->getAngularVelocity()[axis];
            }
            for (const float value : state) { finite = finite && std::isfinite(value); finalChecksum += value; }
            const auto* bytes = reinterpret_cast<const unsigned char*>(state);
            for (std::size_t i = 0; i < sizeof(state); ++i) {
                trajectoryHash ^= bytes[i];
                trajectoryHash *= 1099511628211ull;
            }
        }
    }
    const bool incremental = physics_solver::SupportsIncrementalSync(plugin.handle);
    std::printf("{\"mode\":\"%s\",\"bodies\":%d,\"static\":%d,\"kinematic\":%d,\"dynamic\":%d,"
                "\"frames\":%d,\"warmup\":%d,\"dt\":0.016666667,\"iterations\":1,\"max_substeps\":%s,"
                "\"budget_seconds\":0,\"host_step_total_ms\":%.6f,\"host_step_mean_ms\":%.9f,"
                "\"allocation_probe\":false,\"finite\":%s,\"checksum\":%.9f,\"trajectory_hash\":\"%016llx\"}\n",
                incremental ? "incremental" : "full", count, count / 4, count / 4, count / 2, frames, warmup,
                defaults ? "null" : "1", elapsed, elapsed / frames, finite ? "true" : "false", finalChecksum,
                static_cast<unsigned long long>(trajectoryHash));
    return finite ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && (std::strcmp(argv[1], "--bullet-host-benchmark") == 0 ||
                     std::strcmp(argv[1], "--solver-host-benchmark") == 0)) return RunBulletHostProbe(argc, argv);
    if (argc > 1 && (std::strcmp(argv[1], "--benchmark") == 0 || std::strcmp(argv[1], "--allocations") == 0))
        return RunProbe(argc, argv);
    using namespace mikumikustudio;

    // 1. Register mock external physics solver
    MockInspector inspector{};
    MmsPhysicsSolverV1 solverTable{};
    solverTable.h = {sizeof(MmsPhysicsSolverV1), 1, 0};
    solverTable.capabilities = MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_BOX |
                               MMS_PHYSICS_CAP_CAPSULE_Y | MMS_PHYSICS_CAP_PLANE |
                               MMS_PHYSICS_CAP_KINEMATIC | MMS_PHYSICS_CAP_SPRING_6DOF;
    solverTable.user = &inspector;
    solverTable.create = InspectCreate;
    solverTable.step = MockStep;
    solverTable.destroy = MockDestroy;

    MmsHandle mockHandle = 0;
    const int ownerToken = 42;
    Check(physics_solver::Register(&ownerToken, &solverTable, &mockHandle, L"MockHybridSolver") == MMS_OK && mockHandle != 0,
          "register mock hybrid solver");

    // 2. Build DynamicsWorld with 2 dynamic spheres (slot 0 = Bullet 2.75, slot 1 = MockHybridSolver)
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver btSolver;
    DynamicsWorld world(&dispatcher, &broadphase, &btSolver, &config);
    world.setGravity(btVector3(0.f, -9.8f, 0.f));

    btSphereShape shape(0.5f);
    btVector3 inertia(0, 0, 0);
    shape.calculateLocalInertia(1.0f, inertia);

    btTransform t0;
    t0.setIdentity();
    t0.setOrigin(btVector3(0.f, 10.f, 0.f));
    btDefaultMotionState ms0(t0);
    btRigidBody body0(btRigidBody::btRigidBodyConstructionInfo(1.0f, &ms0, &shape, inertia));
    world.addRigidBody(&body0);

    btTransform t1;
    t1.setIdentity();
    t1.setOrigin(btVector3(0.f, 10.f, 10.f));
    btDefaultMotionState ms1(t1);
    btRigidBody body1(btRigidBody::btRigidBodyConstructionInfo(1.0f, &ms1, &shape, inertia));
    world.addRigidBody(&body1);

    // Publish per-model rigid bindings via mesh_hull_source::Scope
    mesh_hull_source::RigidBinding rb0{&body0, 0};
    mesh_hull_source::RigidBinding rb1{&body1, 0};
    mesh_hull_source::Model m0{};
    m0.modelIdentity = 101;
    m0.rigids = &rb0;
    m0.rigidCount = 1;
    mesh_hull_source::Model m1{};
    m1.modelIdentity = 102;
    m1.rigids = &rb1;
    m1.rigidCount = 1;
    mesh_hull_source::Scope hullScope({m0, m1});

    physics_backend::SetModelSolver(m0.modelIdentity, physics_backend::kModelSolverBuiltin);
    physics_backend::SetModelSolver(m1.modelIdentity, static_cast<std::uint64_t>(mockHandle));
    Check(physics_backend::HasHybridAssignments(), "HasHybridAssignments() is true");

    // 3. Step 3 frames
    for (int step = 0; step < 3; ++step) {
        world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    }

    Check(inspector.createdCount == 1, "mock solver world created once");
    Check(inspector.lastBodyCount == 2 && inspector.lastKinematicCount == 1 && inspector.lastDynamicCount == 1,
          "mock solver saw model 0 as KINEMATIC proxy and model 1 as DYNAMIC");
    Check(inspector.lastKinematicMassSum == 0.f && inspector.lastDynamicMassSum > 0.f,
          "kinematic proxy has zero mass and dynamic body has positive mass");

    const btVector3 pos0 = body0.getCenterOfMassTransform().getOrigin();
    const btVector3 pos1 = body1.getCenterOfMassTransform().getOrigin();
    Check(pos0.y() < 10.0f && std::fabs(pos0.x()) < 1e-4f,
          "model 0 fell under built-in Bullet 2.75 gravity");
    Check(std::fabs(pos1.x() - 3.0f) < 1e-4f && std::fabs(pos1.y() - 10.0f) < 1e-4f,
          "model 1 stepped exclusively by external mock solver (+3 along X, unaffected by Bullet gravity)");
    Check(body1.getInvMass() > 0.f && !(body1.getCollisionFlags() & btCollisionObject::CF_KINEMATIC_OBJECT),
          "model 1 mass and collision flags cleanly restored after hybrid step");
    Check(body1.getActivationState() != ISLAND_SLEEPING,
          "model 1 activation state not corrupted to ISLAND_SLEEPING");

    physics_backend::SetModelSolver(m1.modelIdentity, static_cast<std::uint64_t>(mockHandle));
    world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    Check(inspector.createdCount == 1, "assigning the same provider retains the existing hybrid world");

    // 4. Dynamic reassignment (Mock -> Builtin -> Mock) resets stale hybrid session cleanly
    physics_backend::SetModelSolver(m1.modelIdentity, physics_backend::kModelSolverBuiltin);
    world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    physics_backend::SetModelSolver(m1.modelIdentity, static_cast<std::uint64_t>(mockHandle));
    world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    Check(inspector.createdCount == 2, "reassignment cleanly recreated hybrid solver world");

    // 5. Cleanup & reset
    physics_backend::ClearModelSolvers();
    Check(!physics_backend::HasHybridAssignments(), "HasHybridAssignments() false after ClearModelSolvers");
    physics_backend::Release(world);
    world.removeRigidBody(&body1);
    world.removeRigidBody(&body0);
    Check(physics_solver::Unregister(&ownerToken, mockHandle) == MMS_OK, "unregister mock solver");

    TestScratchLifecycle();
    TestHybridStepInputs();
    TestPassiveJointRouting();
    TestHybridJointOwnership();
    TestHybridSoftRouting();
    TestCoupledSoftFallback();
    TestSoftOnlyAssignment();
    TestHybridSoftMembership();

    if (gFailures == 0) {
        std::printf("PASS hybrid_physics_backend_tests\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL hybrid_physics_backend_tests (%d failures)\n", gFailures);
    return 1;
}
