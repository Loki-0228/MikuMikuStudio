#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/physics_backend.hpp"
#include "../src/physics/mesh_hull_source.hpp"
#include "../src/physics/physics_engine_settings.hpp"
#include "../src/physics/playback_constraint.hpp"
#include "../src/plugins/common.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/subrecord_layout.hpp"
#include "../src/plugins/physics_solver_registry.hpp"
#include "../src/plugins/manager.hpp"
#include "../src/plugins/evaluation_store.hpp"
#include "../src/plugins/physics_simulation.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h"
#include "btBulletDynamicsCommon.h"
#include "BulletDynamics/Dynamics/btActionInterface.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace pb=mikumikustudio::physics_backend;
namespace ps=mikumikustudio::physics_solver;
namespace mdl=mikumikustudio::mdl;
namespace mesh_hull=mikumikustudio::mesh_hull;
namespace mesh_hull_source=mikumikustudio::mesh_hull_source;
void Check(bool ok,const char* message) {
    if (!ok) { std::fprintf(stderr,"FAIL %s\n",message); std::exit(1); }
}
struct Fixture {
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    mikumikustudio::DynamicsWorld world{&dispatcher,&broadphase,&solver,&config};
    btSphereShape shape{.5f};
    btDefaultMotionState motion{btTransform(btQuaternion::getIdentity(),btVector3(0,10,0))};
    btRigidBody body{1.f,&motion,&shape,btVector3(.1f,.1f,.1f)};
    Fixture() {
        world.ResetLocalTime();
        world.setGravity(btVector3(0,-10,0));
        body.setActivationState(DISABLE_DEACTIVATION);
        world.addRigidBody(&body);
    }
    ~Fixture() { world.removeRigidBody(&body); }
};
struct CountAction : btActionInterface {
    int steps=0;
    void updateAction(btCollisionWorld*,btScalar) override { ++steps; }
    void debugDraw(btIDebugDraw*) override {}
};
void RunGravity(pb::Engine engine) {
    pb::Select(engine);
    Fixture scene;
    CountAction action;
    scene.world.addAction(&action);
    constexpr float dt=1.f/120.f;
    float velocity=0.f,position=10.f;
    for (int step=0;step<60;++step) {
        velocity-=10.f*dt;
        position+=velocity*dt;
        Check(scene.world.stepSimulation(dt,1,dt)==1,"one fixed step");
    }
    Check(action.steps==60,"native actions run on both rigid-body backends");
    scene.world.removeAction(&action);
    const float actual=scene.body.getWorldTransform().getOrigin().y();
    Check(std::abs(actual-position)<1e-4f,"gravity applied exactly once");
    Check(std::abs(scene.body.getLinearVelocity().y()-velocity)<1e-4f,"fixed-step velocity");
    std::printf("PASS %ls gravity position=%.8g velocity=%.8g\n",pb::Name(),actual,velocity);
}
void CheckMovedGround() {
    pb::Select(pb::Engine::Bullet275);
    Fixture scene;
    btStaticPlaneShape plane{btVector3(0,1,0),0};
    btRigidBody ground{0.f,nullptr,&plane};
    scene.world.addRigidBody(&ground);
    constexpr float dt=1.f/120.f;
    for (int i=0;i<240;++i) scene.world.stepSimulation(dt,1,dt);
    Check(std::abs(scene.body.getWorldTransform().getOrigin().y()-.5f)<.03f,"Bullet275 ground contact");
    // Fall onto the moved plane from a clear, stationary pose.
    scene.body.setCenterOfMassTransform(btTransform(btQuaternion::getIdentity(),btVector3(0,6,0)));
    scene.body.setLinearVelocity(btVector3(0,0,0));
    ground.setWorldTransform(btTransform(btQuaternion::getIdentity(),btVector3(0,2,0)));
    for (int i=0;i<240;++i) scene.world.stepSimulation(dt,1,dt);
    Check(std::abs(scene.body.getWorldTransform().getOrigin().y()-2.5f)<.03f,"Bullet275 static transform update");
    scene.world.removeRigidBody(&ground);
    std::puts("PASS Bullet275 moved ground collision");
}
void CheckKinematicContact(pb::Engine engine, int ticks, float erp) {
    pb::Select(engine);
    Fixture scene;
    scene.world.setGravity(btVector3(0,0,0));
    scene.world.getSolverInfo().m_erp = erp;
    btTransform start(btQuaternion::getIdentity(), btVector3(-1.25f,10,0));
    btDefaultMotionState motion(start);
    btRigidBody driver(0, &motion, &scene.shape);
    driver.setCollisionFlags(btCollisionObject::CF_KINEMATIC_OBJECT);
    driver.setActivationState(DISABLE_DEACTIVATION);
    scene.world.addRigidBody(&driver);
    const btTransform target(btQuaternion(btVector3(1,0,0), .25f), btVector3(-.9f,10,0));
    motion.setWorldTransform(target);
    constexpr float dt = 1.f/60.f;
    Check(scene.world.stepSimulation(ticks * dt, ticks, dt) == ticks, "kinematic contact substeps");
    const float expected = .35f / dt + erp * .1f / dt;
    Check(std::abs(driver.getLinearVelocity().x() - .35f / dt) < 1e-3f &&
          std::abs(driver.getAngularVelocity().x() - .25f / dt) < 1e-3f,
          "animation velocity survives world creation and repeated substeps");
    Check(std::abs(scene.body.getLinearVelocity().x() - expected) < 1e-3f &&
          std::abs(scene.body.getWorldTransform().getOrigin().x() - ticks * dt * expected) < 1e-3f,
          "moving collider transfers the host velocity and contact ERP to the dynamic body");
    scene.world.removeRigidBody(&driver);
}

void CheckForceDamping(pb::Engine engine, float damping) {
    pb::Select(engine);
    Fixture scene;
    constexpr float dt = 1.f / 30.f;
    const float decay = std::pow(1.f - damping, dt);
    scene.body.setDamping(damping, damping);
    scene.body.setLinearVelocity(btVector3(1, 0, 0));
    scene.body.setAngularVelocity(btVector3(0, 0, 2));
    scene.body.applyCentralForce(btVector3(6, 0, 0));
    scene.body.applyTorque(btVector3(0, 0, 3));
    scene.world.stepSimulation(dt, 1, dt);
    const btVector3 expectedLinear = btVector3(1.f + 6.f * dt, -10.f * dt, 0) * decay;
    const btVector3 expectedAngular(0, 0, (2.f + 30.f * dt) * decay);
    Check((scene.body.getLinearVelocity() - expectedLinear).length() < 1e-5f &&
          (scene.body.getAngularVelocity() - expectedAngular).length() < 1e-5f &&
          (scene.body.getWorldTransform().getOrigin() - btVector3(0, 10, 0) - expectedLinear * dt).length() < 1e-5f,
          "damping acts on gravity, applied force and torque in the same tick");
}

