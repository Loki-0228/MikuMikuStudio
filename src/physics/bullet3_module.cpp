#include "bullet3_api.hpp"
#include "btBulletDynamicsCommon.h"
#include <cmath>
#include <exception>
#include <memory>
#include <vector>

namespace {
thread_local const char* lastError = "";
struct Body {
    std::unique_ptr<btCollisionShape> shape;
    std::unique_ptr<btDefaultMotionState> motion;
    std::unique_ptr<btRigidBody> rigid;
    unsigned type = Bullet3Static;
};
class Dynamics : public btDiscreteDynamicsWorld {
public:
    using btDiscreteDynamicsWorld::btDiscreteDynamicsWorld;
    bool hostKinematicVelocities = false;
protected:
    void saveKinematicState(btScalar dt) override {
        // Live MMS has already differentiated the animation target before its
        // substep loop. Standalone simulation domains supply only a target pose.
        if (!hostKinematicVelocities) btDiscreteDynamicsWorld::saveKinematicState(dt);
    }
};
class SpringConstraint : public btGeneric6DofSpringConstraint {
public:
    using btGeneric6DofSpringConstraint::btGeneric6DofSpringConstraint;
    Bullet3JointErp limitErp{};
    void getInfo2(btConstraintInfo2* info) override {
        // 2.75 uses motor ERP for an active stop and world ERP for a free
        // spring approaching a limit. 3.26 shares one parameter for both.
        for (int axis = 0; axis < 3; ++axis) {
            setParam(BT_CONSTRAINT_STOP_ERP,
                getTranslationalLimitMotor()->m_currentLimit[axis] ? limitErp.linear : info->erp, axis);
            setParam(BT_CONSTRAINT_STOP_ERP,
                getRotationalLimitMotor(axis)->m_currentLimit ? limitErp.angular[axis] : info->erp, axis + 3);
        }
        btGeneric6DofSpringConstraint::getInfo2(info);
    }
};
struct World {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    Dynamics dynamics{&dispatcher, &broadphase, &solver, &config};
    std::vector<Body> bodies;
    std::vector<std::unique_ptr<SpringConstraint>> constraints;

