#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "btBulletDynamicsCommon.h"
#include "BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/physics_backend.hpp"
#include "../src/physics/mesh_hull_source.hpp"
#include "../src/plugins/physics_solver_registry.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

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
};

MmsResult MMS_CALL MockCreate(void*, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* outWorld) noexcept {
    if (!scene || !outWorld) return MMS_E_ARGUMENT;
    auto* state = new MockWorldState();
    state->bodies.assign(scene->bodies, scene->bodies + scene->bodyCount);
    *outWorld = reinterpret_cast<MmsPhysicsWorld>(state);
    return MMS_OK;
}

MmsResult MMS_CALL MockStep(void*, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) noexcept {
    auto* state = reinterpret_cast<MockWorldState*>(world);
    if (!state || !step || step->stateCount != state->bodies.size()) return MMS_E_ARGUMENT;
    ++state->stepCount;
    for (uint32_t i = 0; i < step->stateCount; ++i) {
        step->output[i] = step->input[i];
        if (state->bodies[i].motion == MMS_PHYSICS_MOTION_DYNAMIC) {
            step->output[i].world[12] += 1.0f;  // Move +1 along X per step
        }
    }
    return MMS_OK;
}

void MMS_CALL MockDestroy(void*, MmsPhysicsWorld world) noexcept {
    delete reinterpret_cast<MockWorldState*>(world);
}

struct MockInspector {
    int createdCount = 0;
    uint32_t lastBodyCount = 0;
    uint32_t lastKinematicCount = 0;
    uint32_t lastDynamicCount = 0;
    float lastKinematicMassSum = 0.f;
    float lastDynamicMassSum = 0.f;
};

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

}  // namespace

int main() {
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
    m0.modelSlot = 0;
    m0.rigids = &rb0;
    m0.rigidCount = 1;
    mesh_hull_source::Model m1{};
    m1.modelSlot = 1;
    m1.rigids = &rb1;
    m1.rigidCount = 1;
    mesh_hull_source::Scope hullScope({m0, m1});

    // Assign slot 0 -> built-in Bullet 2.75, slot 1 -> MockHybridSolver
    physics_backend::SetModelSolver(0, physics_backend::kModelSolverBuiltin);
    physics_backend::SetModelSolver(1, static_cast<std::uint64_t>(mockHandle));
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

    // 4. Dynamic reassignment (Mock -> Builtin -> Mock) resets stale hybrid session cleanly
    physics_backend::SetModelSolver(1, physics_backend::kModelSolverBuiltin);
    world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    physics_backend::SetModelSolver(1, static_cast<std::uint64_t>(mockHandle));
    world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f);
    Check(inspector.createdCount == 2, "reassignment cleanly recreated hybrid solver world");

    // 5. Cleanup & reset
    physics_backend::ClearModelSolvers();
    Check(!physics_backend::HasHybridAssignments(), "HasHybridAssignments() false after ClearModelSolvers");
    physics_backend::Release(world);
    world.removeRigidBody(&body1);
    world.removeRigidBody(&body0);
    Check(physics_solver::Unregister(&ownerToken, mockHandle) == MMS_OK, "unregister mock solver");

    if (gFailures == 0) {
        std::printf("PASS hybrid_physics_backend_tests\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL hybrid_physics_backend_tests (%d failures)\n", gFailures);
    return 1;
}