void CheckJointStop(pb::Engine engine, float stopErp, float mass = 1.f) {
    pb::Select(engine);
    Fixture scene;
    scene.world.setGravity(btVector3(0,0,0));
    scene.world.getSolverInfo().m_erp = .2f;
    scene.body.setMassProps(mass, btVector3(.1f, .1f, .1f) * mass);
    scene.body.updateInertiaTensor();
    scene.body.setDamping(.5f, .5f);
    btRigidBody fixed(0, nullptr, &scene.shape);
    fixed.setWorldTransform(btTransform(btQuaternion::getIdentity(), btVector3(-1,10,0)));
    scene.world.addRigidBody(&fixed);
    scene.body.setCenterOfMassTransform(btTransform(btQuaternion(btVector3(1,0,0), .25f), btVector3(0,10,0)));
    mikumikustudio::PlaybackSpringConstraint joint(fixed, scene.body, btTransform::getIdentity(),
                                                    btTransform::getIdentity(), true);
    joint.setLinearLowerLimit(btVector3(0,0,0));
    joint.setLinearUpperLimit(btVector3(0,0,0));
    joint.setAngularLowerLimit(btVector3(0,0,0));
    joint.setAngularUpperLimit(btVector3(0,0,0));
    joint.SetSolverParameters(stopErp, 0);
    scene.world.addConstraint(&joint, true);
    constexpr float dt = 1.f/60.f;
    scene.world.stepSimulation(dt,1,dt);
    Check(std::abs(scene.body.getWorldTransform().getOrigin().x() + stopErp) < 1e-4f &&
          std::abs(scene.body.getAngularVelocity().x() + .25f * stopErp / dt) < 1e-3f,
          "linear and angular 6DOF stops use the joint ERP independently of world ERP");
    scene.world.setGravity(btVector3(0,-10,0));
    for (int tick = 0; tick < 120; ++tick) scene.world.stepSimulation(dt, 1, dt);
    Check((scene.body.getWorldTransform().getOrigin() - fixed.getWorldTransform().getOrigin()).length() < .02f,
          "locked 6DOF joint holds the body under sustained gravity");
    scene.world.removeConstraint(&joint);
    scene.world.removeRigidBody(&fixed);
}
void CheckCompatibilityFallback() {
    pb::Select(pb::Engine::Bullet275);
    Fixture scene;
    scene.body.setCollisionFlags(scene.body.getCollisionFlags()|btCollisionObject::CF_NO_CONTACT_RESPONSE);
    Check(!pb::Step(scene.world,1.f/120.f),"native contact-response flags use the compatibility path");
    Check(scene.world.stepSimulation(1.f/120.f,1,1.f/120.f)==1,"compatibility fallback advances normally");
    std::puts("PASS native collision compatibility fallback");
}
struct SolverProbe {
    unsigned created = 0, stepped = 0, destroyed = 0;
    bool invalid = false;
    bool onlyFirstDynamic = false;
    int moveBody = -1, rotateBody = -1;
    float rotation = 0.f;
    btDiscreteDynamicsWorld* releaseOnStep = nullptr;
    btDiscreteDynamicsWorld* releaseOnDestroy = nullptr;

    MmsPhysicsSolverV1 Api(uint64_t capabilities = MMS_PHYSICS_CAP_SPHERE) {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0}, capabilities, this,
            [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& probe = *static_cast<SolverProbe*>(user);
                Check(ps::Busy() && scene->h.major == 1 && scene->h.size == sizeof(*scene), "provider create boundary and version");
                Check(scene->bodyCount && !scene->jointCount, "borrowed scene and body count");
                for (uint32_t i = 0; i < scene->bodyCount; ++i)
                    Check(scene->bodies[i].id == i + 1 && scene->initialStates[i].id == i + 1,
                          "scene-local opaque body identifiers");
                const auto count = new (std::nothrow) uint32_t(scene->bodyCount);
                if (!count) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(count);
                ++probe.created;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                auto& probe = *static_cast<SolverProbe*>(user);
                Check(ps::Busy() && ps::Unregister(user, ps::Active()) == MMS_E_BUSY,
                      "provider cannot revoke itself during a step");
                Check(step->h.major == 1 && step->stateCount == *reinterpret_cast<uint32_t*>(world) &&
                      step->seconds == 1.f/120.f && step->solverIterations != 0, "fixed-step layout");
                Check(step->h.size == sizeof(MmsPhysicsStepV1) && step->h.minor == 0,
                      "a solver without the timing capability still receives the 1.0 step record");
                for (uint32_t i = 0; i < step->stateCount; ++i) {
                    step->output[i] = step->input[i];
                    if (!probe.onlyFirstDynamic || !i) {
                        step->output[i].world[12] += 1.f;
                        step->output[i].linearVelocity[0] = 2.f;
                    }
                    if (probe.moveBody == int(i)) step->output[i].world[12] += 3.f;
                    if (probe.rotateBody == int(i)) {
                        const float sine = std::sin(probe.rotation), cosine = std::cos(probe.rotation);
                        auto& world = step->output[i].world;
                        world[0] = world[5] = cosine;
                        world[1] = sine;
                        world[4] = -sine;
                    }
                }
                if (probe.invalid) step->output[step->stateCount - 1].world[15] =
                    std::numeric_limits<float>::quiet_NaN();
                if (auto* worldToRelease = std::exchange(probe.releaseOnStep, nullptr)) {
                    const auto destroys = probe.destroyed;
                    pb::Release(*worldToRelease);
                    Check(probe.destroyed == destroys, "an unrelated world cannot invoke destroy inside step");
                }
                ++probe.stepped;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world) {
                Check(ps::Busy(), "provider destroy callback is guarded");
                auto& probe = *static_cast<SolverProbe*>(user);
                ++probe.destroyed;
                if (auto* worldToRelease = std::exchange(probe.releaseOnDestroy, nullptr)) {
                    const auto destroys = probe.destroyed;
                    pb::Release(*worldToRelease);
                    Check(probe.destroyed == destroys, "an unrelated world cannot invoke another destroy inside destroy");
                }
                delete reinterpret_cast<uint32_t*>(world);
            }};
    }
};
// A solver that negotiates the optional 1.3 timing attributes. Every step
// checks the extended record against the values the host should send.
struct TimingProbe {
    unsigned created = 0, stepped = 0, destroyed = 0;
    pb::StepTiming expected{};
    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
            MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_STEP_TIMING, this,
            [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& probe = *static_cast<TimingProbe*>(user);
                Check(ps::Busy() && scene->h.size == sizeof(*scene) && scene->bodyCount == 1 &&
                      !scene->jointCount, "timing solver receives the borrowed scene");
                const auto count = new (std::nothrow) uint32_t(scene->bodyCount);
                if (!count) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(count);
                ++probe.created;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                auto& probe = *static_cast<TimingProbe*>(user);
                Check(step->h.major == 1 && step->stateCount == *reinterpret_cast<uint32_t*>(world),
                      "timing step addresses the scene body");
                Check(step->h.size == sizeof(MmsPhysicsStepV1) &&
                      step->h.major == 1 && step->h.minor == 0,
                      "a timing-capable solver receives the unified 1.0 step record");
                if (step->h.size == sizeof(MmsPhysicsStepV1)) {
                    Check(step->timelineSpeed == probe.expected.timelineSpeed &&
                          step->stepRateHz == probe.expected.stepRateHz &&
                          step->referenceRateHz == probe.expected.referenceRateHz &&
                          step->frameBudgetSeconds == probe.expected.frameBudgetSeconds,
                          "the host forwards the active step timing");
                    const float wallStep = step->seconds / step->timelineSpeed;
                    Check(std::abs(wallStep - 1.f / float(step->stepRateHz)) <=
                          1e-5f * (1.f + 1.f / float(step->stepRateHz)),
                          "authored step divided by the timeline speed is one wall step");
                }
                for (uint32_t i = 0; i < step->stateCount; ++i) step->output[i] = step->input[i];
                ++probe.stepped;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world) {
                auto& probe = *static_cast<TimingProbe*>(user);
                Check(ps::Busy(), "timing solver destroy callback is guarded");
                ++probe.destroyed;
                delete reinterpret_cast<uint32_t*>(world);
            }};
    }
};
void CheckStepTiming() {
    pb::Select(pb::Engine::Bullet275);
    TimingProbe provider;
    auto api = provider.Api();
    MmsHandle handle = 0;
    Check(ps::Register(&provider, &api, &handle) == MMS_OK && ps::Select(&provider, handle) == MMS_OK,
          "register and activate a timing-aware solver");
    MmsPhysicsSolverInfoV1 info{{sizeof(info), 1, 0}};
    Check(ps::Query(&provider, handle, &info) == MMS_OK &&
          (info.capabilities & MMS_PHYSICS_CAP_STEP_TIMING) != 0,
          "the timing capability is reported to the host");
    Fixture scene;
    // Every playback frame rate keeps the same authored step per wall step:
    // 24, 30, 60 and 120 fps dispatch the rates below.
    struct Case { float speed; uint32_t rate, reference; float budget; };
    for (const auto item : {Case{24.f / 30.f, 60, 60, 0.f}, Case{1.f, 60, 60, .008f},
                            Case{2.f, 60, 48, .008f}, Case{4.f, 120, 60, 0.f}}) {
        const pb::StepTiming timing{item.speed, item.rate, item.reference, item.budget};
        scene.world.SetStepTiming(timing);
        provider.expected = timing;
        const float authoredStep = item.speed / float(item.rate);
        Check(scene.world.stepSimulation(authoredStep, 1, authoredStep) == 1,
              "a host world step carries the member step timing");
    }
    Check(provider.stepped == 4 && provider.created == 1,
          "one provider world serves every timing case");
    // A direct call supplies its own timing; the two-argument call keeps the
    // pre-1.3 defaults (1, 60, 60) so existing callers are unchanged.
    const pb::StepTiming recorded{2.f, 120, 48, .008f};
    provider.expected = recorded;
    Check(pb::Step(scene.world, 2.f / 120.f, recorded), "a direct step forwards its timing");
    provider.expected = pb::StepTiming{};
    Check(pb::Step(scene.world, 1.f / 60.f), "the legacy step keeps the default timing");
    // A solver that did not negotiate the capability keeps receiving the exact
    // 1.0 record even when its host world carries timing.
    SolverProbe legacy;
    const auto legacyApi = legacy.Api();
    MmsHandle legacyHandle = 0;
    Check(ps::Register(&legacy, &legacyApi, &legacyHandle) == MMS_OK &&
          ps::Select(&legacy, legacyHandle) == MMS_OK, "activate a legacy solver");
    Fixture legacyScene;
    legacyScene.world.SetStepTiming({2.f, 240, 48});
    Check(legacyScene.world.stepSimulation(1.f / 120.f, 1, 1.f / 120.f) == 1 && legacy.stepped == 1,
          "a legacy solver steps through the host world without the extended record");
    Check(ps::RevokeOwner(&legacy) && ps::RevokeOwner(&provider), "retire the timing probes");
    Check(provider.created == provider.destroyed, "every timing world was retired");
    std::puts("PASS optional step-timing record, header and wall-step invariant");
}
// A solver that negotiates the optional 1.5 mesh-hull extension.
struct MeshHullProbe {
    unsigned created = 0;
    bool expectHulls = true;
    uint32_t hullCount = 0, bodyIndex = 0, pointCount = 0;
    float firstPoint[3]{};

    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
            MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_MESH_HULLS, this,
            [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& probe = *static_cast<MeshHullProbe*>(user);
                Check(ps::Busy() && scene->h.major == 1 &&
                      scene->h.size == sizeof(MmsPhysicsSceneV1) && scene->h.minor == 0,
                      "mesh-hull solver receives the unified 1.0 create scene");
                probe.hullCount = scene->hullCount;
                if (probe.expectHulls) {
                    Check(scene->hullCount == 1 && scene->hulls &&
                          scene->hulls[0].bodyIndex == 0 &&
                          scene->hulls[0].pointCount == 8 && scene->hulls[0].points,
                          "mesh-hull solver receives one body-local point cloud");
                    if (scene->hullCount == 1) {
                        probe.bodyIndex = scene->hulls[0].bodyIndex;
                        probe.pointCount = scene->hulls[0].pointCount;
                        for (int axis = 0; axis < 3; ++axis)
                            probe.firstPoint[axis] = scene->hulls[0].points[axis];
                    }
                } else {
                    Check(scene->hullCount == 0,
                          "a mesh-hull solver without live meshes keeps the analytic primitives");
                }
                const auto count = new (std::nothrow) uint32_t(scene->bodyCount);
                if (!count) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(count);
                ++probe.created;
                return MMS_OK;
            }, [](void*, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                for (uint32_t i = 0; i < step->stateCount; ++i) step->output[i] = step->input[i];
                (void)world;
                return MMS_OK;
            }, [](void*, MmsPhysicsWorld world) {
                delete reinterpret_cast<uint32_t*>(world);
            }};
    }
};