    ~World() {
        for (const auto& joint : constraints) dynamics.removeConstraint(joint.get());
        for (const auto& body : bodies) dynamics.removeRigidBody(body.rigid.get());
    }
};

btVector3 Read(const float* v) { return {v[0], v[1], v[2]}; }
void Write(float* out, const btVector3& v) {
    for (int i = 0; i < 3; ++i) out[i] = v[i];
}
btTransform Transform(const float* matrix) {
    btTransform transform;
    transform.setFromOpenGLMatrix(matrix);
    transform.setRotation(transform.getRotation().normalized());
    return transform;
}
int Failure(const char* error) {
    lastError = error;
    return 1;
}
int Create(const Bullet3Scene* scene, void** out) {
    try {
        if (!out) return Failure("missing world output");
        *out = nullptr;
        if (!scene || (scene->bodyCount && (!scene->bodies || !scene->states)) ||
            (scene->jointCount && !scene->joints)) return Failure("invalid scene input");
        auto world = std::make_unique<World>();
        auto& info = world->dynamics.getSolverInfo();
        info.m_splitImpulse = false;
        info.m_splitImpulsePenetrationThreshold = -.02f;
        info.m_solverMode = SOLVER_USE_WARMSTARTING | SOLVER_SIMD;
        world->bodies.reserve(scene->bodyCount);
        world->constraints.reserve(scene->jointCount);
        for (unsigned i = 0; i < scene->bodyCount; ++i) {
            const auto& src = scene->bodies[i];
            const auto& state = scene->states[i];
            Body body;
            body.type = src.motion;
            switch (src.shape) {
            case Bullet3Sphere: body.shape = std::make_unique<btSphereShape>(src.size[0]); break;
            case Bullet3Box:
                body.shape = std::make_unique<btBoxShape>(Read(src.size));
                body.shape->setMargin(src.margin);
                break;
            case Bullet3Capsule: body.shape = std::make_unique<btCapsuleShape>(src.size[0], src.size[1]); break;
            case Bullet3Plane: body.shape = std::make_unique<btStaticPlaneShape>(Read(src.plane), src.plane[3]); break;
            default: return Failure("unknown shape");
            }
            body.motion = std::make_unique<btDefaultMotionState>(Transform(state.world));
            btRigidBody::btRigidBodyConstructionInfo init(src.mass, body.motion.get(), body.shape.get(), Read(src.inertia));
            body.rigid = std::make_unique<btRigidBody>(init);
            auto& rigid = *body.rigid;
            rigid.setFlags(0);
            rigid.setDamping(btClamped(src.linearDamping, 0.f, 1.f), btClamped(src.angularDamping, 0.f, 1.f));
            rigid.setFriction(src.friction);
            rigid.setRestitution(src.restitution);
            rigid.setActivationState(DISABLE_DEACTIVATION);
            if (src.motion == Bullet3Kinematic)
                rigid.setCollisionFlags((rigid.getCollisionFlags() & ~btCollisionObject::CF_STATIC_OBJECT) |
                                        btCollisionObject::CF_KINEMATIC_OBJECT);
            if (src.motion == Bullet3Dynamic) {
                rigid.setLinearVelocity(Read(state.linearVelocity));
                rigid.setAngularVelocity(Read(state.angularVelocity));
            }
            world->dynamics.addRigidBody(&rigid, src.collisionGroup, src.collisionMask);
            world->bodies.push_back(std::move(body));
        }
        for (unsigned i = 0; i < scene->jointCount; ++i) {
            const auto& src = scene->joints[i];
            if (src.bodyA>=world->bodies.size()||src.bodyB>=world->bodies.size())
                return Failure("invalid joint body");
            auto joint = std::make_unique<SpringConstraint>(
                *world->bodies[src.bodyA].rigid, *world->bodies[src.bodyB].rigid,
                Transform(src.frameA), Transform(src.frameB), src.useLinearReferenceFrameA != 0);
            joint->setUseFrameOffset(false);
            joint->setLinearLowerLimit(Read(src.linearLower));
            joint->setLinearUpperLimit(Read(src.linearUpper));
            joint->setAngularLowerLimit(Read(src.angularLower));
            joint->setAngularUpperLimit(Read(src.angularUpper));
            for (int axis = 0; axis < 6; ++axis) {
                if (!src.springEnabled[axis]) continue;
                joint->enableSpring(axis, true);
                joint->setStiffness(axis, src.stiffness[axis]);
                joint->setDamping(axis, src.damping[axis]);
            }
            for (int axis=0;axis<6;++axis) joint->setEquilibriumPoint(axis,src.equilibrium[axis]);
            world->dynamics.addConstraint(joint.get(), src.disableLinkedCollision != 0);
            world->constraints.push_back(std::move(joint));
        }
        *out = world.release();
        return 0;
    } catch (...) { return Failure("world creation failed"); }
}
void Destroy(void* world) { delete static_cast<World*>(world); }

int Step(void* handle, const Bullet3Step* step, const Bullet3State* input, Bullet3State* output) {
    try {
        if (!handle || !step || !input || !output || !std::isfinite(step->seconds) ||
            step->seconds<=0 || step->solverIterations==0) return Failure("invalid simulation step");
        auto& world = *static_cast<World*>(handle);
        if (step->stateCount!=world.bodies.size()) return Failure("body count changed");
        world.dynamics.setGravity(btVector3(0,0,0));
        auto& info = world.dynamics.getSolverInfo();
        info.m_numIterations = step->solverIterations;
        info.m_erp = step->erp;
        // 2.75 uses world ERP for contacts when split impulse is disabled.
        info.m_erp2 = step->erp;
        info.m_globalCfm = step->cfm;
        for (std::size_t i = 0; i < world.constraints.size(); ++i) {
            world.constraints[i]->limitErp = step->jointLimits ? step->jointLimits[i]
                : Bullet3JointErp{step->erp, {step->erp, step->erp, step->erp}};
        }
        world.dynamics.hostKinematicVelocities = step->hostKinematicVelocities;
        for (unsigned i = 0; i < step->stateCount; ++i) {
            const auto& state = input[i];
            auto& body = world.bodies[i];
            const auto pose = Transform(state.world);
            if (body.type == Bullet3Kinematic) {
                body.motion->setWorldTransform(pose);
                if (step->hostKinematicVelocities) {
                    body.rigid->setCenterOfMassTransform(pose);
                    body.rigid->setInterpolationWorldTransform(pose);
                    body.rigid->setLinearVelocity(Read(state.linearVelocity));
                    body.rigid->setAngularVelocity(Read(state.angularVelocity));
                }
                continue;
            }
            if (body.type==Bullet3Static) {
                body.rigid->setWorldTransform(pose);
                world.dynamics.updateSingleAabb(body.rigid.get());
                continue;
            }
            auto& rigid = *body.rigid;
            const auto& before = rigid.getCenterOfMassTransform();
            if ((pose.getOrigin() - before.getOrigin()).length2() > 1e-12f ||
                btFabs(pose.getRotation().dot(before.getRotation())) < 1.f - 1e-6f) {
                rigid.setCenterOfMassTransform(pose);
                body.motion->setWorldTransform(pose);
            }
            rigid.setLinearVelocity(Read(state.linearVelocity));
            rigid.setAngularVelocity(Read(state.angularVelocity));
            rigid.applyCentralForce(Read(state.force));
            rigid.applyTorque(Read(state.torque));
            // MMD integrates gravity and torque before damping. Consume the
            // forces here so Bullet 3's solver does not add them after damping.
            rigid.integrateVelocities(step->seconds);
            rigid.clearForces();
        }
        if (world.dynamics.stepSimulation(step->seconds, 1, step->seconds) != 1)
            return Failure("unexpected number of steps");
        for (unsigned i = 0; i < step->stateCount; ++i) {
            auto& state = output[i];
            auto& rigid = *world.bodies[i].rigid;
            rigid.getWorldTransform().getOpenGLMatrix(state.world);
            Write(state.linearVelocity, rigid.getLinearVelocity());
            Write(state.angularVelocity, rigid.getAngularVelocity());
            for (float v : state.world)
                if (!std::isfinite(v)) return Failure("non-finite transform");
        }
        return 0;
    } catch (...) { return Failure("solver failed"); }
}
}
extern "C" void MmsBullet3GetApi(Bullet3Api* output) {
    if (!output) return;
    *output = {1,BT_BULLET_VERSION, &Create, &Destroy, &Step, []() -> const char* { return lastError; }};
}
