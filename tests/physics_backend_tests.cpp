#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h"
#include "btBulletDynamicsCommon.h"
#include "BulletDynamics/Dynamics/btActionInterface.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace pb=mikumikustudio::physics_backend;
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
    if (engine==pb::Engine::Bullet3) {
        Check(pb::Step(scene.world,dt),"Bullet3 module is active");
        pb::Release(scene.world);
        Check(pb::Step(scene.world,dt),"Bullet3 scene rebuild");
    }
    std::printf("PASS %ls gravity position=%.8g velocity=%.8g\n",pb::Name(),actual,velocity);
}
void CheckMovedGround() {
    pb::Select(pb::Engine::Bullet3);
    Fixture scene;
    btStaticPlaneShape plane{btVector3(0,1,0),0};
    btRigidBody ground{0.f,nullptr,&plane};
    scene.world.addRigidBody(&ground);
    constexpr float dt=1.f/120.f;
    for (int i=0;i<240;++i) scene.world.stepSimulation(dt,1,dt);
    Check(std::abs(scene.body.getWorldTransform().getOrigin().y()-.5f)<.03f,"Bullet3 ground contact");
    // Fall onto the moved plane from a clear, stationary pose.
    scene.body.setCenterOfMassTransform(btTransform(btQuaternion::getIdentity(),btVector3(0,6,0)));
    scene.body.setLinearVelocity(btVector3(0,0,0));
    ground.setWorldTransform(btTransform(btQuaternion::getIdentity(),btVector3(0,2,0)));
    for (int i=0;i<240;++i) scene.world.stepSimulation(dt,1,dt);
    Check(std::abs(scene.body.getWorldTransform().getOrigin().y()-2.5f)<.03f,"Bullet3 static transform update");
    scene.world.removeRigidBody(&ground);
    std::puts("PASS Bullet3 moved ground collision");
}
void CheckCompatibilityFallback() {
    pb::Select(pb::Engine::Bullet3);
    Fixture scene;
    scene.body.setCollisionFlags(scene.body.getCollisionFlags()|btCollisionObject::CF_NO_CONTACT_RESPONSE);
    Check(!pb::Step(scene.world,1.f/120.f),"native contact-response flags use the compatibility path");
    Check(scene.world.stepSimulation(1.f/120.f,1,1.f/120.f)==1,"compatibility fallback advances normally");
    std::puts("PASS native collision compatibility fallback");
}
int main() {
    Check(pb::Selected()==pb::Engine::Bullet3,"Bullet3 is the default engine");
    RunGravity(pb::Engine::Bullet3);
    RunGravity(pb::Engine::Bullet275);
    RunGravity(pb::Engine::Bullet3);
    CheckMovedGround();
    CheckCompatibilityFallback();
    std::puts("PASS native CPU physics backend selection");
}