void CheckMeshHullScene() {
    pb::Select(pb::Engine::Bullet275);
    // Synthetic cube in model space; every vertex is weighted to bone 0.
    std::vector<mdl::PmdVertex> vertices(8);
    for (int corner = 0; corner < 8; ++corner) {
        auto& vertex = vertices[corner];
        vertex = mdl::PmdVertex{};
        vertex.position[0] = (corner & 1) ? 1.f : -1.f;
        vertex.position[1] = (corner & 2) ? 1.f : -1.f;
        vertex.position[2] = (corner & 4) ? 1.f : -1.f;
        vertex.bone[0] = 0;
        vertex.bone[1] = -1;
        vertex.weightPercent = 100;
    }
    Fixture scene;
    mesh_hull_source::RigidBinding binding{&scene.body, 0};
    std::vector<mesh_hull_source::Model> models{{
        mesh_hull::VertexFormat::Pmd, vertices.data(), 8, 1, &binding, 1}};
    {
        mesh_hull_source::Scope scope(models);
        MeshHullProbe probe;
        auto api = probe.Api();
        MmsHandle handle = 0;
        Check(ps::Register(&probe, &api, &handle) == MMS_OK && ps::Select(&probe, handle) == MMS_OK,
              "register and activate a mesh-hull solver");
        Check(pb::Step(scene.world, 1.f / 60.f), "mesh-hull solver creates a world");
        Check(probe.created == 1 && probe.hullCount == 1 && probe.bodyIndex == 0 &&
              probe.pointCount == 8, "the host sends the body-local hull point cloud");
        Check(std::abs(probe.firstPoint[0] + 1.f) < 1e-4f &&
              std::abs(probe.firstPoint[1] + 11.f) < 1e-4f &&
              std::abs(probe.firstPoint[2] + 1.f) < 1e-4f,
              "hull points are expressed in the captured initial body space");
        ps::RevokeOwner(&probe);
    }
    {
        // When a rigid binding carries its authored rest-pose inverse transform,
        // posed world translation must not shift rest-pose vertices in local space.
        Fixture posedScene;
        mesh_hull_source::RigidBinding restBinding{&posedScene.body, 0, true,
            {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
        std::vector<mesh_hull_source::Model> restModels{{
            mesh_hull::VertexFormat::Pmd, vertices.data(), 8, 1, &restBinding, 1}};
        mesh_hull_source::Scope scope(restModels);
        MeshHullProbe probe;
        auto api = probe.Api();
        MmsHandle handle = 0;
        Check(ps::Register(&probe, &api, &handle) == MMS_OK && ps::Select(&probe, handle) == MMS_OK,
              "register mesh-hull solver for rest-inverse check");
        Check(pb::Step(posedScene.world, 1.f / 60.f), "rest-inverse mesh-hull solver creates a world");
        Check(std::abs(probe.firstPoint[0] + 1.f) < 1e-4f &&
              std::abs(probe.firstPoint[1] + 1.f) < 1e-4f &&
              std::abs(probe.firstPoint[2] + 1.f) < 1e-4f,
              "restInverse keeps body-local hull anchored when body starts posed");
        ps::RevokeOwner(&probe);
    }
    {
        MeshHullProbe empty;
        empty.expectHulls = false;
        auto api = empty.Api();
        MmsHandle handle = 0;
        Check(ps::Register(&empty, &api, &handle) == MMS_OK && ps::Select(&empty, handle) == MMS_OK,
              "register a mesh-hull solver without live meshes");
        Fixture fresh;
        Check(pb::Step(fresh.world, 1.f / 60.f), "a mesh-hull solver still creates a world");
        Check(empty.created == 1 && empty.hullCount == 0,
              "without published meshes the solver keeps analytic primitives");
        ps::RevokeOwner(&empty);
    }
    {
        // The host must not send the extended scene to a solver that did not
        // negotiate the capability, even while meshes are published.
        mesh_hull_source::Scope scope(models);
        SolverProbe legacy;
        auto api = legacy.Api();
        MmsHandle handle = 0;
        Check(ps::Register(&legacy, &api, &handle) == MMS_OK && ps::Select(&legacy, handle) == MMS_OK,
              "register a solver without the mesh-hull capability");
        Fixture legacyScene;
        Check(pb::Step(legacyScene.world, 1.f / 120.f) && legacy.created == 1 &&
              legacy.stepped == 1, "a legacy solver keeps the 1.0 create scene");
        ps::RevokeOwner(&legacy);
    }
    std::puts("PASS mesh-hull create scene, body-local points and legacy fallback");
}
void CheckExternalSolver() {
    pb::Select(pb::Engine::Bullet275);
    SolverProbe provider;
    MmsHandle handle = 0;
    auto api = provider.Api();
    api.h.minor = 3;
    Check(ps::Register(&provider, &api, &handle) == MMS_E_VERSION && !handle, "reject unsupported provider version");
    api.h.minor = 0;
    Check(ps::Register(&provider, &api, &handle) == MMS_OK && handle, "register negotiated provider");
    api.capabilities = 0;
    MmsPhysicsSolverInfoV1 info{{sizeof(info), 1, 0}};
    Check(ps::Query(&provider, handle, &info) == MMS_OK && info.capabilities == MMS_PHYSICS_CAP_SPHERE && !info.active,
          "probe copied capabilities before explicit activation");
    Check(ps::Select(&info, handle) == MMS_E_NOT_FOUND, "another owner cannot select the provider");
    Check(ps::Select(&provider, handle) == MMS_OK &&
          ps::Query(&provider, handle, &info) == MMS_OK && info.active, "activate provider");

    constexpr float dt = 1.f/120.f;
    Fixture first, second;
    Check(pb::Step(first.world, dt) && pb::Step(first.world, dt) && pb::Step(second.world, dt),
          "two scenes use independent provider worlds");
    Check(provider.created == 2 && provider.stepped == 3 &&
          first.body.getWorldTransform().getOrigin().x() == 2.f &&
          second.body.getWorldTransform().getOrigin().x() == 1.f &&
          second.body.getLinearVelocity().x() == 2.f, "publish each complete result into the correct scene");

    first.body.setCollisionFlags(first.body.getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
    Check(!pb::Step(first.world, dt) && provider.stepped == 3 && provider.destroyed == 1,
          "missing kinematic capability retires the incompatible provider world");
    first.body.setCollisionFlags(first.body.getCollisionFlags() & ~btCollisionObject::CF_KINEMATIC_OBJECT);
    first.world.removeRigidBody(&first.body);
    second.world.addRigidBody(&first.body);
    provider.invalid = true;
    Check(!pb::Step(second.world, dt) && first.body.getWorldTransform().getOrigin().x() == 2.f &&
          second.body.getWorldTransform().getOrigin().x() == 1.f, "one invalid record leaves every native body untouched");
    second.world.removeRigidBody(&first.body);
    first.world.addRigidBody(&first.body);
    provider.invalid = false;
    Check(pb::Step(second.world, dt), "provider can recreate a world after a rejected result");
    Check(ps::RevokeOwner(&provider) && provider.created == provider.destroyed && ps::Active() == 0,
          "retire all provider worlds before unloading the owner");
    Check(ps::Query(&provider, handle, &info) == MMS_E_NOT_FOUND && !pb::Step(second.world, dt),
          "removed provider cannot be called and fallback remains available");
    std::puts("PASS external solver negotiation, capabilities, isolation, writeback and retirement");
}
void CheckHostDrivenBodyPoses() {
    pb::Select(pb::Engine::Bullet275);
    Fixture scene;
    btRigidBody anchor{0.f, nullptr, &scene.shape};
    btRigidBody animated{0.f, nullptr, &scene.shape};
    const btTransform anchorPose(btQuaternion::getIdentity(), btVector3(-4, 0, 0));
    const btTransform animatedPose(btQuaternion::getIdentity(), btVector3(4, 0, 0));
    anchor.setWorldTransform(anchorPose);
    animated.setWorldTransform(animatedPose);
    animated.setCollisionFlags(btCollisionObject::CF_KINEMATIC_OBJECT);
    scene.world.addRigidBody(&anchor);
    scene.world.addRigidBody(&animated);
    SolverProbe provider;
    provider.onlyFirstDynamic = true;
    auto api = provider.Api(MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_KINEMATIC);
    MmsHandle handle = 0;
    Check(ps::Register(&provider, &api, &handle) == MMS_OK && ps::Select(&provider, handle) == MMS_OK,
          "activate solver for mixed motion types");

    constexpr float dt = 1.f / 120.f;
    provider.moveBody = 1;
    Check(!pb::Step(scene.world, dt), "reject a solver that translates a static body");
    Check(scene.body.getWorldTransform().getOrigin().x() == 0.f &&
          scene.body.getLinearVelocity().x() == 0.f && anchor.getWorldTransform() == anchorPose,
          "static pose violation rejects all writes in the batch");

    provider.moveBody = -1;
    provider.rotateBody = 2;
    provider.rotation = .5f;
    Check(!pb::Step(scene.world, dt), "reject a solver that rotates a kinematic body");
    Check(scene.body.getWorldTransform().getOrigin().x() == 0.f && animated.getWorldTransform() == animatedPose,
          "kinematic pose violation rejects all writes in the batch");
    Check(scene.world.stepSimulation(dt, 1, dt) == 1 &&
          scene.body.getWorldTransform().getOrigin().x() == 0.f &&
          scene.body.getWorldTransform().getOrigin().y() < 10.f && animated.getWorldTransform() == animatedPose,
          "the native step falls back to Bullet 2.75 after a pose violation");

    provider.rotation = .00001f;
    Check(pb::Step(scene.world, dt) && scene.body.getWorldTransform().getOrigin().x() == 1.f &&
          anchor.getWorldTransform() == anchorPose && animated.getWorldTransform() == animatedPose,
          "accept equivalent solver matrices without writing back host-driven poses");
    Check(provider.created == 4 && provider.destroyed == 3 && ps::Unregister(&provider, handle) == MMS_OK &&
          provider.destroyed == 4, "each rejected world retires once and the solver can recover");
    scene.world.removeRigidBody(&animated);
    scene.world.removeRigidBody(&anchor);
    std::puts("PASS external solver static and kinematic pose authority");
}
void CheckSolverWorldRetirement() {
    pb::Select(pb::Engine::Bullet275);
    Fixture first, second, third;
    SolverProbe oldProvider, newProvider;
    const auto oldTable = oldProvider.Api(), newTable = newProvider.Api();
    MmsHandle oldHandle = 0, newHandle = 0;
    Check(ps::Register(&oldProvider, &oldTable, &oldHandle) == MMS_OK &&
          ps::Register(&newProvider, &newTable, &newHandle) == MMS_OK && oldHandle != newHandle &&
          ps::Select(&oldProvider, oldHandle) == MMS_OK, "register and select independent providers");

    constexpr float dt = 1.f / 120.f;
    Check(pb::Step(first.world, dt) && pb::Step(second.world, dt) && pb::Step(third.world, dt) &&
          oldProvider.created == 3, "each host world owns a separate instance of the active provider");
    oldProvider.releaseOnStep = &second.world;
    oldProvider.releaseOnDestroy = &third.world;
    const bool retiredOutsideCallback = pb::Step(first.world, dt) && oldProvider.destroyed == 2 && oldProvider.created == 3;
    if (!retiredOutsideCallback) {
        ps::RevokeOwner(&oldProvider);
        ps::RevokeOwner(&newProvider);
    }
    Check(retiredOutsideCallback,
          "release during step and nested release during destroy both retire after the callback");
    Check(ps::Select(&newProvider, newHandle) == MMS_OK && oldProvider.destroyed == 3,
          "switching providers retires every remaining instance of the old provider");
    Check(pb::Step(first.world, dt) && pb::Step(second.world, dt) && newProvider.created == 2 &&
          oldProvider.stepped == 4 && newProvider.stepped == 2,
          "only the new provider creates and steps the reused host worlds");
    Check(ps::Select(&oldProvider, 0) == MMS_E_NOT_FOUND &&
          ps::Unregister(&oldProvider, newHandle) == MMS_E_NOT_FOUND && ps::RevokeOwner(&oldProvider) &&
          ps::Active() == newHandle && newProvider.destroyed == 0,
          "revoking or stopping an inactive owner leaves the active owner's worlds intact");

    pb::Select(pb::Engine::Bullet275);
    Check(ps::Active() == 0 && newProvider.destroyed == 2 && !pb::Step(first.world, dt),
          "restoring the built-in path retires the selected provider and yields to native stepping");
    Check(first.world.stepSimulation(dt, 1, dt) == 1 && first.body.getWorldTransform().getOrigin().y() < 10.f,
          "the built-in step advances the existing native world after deactivation");
    Check(ps::Select(&newProvider, newHandle) == MMS_OK && pb::Step(first.world, dt) && pb::Step(second.world, dt) &&
          pb::Step(third.world, dt) && newProvider.created == 5,
          "the inactive provider creates fresh worlds when it is selected again");
    newProvider.releaseOnDestroy = &second.world;
    pb::Release(first.world);
    Check(newProvider.destroyed == 4 && ps::RevokeOwner(&newProvider) && newProvider.destroyed == 5,
          "ordinary release can retire a second world and unloading destroys the remaining instance");
    std::puts("PASS external solver deferred world release, provider switching and owner retirement");
}
struct SoftFixture {
    mikumikustudio::DynamicsWorld& world;
    btVector3 points[2];
    btScalar masses[2]{0, 1};
    btSoftBody cloth;

    SoftFixture(mikumikustudio::DynamicsWorld& host, float x)
        : world(host), points{btVector3(x, 20, 0), btVector3(x + 1, 20, 0)},
          cloth(&host.getWorldInfo(), 2, points, masses) {
        cloth.appendLink(0, 1);
        world.addSoftBody(&cloth);
    }
    ~SoftFixture() { world.removeSoftBody(&cloth); }
};
struct SoftWorldProbe {
    struct Instance {
        uint32_t rigidCount;
        unsigned rigidSteps = 0, softSteps = 0;
        float pinnedX = 0;
    };
    unsigned created = 0, destroyed = 0, rigidSteps = 0, softSteps = 0;
    bool reject = false;
    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
            MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_SOFT_BODY, this,
            [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& probe = *static_cast<SoftWorldProbe*>(user);
                Check(ps::Busy() && scene->h.major == 1 && scene->bodyCount <= 1,
                      "world soft solver receives the rigid scene, including empty scenes");
                const auto instance = new (std::nothrow) Instance{scene->bodyCount};
                if (!instance) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(instance);
                ++probe.created;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                auto& probe = *static_cast<SoftWorldProbe*>(user);
                auto& instance = *reinterpret_cast<Instance*>(world);
                Check(instance.rigidCount == 1 && step->stateCount == 1,
                      "soft-only world skips the rigid callback");
                *step->output = *step->input;
                ++instance.rigidSteps;
                ++probe.rigidSteps;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world) {
                Check(ps::Busy(), "world soft solver destroy is guarded");
                ++static_cast<SoftWorldProbe*>(user)->destroyed;
                delete reinterpret_cast<Instance*>(world);
            },
            [](void* user, MmsPhysicsWorld world, const MmsPhysicsSoftStepV1* step) -> MmsResult {
                auto& probe = *static_cast<SoftWorldProbe*>(user);
                auto& instance = *reinterpret_cast<Instance*>(world);
                Check(ps::Busy() && ps::Select(user, 0) == MMS_E_BUSY, "world soft step bars solver changes");
                Check(step->h.size == sizeof(*step) && step->h.major == 1 && step->h.minor == 0 &&
                      step->seconds == 1.f / 120.f && step->nodeCount == 2 && step->linkCount == 1 &&
                      step->nodes[0].inverseMass == 0 && step->nodes[1].inverseMass == 1,
                      "world soft step uses the existing fixed-step data contract");
                Check(!instance.rigidCount || instance.rigidSteps == instance.softSteps + 1,
                      "rigid and soft callbacks use the same instance in step order");
                if (!instance.softSteps) instance.pinnedX = step->nodes[0].predicted[0];
                Check(instance.pinnedX == step->nodes[0].predicted[0], "interleaved worlds retain independent handles");
                ++instance.softSteps;
                ++probe.softSteps;
                for (uint32_t i = 0; i < step->nodeCount; ++i)
                    for (int axis = 0; axis < 3; ++axis)
                        step->positions[i].position[axis] = step->nodes[i].predicted[axis];
                step->positions[1].position[0] += probe.reject ? 100.f : .02f;
                if (probe.reject) step->positions[0].position[0] += 1.f;
                return MMS_OK;
            }, nullptr, nullptr};
    }
};
void CheckSoftSolverWorlds() {
    pb::Select(pb::Engine::Bullet275);
    SoftWorldProbe probe;
    Fixture mixed, softOnly;
    softOnly.world.removeRigidBody(&softOnly.body);
    SoftFixture mixedCloth(mixed.world, -5), separateCloth(softOnly.world, 5);
    auto api = probe.Api();
    MmsHandle handle = 0;
    api.h.size = sizeof(MmsPhysicsSolverV1) - 8;
    Check(ps::Register(&probe, &api, &handle) == MMS_E_ARGUMENT && !handle,
          "reject an undersized world-aware solver table");
    api.h.size = sizeof(api);
    auto noCallback = api;
    noCallback.stepSoftWorld = nullptr;
    Check(ps::Register(&probe, &noCallback, &handle) == MMS_E_ARGUMENT && !handle,
          "a world-aware solver advertising soft bodies must provide the function");
    Check(ps::Register(&probe, &api, &handle) == MMS_OK && ps::Select(&probe, handle) == MMS_OK,
          "register and activate a world-aware soft solver");
    constexpr float dt = 1.f / 120.f;
    mixed.world.stepSimulation(dt, 1, dt);
    softOnly.world.stepSimulation(dt, 1, dt);
    mixed.world.stepSimulation(dt, 1, dt);
    softOnly.world.stepSimulation(dt, 1, dt);
    Check(probe.created == 2 && probe.rigidSteps == 2 && probe.softSteps == 4 && !probe.destroyed,
          "mixed and soft-only simulation reuse independent worlds");
    Check(mixedCloth.cloth.m_nodes[1].m_x.x() > -3.97f &&
          separateCloth.cloth.m_nodes[1].m_x.x() > 6.03f &&
          mixedCloth.cloth.m_nodes[1].m_v.x() > 1.f &&
          mixedCloth.cloth.m_nodes[0].m_x.x() == -5.f,
          "soft positions and velocity publish together, preserving the pinned node");

    probe.reject = true;
    softOnly.world.stepSimulation(dt, 1, dt);
    Check(probe.destroyed == 1 && separateCloth.cloth.m_nodes[0].m_x.x() == 5.f &&
          std::abs(separateCloth.cloth.m_nodes[1].m_x.x() - 6.f) < .5f,
          "invalid soft output rejects the whole batch and retires that world");
    probe.reject = false;
    softOnly.world.stepSimulation(dt, 1, dt);
    mixed.world.stepSimulation(dt, 1, dt);
    Check(probe.created == 3 && probe.destroyed == 1 && probe.rigidSteps == 3 && probe.softSteps == 7,
          "fallback recreates only the rejected world");
    Check(ps::RevokeOwner(&probe) && probe.destroyed == probe.created,
          "unload destroys world-aware soft instances before retiring the provider");
    softOnly.world.addRigidBody(&softOnly.body);
    std::puts("PASS world-aware soft solver isolation, soft-only worlds and rejected writeback");
}
constexpr const char* kEngineSettingsSchema = R"({
  "schemaVersion": 1,
  "items": [
    {"id": "limit", "kind": "int",
     "label": {"zh": "\u9650\u5236", "en": "Limit", "ja": "\u4e0a\u9650"},
     "default": 8, "min": 1, "max": 8},
    {"id": "device", "kind": "enum",
     "label": {"zh": "\u8bbe\u5907", "en": "Device", "ja": "\u30c7\u30d0\u30a4\u30b9"},
     "default": "cpu",
     "options": [
       {"value": "cpu", "label": {"zh": "CPU", "en": "CPU", "ja": "CPU"}},
       {"value": "cuda", "label": {"zh": "CUDA", "en": "CUDA", "ja": "CUDA"}, "available": false}
     ]}
  ]
})";

struct EngineSettingsProbe {
    std::string schema;
    std::string lastJson;
    unsigned applies = 0, created = 0;
    bool appliedBeforeCreate = false;

    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
                MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_ENGINE_SETTINGS, this,
                [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                    auto& probe = *static_cast<EngineSettingsProbe*>(user);
                    probe.appliedBeforeCreate = probe.applies != 0;
                    ++probe.created;
                    const auto count = new (std::nothrow) uint32_t(scene->bodyCount);
                    if (!count) return MMS_E_MEMORY;
                    *out = reinterpret_cast<MmsPhysicsWorld>(count);
                    return MMS_OK;
                }, [](void*, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                    for (uint32_t i = 0; i < step->stateCount; ++i) step->output[i] = step->input[i];
                    (void)world;
                    return MMS_OK;
                }, [](void*, MmsPhysicsWorld world) {
                    delete reinterpret_cast<uint32_t*>(world);
                },
                nullptr,
            [](void* user) -> const char* {
                return static_cast<EngineSettingsProbe*>(user)->schema.c_str();
            },
            [](void* user, const char* json) -> MmsResult {
                auto& probe = *static_cast<EngineSettingsProbe*>(user);
                ++probe.applies;
                probe.lastJson = json ? json : "";
                return MMS_OK;
            }};
    }
};

void CheckEngineSettingsBeforeCreate() {
    namespace fs = std::filesystem;
    namespace engine = mikumikustudio::physics_engine_settings;
    const auto settingsFile = mikumikustudio::system_settings::Path();
    std::error_code ignored;
    const bool existed = fs::exists(settingsFile, ignored);
    std::string before;
    if (existed) {
        std::ifstream input(settingsFile, std::ios::binary);
        before.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    const auto engineWide = L"engine-settings-probe-" + std::to_wstring(GetCurrentProcessId());
    const auto engineKey = mikumikustudio::plugins::Utf8(engineWide);
    pb::Select(pb::Engine::Bullet275);
    {
        EngineSettingsProbe probe;
        probe.schema = kEngineSettingsSchema;
        auto api = probe.Api();
        MmsHandle handle = 0;
        Check(ps::Register(&probe, &api, &handle, engineWide) == MMS_OK &&
              ps::Select(&probe, handle) == MMS_OK,
              "register a solver with engine-specific settings");
        Check(ps::HasEngineSettings(handle) &&
              ps::EngineSettingsSchemaJson(handle) == probe.schema,
              "the host reads the solver schema before creating a world");
        Check(engine::SavePersisted(engineKey, R"({"device":"cpu","limit":4})"),
              "seed persisted engine settings");
        Fixture scene;
        Check(pb::Step(scene.world, 1.f / 60.f), "a host step creates the settings-capable world");
        Check(probe.applies == 1 && probe.created == 1 && probe.appliedBeforeCreate,
              "persisted engine settings are applied before the first world creation");
        Check(probe.lastJson == R"({"device":"cpu","limit":4})",
              "the solver receives the normalized persisted values");
        ps::RevokeOwner(&probe);
    }
    {
        EngineSettingsProbe probe;
        probe.schema = kEngineSettingsSchema;
        auto api = probe.Api();
        MmsHandle handle = 0;
        const auto other = engineWide + L"-defaults";
        Check(ps::Register(&probe, &api, &handle, other) == MMS_OK &&
              ps::Select(&probe, handle) == MMS_OK,
              "register a second solver without persisted values");
        Fixture scene;
        Check(pb::Step(scene.world, 1.f / 60.f), "the second host step creates its world");
        Check(probe.appliedBeforeCreate && probe.lastJson == R"({"device":"cpu","limit":8})",
              "the schema defaults reach a solver without persisted values");
        ps::RevokeOwner(&probe);
    }
    if (existed) {
        std::ofstream output(settingsFile, std::ios::binary | std::ios::trunc);
        output.write(before.data(), static_cast<std::streamsize>(before.size()));
    } else {
        fs::remove(settingsFile, ignored);
    }
    std::puts("PASS engine-specific settings applied before the first world creation");
}
void CheckPluginSolver(const wchar_t* fixture, const wchar_t* root) {
    namespace fs = std::filesystem;
    using mikumikustudio::plugins::Manager;
    const auto install = fs::absolute(root) / (L"physics-plugin-" + std::to_wstring(GetCurrentProcessId()) +
                                             L"-" + std::to_wstring(GetTickCount64()));
    const auto package = install / L"PLUGINS/test-provider";
    Check(fs::create_directories(package), "stage isolated native solver package");
    const auto entry = package / L"physics_solver_fixture.dll";
    Check(fs::copy_file(fixture, entry), "install solver fixture without plugin.json");
    Fixture scene, otherScene;
    Manager manager(install / L"data", [](const std::string& message) { std::puts(message.c_str()); });
    manager.Load(install / L"PLUGINS");
    const auto plugins = manager.Status();
    Check(plugins.size() == 1 && plugins[0].stage == "started", "native loader negotiated the public physics service");
    const auto choices = ps::Choices();
    Check(choices.size() == 1 && choices[0].handle == ps::Active() && !choices[0].name.empty(),
          "loaded solver has a selectable name in the host");
    const auto pluginSchema = ps::EngineSettingsSchemaJson(choices[0].handle);
    Check(ps::HasEngineSettings(choices[0].handle) &&
          pluginSchema.find("\"device\"") != std::string::npos &&
          pluginSchema.find("\"substeps\"") != std::string::npos,
          "loaded solver publishes its engine-specific settings schema");
    // Publish a synthetic mesh for both fixture bodies so the loaded 1.5
    // solver can build the body-local hulls the host passes to create.
    std::vector<mdl::PmdVertex> hullVertices(8);
    for (int corner = 0; corner < 8; ++corner) {
        auto& vertex = hullVertices[corner];
        vertex = mdl::PmdVertex{};
        vertex.position[0] = (corner & 1) ? 1.f : -1.f;
        vertex.position[1] = (corner & 2) ? 1.f : -1.f;
        vertex.position[2] = (corner & 4) ? 1.f : -1.f;
        vertex.bone[0] = 0;
        vertex.bone[1] = -1;
        vertex.weightPercent = 100;
    }
    mesh_hull_source::RigidBinding hullBindings[2] = {
        {&scene.body, 0}, {&otherScene.body, 0}};
    std::vector<mesh_hull_source::Model> hullModels{{mesh_hull::VertexFormat::Pmd,
        hullVertices.data(), 8, 1, hullBindings, 2}};
    mesh_hull_source::Scope hullScope(hullModels);
    pb::Select(pb::Engine::Bullet275);
    Check(ps::Active() == 0 && ps::SelectFromHost(choices[0].handle) == MMS_OK,
          "the host can switch back to a registered solver without restarting the plugin");
    Check(scene.world.stepSimulation(1.f/120.f, 1, 1.f/120.f) == 1 &&
          scene.body.getWorldTransform().getOrigin().y() == 17.f, "normal physics step applies the loaded solver");
    Check(otherScene.world.stepSimulation(1.f/120.f, 1, 1.f/120.f) == 1 &&
          otherScene.body.getWorldTransform().getOrigin().y() == 17.f &&
          scene.body.getWorldTransform().getOrigin().y() == 17.f,
          "a second host world has independent state in the loaded solver");
    Check(ps::ApplyEngineSettings(choices[0].handle, R"({"device":"cpu","substeps":4})") == MMS_OK,
          "the host can update the loaded solver's engine settings");
    Check(manager.Stop() && ps::Active() == 0 && !GetModuleHandleW(entry.filename().c_str()),
          "unload retires worlds before Stop and frees the plugin");
    Check(ps::Choices().empty() && ps::SelectFromHost(choices[0].handle) == MMS_E_NOT_FOUND,
          "unloaded providers disappear and old menu choices cannot select them");
    std::puts("PASS native solver plugin service, mesh-hull create and unload");
}
void CheckFrozenKinematicScale() {
    namespace simulation = mikumikustudio::physics_simulation;
    using mikumikustudio::plugins::EvaluationSceneFrameData;
    using mikumikustudio::plugins::EvaluationSceneModels;
    simulation::Store store;
    const MmsObjectRef model{{21, 12}, 3};
    const MmsPhysicsSimulationConfigV1 config{{sizeof(config), 1, 0}, 60, 10, {}, .2f, 0, 0};
    const auto capture = [&](uint32_t, uint32_t, simulation::ProjectCapture& data) {
        data.info = {{sizeof(data.info), 1, 0}, 1, 2, 1, 0};
        auto& body = data.bodies.emplace_back();
        body.id = 7;
        body.shape = MMS_PHYSICS_SHAPE_SPHERE;
        body.motion = MMS_PHYSICS_MOTION_KINEMATIC;
        body.size[0] = .5f;
        auto& state = data.states.emplace_back();
        state.id = body.id;
        state.world[0] = state.world[5] = state.world[10] = state.world[15] = 1;
        data.bindings.push_back({{sizeof(MmsPhysicsSimulationBindingV1), 1, 0}, model, body.id, 0, 0});
        data.kinematics.push_back({model, 0, body.id, {1,0,0,0, 0,1,0,0, 0,0,1,0, 3,0,0,1}});
        return MMS_OK;
    };
    MmsHandle handle{};
    Check(store.CreateFromProject(&store, &config, &handle, capture) == MMS_OK, "capture kinematic scale fixture");
    EvaluationSceneFrameData frame;
    auto models = std::make_shared<EvaluationSceneModels>();
    models->push_back({model, {{1, 1}}});
    frame.models = std::move(models);
    frame.readImpulse = [](uint32_t, uint32_t, MmsEvaluationImpulseV1*, uint32_t* count) {
        *count = 0;
        return MMS_OK;
    };
    float scale = 2;
    frame.sample = [&](uint32_t, uint32_t, MmsEvaluationScenePoseV1& out) {
        out.rigid[0] = out.rigid[5] = out.rigid[10] = out.rigid[15] = 1;
        out.scaled[0] = scale;
        out.scaled[5] = out.scaled[10] = out.scaled[15] = 1;
        out.scaled[12] = 2;
        return MMS_OK;
    };
    const auto read = [&](uint64_t, uint64_t, const simulation::FrameVisitor& visit) { return visit(frame); };
    const MmsPhysicsSimulationTickV1 tick{{sizeof(tick), 1, 0}, 0, 0, nullptr, nullptr};
    MmsPhysicsSimulationStateV1 stateInfo{};
    Check(store.TickFromFrame(&store, handle, &tick, true, read) == MMS_E_UNSUPPORTED &&
          store.Describe(&store, handle, MMS_PHYSICS_SIMULATION_STAGED, &stateInfo) == MMS_E_NOT_READY &&
          store.Describe(&store, handle, MMS_PHYSICS_SIMULATION_COMMITTED, &stateInfo) == MMS_OK &&
          stateInfo.tick == 0, "shape-changing pose leaves the domain unchanged");
    Check(store.TickFromFrame(&store, handle, &tick, false, read) == MMS_OK &&
          store.Discard(&store, handle) == MMS_OK, "1.1 impulse-only path does not request poses");
    scale = 1;
    MmsPhysicsStateV1 output{};
    Check(store.TickFromFrame(&store, handle, &tick, true, read) == MMS_OK &&
          store.Read(&store, handle, MMS_PHYSICS_SIMULATION_STAGED, 0, 1, &output) == MMS_OK &&
          output.world[12] == 5 && std::abs(output.linearVelocity[0] - 5 * config.ticksPerSecond) < 1e-3f,
          "standalone drive derives its velocity from the committed pose and the new bind offset");
    std::puts("PASS frozen kinematic drive scale admission and rigid pivot displacement");
}
void CheckFrozenBoneSeedFlag() {
    namespace simulation = mikumikustudio::physics_simulation;
    using mikumikustudio::plugins::EvaluationSceneFrameData;
    using mikumikustudio::plugins::EvaluationSceneModels;
    simulation::Store store;
    const MmsObjectRef model{{10, 20}, 3};
    const MmsPhysicsSimulationConfigV1 config{{sizeof(config), 1, 0}, 60, 10, {}, .2f, 0, 0};
    const auto capture = [&](uint32_t, uint32_t, simulation::ProjectCapture& data) {
        data.info = {{sizeof(data.info), 1, 0}, 1, 0, 1, 0};
        auto& body = data.bodies.emplace_back();
        body.id = 37;
        body.shape = MMS_PHYSICS_SHAPE_SPHERE;
        body.motion = MMS_PHYSICS_MOTION_DYNAMIC;
        body.mass = 1;
        body.size[0] = .5f;
        auto& state = data.states.emplace_back();
        state.id = body.id;
        state.world[0] = state.world[5] = state.world[10] = state.world[15] = 1;
        state.world[12] = 7;
        data.bindings.push_back({{sizeof(MmsPhysicsSimulationBindingV1), 1, 0}, model, body.id, 0, 0});
        data.dynamics.push_back({model, 0, 0, 0, 2, {1,0,0,0, 0,1,0,0, 0,0,1,0, -3,0,0,1}});
        return MMS_OK;
    };
    MmsHandle handle{};
    Check(store.CreateFromProject(&store, &config, &handle, capture) == MMS_OK, "capture bone readback");
    EvaluationSceneFrameData frame;
    auto models = std::make_shared<EvaluationSceneModels>();
    models->push_back({model, {{99, 1}}});
    frame.models = std::move(models);
    frame.physicsDisabled = [](uint32_t, uint32_t, bool& disabled) { disabled = true; return true; };
    const auto read = [&](uint64_t, uint64_t, const simulation::FrameVisitor& visit) { return visit(frame); };
    MmsPhysicsSimulationBoneSeedV1 result{};
    Check(store.ReadBoneSeed(&store, handle, MMS_PHYSICS_SIMULATION_COMMITTED, 0, 0, &result, read) == MMS_OK &&
          result.flags == MMS_PHYSICS_SIMULATION_BONE_PHYSICS_DISABLED && result.world[12] == 4 &&
          result.bodyId == 37 && result.bone.lo == 99 && result.rigidMode == 2,
          "capture readback mode and key disable flag without changing the raw matrix");
    std::puts("PASS frozen bone seed physics-disabled flag and inverse bind");
}
void CheckPrepareWorldAndSteadyStateOptimizations() {
    pb::Select(pb::Engine::Bullet275);
    // 1. Overlapping bodies stepped by an external rigid solver skip redundant
    //    Bullet 2.75 collision detection when no soft bodies, actions, or tick
    //    callbacks exist, and run it once an action is attached.
    Fixture scene;
    btDefaultMotionState secondMotion{btTransform(btQuaternion::getIdentity(), btVector3(0, 10, 0))};
    btRigidBody secondBody{1.f, &secondMotion, &scene.shape, btVector3(.1f, .1f, .1f)};
    secondBody.setActivationState(DISABLE_DEACTIVATION);
    scene.world.addRigidBody(&secondBody);

    struct PassThroughSolver {
        unsigned created = 0, stepped = 0;
        uint32_t lastHullCount = 0;
        uint32_t lastJointCount = 0;
        MmsPhysicsSolverV1 Api() {
            return {{sizeof(MmsPhysicsSolverV1), 1, 0},
                MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_SPRING_6DOF | MMS_PHYSICS_CAP_MESH_HULLS, this,
                [](void* user, const MmsPhysicsSceneV1* s, MmsPhysicsWorld* out) -> MmsResult {
                    auto& self = *static_cast<PassThroughSolver*>(user);
                    ++self.created;
                    self.lastHullCount = s->hullCount;
                    self.lastJointCount = s->jointCount;
                    *out = reinterpret_cast<MmsPhysicsWorld>(new (std::nothrow) uint32_t(s->bodyCount));
                    return *out ? MMS_OK : MMS_E_MEMORY;
                }, [](void* user, MmsPhysicsWorld, const MmsPhysicsStepV1* st) -> MmsResult {
                    auto& self = *static_cast<PassThroughSolver*>(user);
                    ++self.stepped;
                    for (uint32_t i = 0; i < st->stateCount; ++i) st->output[i] = st->input[i];
                    return MMS_OK;
                }, [](void*, MmsPhysicsWorld w) { delete reinterpret_cast<uint32_t*>(w); }};
        }
    };
    PassThroughSolver solver;
    auto api = solver.Api();
    MmsHandle handle = 0;
    Check(ps::Register(&solver, &api, &handle) == MMS_OK && ps::Select(&solver, handle) == MMS_OK,
          "register external pass-through solver");

    // 2. Attach a PlaybackSpringConstraint + lazy mesh-hull scope and prewarm via PrepareWorld.
    btTransform frameA, frameB;
    frameA.setIdentity(); frameB.setIdentity();
    mikumikustudio::PlaybackSpringConstraint spring(scene.body, secondBody, frameA, frameB, true);
    scene.world.addConstraint(&spring, true);

    std::vector<mdl::PmdVertex> vertices(8);
    for (int corner = 0; corner < 8; ++corner) {
        auto& v = vertices[corner];
        v = mdl::PmdVertex{};
        v.position[0] = (corner & 1) ? 1.f : -1.f;
        v.position[1] = (corner & 2) ? 1.f : -1.f;
        v.position[2] = (corner & 4) ? 1.f : -1.f;
        v.bone[0] = 0; v.bone[1] = -1; v.weightPercent = 100;
    }
    mdl::RigidRecord rigidRec{};
    rigidRec.body = &scene.body;
    rigidRec.boneIndex = 0;
    rigidRec.invTransform[0] = rigidRec.invTransform[5] = rigidRec.invTransform[10] = rigidRec.invTransform[15] = 1.f;
    mdl::ModelRecord modelRec{};
    modelRec.rawVertices = vertices.data();
    modelRec.vertexCount = 8;
    modelRec.boneCount = 1;
    modelRec.rigidTable = &rigidRec;
    modelRec.rigidCount = 1;
    const mdl::ModelRecord* recordPtrs[1] = {&modelRec};
    {
        mesh_hull_source::Scope lazyScope(recordPtrs, 1);
        Check(pb::PrepareWorld(scene.world), "PrepareWorld succeeds for active external solver");
        Check(solver.created == 1 && solver.stepped == 0 &&
              solver.lastHullCount == 1 && solver.lastJointCount == 1,
              "PrepareWorld creates the external world with lazy hulls and joints without stepping");
    }

    // Steady-state steps reuse cached constraint pointers and skip redundant Bullet 2.75 collision detection.
    Check(scene.world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f) == 1, "first steady-state external step");
    Check(scene.world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f) == 1, "second steady-state external step");
    Check(solver.created == 1 && solver.stepped == 2, "steady-state steps reuse the prewarmed world");
    Check(scene.dispatcher.getNumManifolds() == 0,
          "rigid-only external step skips redundant Bullet 2.75 collision detection");

    // Removing a constraint invalidates the cached constraint table and recreates the external world.
    scene.world.removeConstraint(&spring);
    Check(scene.world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f) == 1, "step after removing constraint");
    Check(solver.created == 2 && solver.stepped == 3 && solver.lastJointCount == 0,
          "constraint removal refreshes cached topology and recreates external world");

    // Attaching an action restores host-side collision detection for external steps.
    CountAction action;
    scene.world.addAction(&action);
    Check(scene.world.stepSimulation(1.f / 60.f, 1, 1.f / 60.f) == 1, "external step with action attached");
    Check(action.steps == 1 && scene.dispatcher.getNumManifolds() > 0,
          "external step runs host collision detection when actions are registered");
    scene.world.removeAction(&action);

    Check(ps::RevokeOwner(&solver), "retire pass-through optimization solver");
    scene.world.removeRigidBody(&secondBody);
    pb::Select(pb::Engine::Bullet275);
    std::puts("PASS PrepareWorld, lazy mesh hulls, cached constraints and redundant collision skip");
}
int wmain(int argc, wchar_t** argv) {
    Check(argc == 1 || argc == 3, "usage: physics_backend_tests [SOLVER_DLL TEST_DIRECTORY]");
    Check(pb::Selected()==pb::Engine::Bullet275,"Bullet 2.75 is the default built-in engine");
    RunGravity(pb::Engine::Bullet275);
    CheckMovedGround();
    CheckKinematicContact(pb::Engine::Bullet275, 1, .2f);
    CheckKinematicContact(pb::Engine::Bullet275, 2, .35f);
    CheckJointStop(pb::Engine::Bullet275, .5f);
    CheckJointStop(pb::Engine::Bullet275, .35f);
    CheckJointStop(pb::Engine::Bullet275, .5f, 3e20f);
    CheckForceDamping(pb::Engine::Bullet275, 1.f);
    CheckForceDamping(pb::Engine::Bullet275, .75f);
    std::puts("PASS live animation velocities, contact ERP and 6DOF stop ERP on built-in Bullet 2.75");
    CheckCompatibilityFallback();
    CheckStepTiming();
    CheckExternalSolver();
    CheckHostDrivenBodyPoses();
    CheckSolverWorldRetirement();
    CheckSoftSolverWorlds();
    CheckFrozenKinematicScale();
    CheckFrozenBoneSeedFlag();
    CheckMeshHullScene();
    CheckEngineSettingsBeforeCreate();
    CheckPrepareWorldAndSteadyStateOptimizations();
    if (argc == 3) CheckPluginSolver(argv[1], argv[2]);
    std::puts("PASS native CPU physics backend selection");
}
