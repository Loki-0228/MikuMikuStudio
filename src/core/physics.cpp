#include "evaluate.hpp"
#include "rigid_step.hpp"
#include "soft.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/physics_bake_settings.hpp"
#include <btBulletDynamicsCommon.h>
#include <BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h>
#include <BulletSoftBody/btSoftRigidDynamicsWorld.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::core {
namespace {

btVector3 Vector(const Vec3& v) { return {v[0], v[1], v[2]}; }

btTransform Bind(const Vec3& position, const Vec3& rotation) {
    btQuaternion q;
    q.setEuler(rotation[1], rotation[0], rotation[2]); // PMX applies Z, X, Y.
    return btTransform(q, Vector(position));
}

// A row-vector MMD matrix has the same memory order as Bullet's column-major
// representation. Multiplication order reverses when crossing this boundary.
btTransform Transform(const Matrix& m) {
    btScalar values[16];
    std::copy(m.begin(), m.end(), values);
    btTransform result;
    result.setFromOpenGLMatrix(values);
    return result;
}

Matrix SkinMatrix(const btTransform& t) {
    btScalar values[16];
    t.getOpenGLMatrix(values);
    Matrix result;
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<float>(values[i]);
    return result;
}

template<class V>
bool Finite(const V& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

void Validate(const Model& model) {
    for (const auto& morph : model.morphs) {
        if (morph.type != 10) continue;
        for (const auto& entry : morph.impulses)
            if (entry.rigid >= model.bodies.size() || !Finite(entry.velocity) || !Finite(entry.torque))
                throw std::runtime_error("invalid PMX impulse");
    }
    for (const auto& p : model.bodies) {
        if (p.bone < -1 || (p.bone >= 0 && std::size_t(p.bone) >= model.bones.size()) ||
            p.mode > 2 || p.group > 15 || p.shape > 2 ||
            !Finite(p.position) || !Finite(p.rotation) || !Finite(p.size) || p.size[0] <= 0 ||
            (p.shape == 1 && (p.size[1] <= 0 || p.size[2] <= 0)) || (p.shape == 2 && p.size[1] < 0))
            throw std::runtime_error("invalid PMX rigid body binding or shape");
        for (float value : {p.mass, p.linearDamping, p.angularDamping, p.restitution, p.friction})
            if (!std::isfinite(value) || value < 0)
                throw std::runtime_error("invalid PMX rigid body parameters");
    }
    for (const auto& j : model.joints) {
        if (j.type > 5) throw std::runtime_error("unsupported PMX joint type");
        if (j.a < 0 || j.b < 0 || j.a == j.b || std::size_t(j.a) >= model.bodies.size() ||
            std::size_t(j.b) >= model.bodies.size() || !Finite(j.position) || !Finite(j.rotation) ||
            !Finite(j.linearMin) || !Finite(j.linearMax) || !Finite(j.angularMin) ||
            !Finite(j.angularMax) || !Finite(j.linearSpring) || !Finite(j.angularSpring))
            throw std::runtime_error("invalid PMX joint");
    }
}

struct Body {
    btTransform bind, inverseBind;
    btDefaultMotionState motion;
    btVector3 inertia{0, 0, 0};
    std::unique_ptr<btCollisionShape> shape;
    std::unique_ptr<btRigidBody> rigid;

    void Create(const RigidBody& p) {
        bind = Bind(p.position, p.rotation);
        inverseBind = bind.inverse();
        motion.setWorldTransform(bind);
        switch (p.shape) {
        case 0: shape = std::make_unique<btSphereShape>(p.size[0]); break;
        case 1: shape = std::make_unique<btBoxShape>(Vector(p.size)); break;
        case 2: shape = std::make_unique<btCapsuleShape>(p.size[0], p.size[1]); break;
        }
        if (p.mode && p.mass) shape->calculateLocalInertia(p.mass, inertia);
        if (!Finite(inertia)) throw std::runtime_error("invalid rigid body inertia");
        rigid = std::make_unique<btRigidBody>(p.mode ? p.mass : 0.f, &motion, shape.get(), inertia);
        rigid->setDamping(p.linearDamping, p.angularDamping);
        rigid->setFriction(p.friction);
        rigid->setRestitution(p.restitution);
    }

    void Sync(btDiscreteDynamicsWorld& world, const RigidBody& p, const std::vector<Matrix>& skin,
              const std::vector<std::uint8_t>& enabled, bool initial) {
        const bool follow = !p.mode || (p.bone >= 0 && !enabled[p.bone]);
        if (initial || follow != rigid->isKinematicObject()) {
            // Re-register on VMD mode switches to refresh Bullet's dynamic
            // body list, gravity and cached contact pairs.
            if (!initial) world.removeRigidBody(rigid.get());
            const btVector3 zero(0, 0, 0);
            rigid->setMassProps(follow ? 0.f : p.mass, follow ? zero : inertia);
            int flags = rigid->getCollisionFlags() & ~btCollisionObject::CF_KINEMATIC_OBJECT;
            if (follow) flags = (flags & ~btCollisionObject::CF_STATIC_OBJECT) | btCollisionObject::CF_KINEMATIC_OBJECT;
            rigid->setCollisionFlags(flags);
            rigid->clearForces();
            rigid->setLinearVelocity(zero);
            rigid->setAngularVelocity(zero);
            const auto pose = p.bone < 0 ? bind : Transform(skin[p.bone]) * bind;
            rigid->setCenterOfMassTransform(pose);
            rigid->setInterpolationWorldTransform(pose);
            motion.setWorldTransform(pose);
            // As in MMD, pass the file's collision word directly to Bullet.
            world.addRigidBody(rigid.get(), 1 << p.group, p.mask);
            rigid->forceActivationState(DISABLE_DEACTIVATION);
        } else if (follow && p.bone >= 0) {
            // Bullet derives the kinematic velocity from the previous endpoint.
            motion.setWorldTransform(Transform(skin[p.bone]) * bind);
        }
    }

    void ApplyImpulse(const Morph::Impulse& entry, float weight) {
        if (rigid->isStaticOrKinematicObject() || rigid->getActivationState() == DISABLE_SIMULATION) return;
        auto linear = Vector(entry.velocity);
        auto angular = Vector(entry.torque);
        // Match pmx21::Impulse::ResetsMotion before applying the morph weight.
        if (linear.length2() == 0 && angular.length2() == 0) {
            rigid->clearForces();
            rigid->setLinearVelocity(btVector3(0, 0, 0));
            rigid->setAngularVelocity(btVector3(0, 0, 0));
        } else {
            linear *= weight;
            angular *= weight;
            if (entry.local) {
                const auto& basis = rigid->getWorldTransform().getBasis();
                linear = basis * linear;
                angular = basis * angular;
            }
            if (!Finite(linear) || !Finite(angular)) throw std::runtime_error("non-finite PMX impulse");
            rigid->applyCentralImpulse(linear);
            rigid->applyTorqueImpulse(angular);
            if (!Finite(rigid->getLinearVelocity()) || !Finite(rigid->getAngularVelocity()))
                throw std::runtime_error("non-finite PMX impulse velocity");
        }
        rigid->activate(true);
    }
};

std::unique_ptr<btTypedConstraint> MakeJoint(const Joint& j, btRigidBody& a, btRigidBody& b,
                                             const btTransform& fa, const btTransform& fb, float erp) {
    const auto lo = Vector(j.linearMin), hi = Vector(j.linearMax);
    const auto alo = Vector(j.angularMin), ahi = Vector(j.angularMax);
    const auto sp = Vector(j.linearSpring), sa = Vector(j.angularSpring);
    switch (j.type) {
    case 0:
    case 1: {
        std::unique_ptr<btGeneric6DofConstraint> constraint;
        if (j.type == 0) {
            auto spring = std::make_unique<btGeneric6DofSpringConstraint>(a, b, fa, fb, true);
            for (int axis = 0; axis < 6; ++axis) {
                const auto stiffness = axis < 3 ? sp[axis] : sa[axis - 3];
                if (stiffness <= 0) continue;
                spring->enableSpring(axis, true);
                spring->setStiffness(axis, stiffness);
            }
            // Both frames share the PMX joint origin and orientation at bind.
            spring->setEquilibriumPoint();
            constraint = std::move(spring);
        } else {
            constraint = std::make_unique<btGeneric6DofConstraint>(a, b, fa, fb, true);
        }
        constraint->setLinearLowerLimit(lo);
        constraint->setLinearUpperLimit(hi);
        constraint->setAngularLowerLimit(alo);
        constraint->setAngularUpperLimit(ahi);
        for (int axis = 0; axis < 6; ++axis) constraint->setParam(BT_CONSTRAINT_STOP_ERP, erp, axis);
        return constraint;
    }
    // PMX 2.1 reuses the limit and spring fields for motor settings.
    case 2: return std::make_unique<btPoint2PointConstraint>(a, b, fa.getOrigin(), fb.getOrigin());
    case 3: {
        auto cone = std::make_unique<btConeTwistConstraint>(a, b, fa, fb);
        cone->setLimit(alo.z(), alo.y(), alo.x(), sp.x(), sp.y(), sp.z());
        cone->setDamping(lo.x());
        cone->setFixThresh(hi.x());
        cone->enableMotor(lo.z() >= 1);
        if (lo.z() >= 1) {
            btQuaternion target;
            target.setEuler(sa.y(), sa.x(), sa.z());
            cone->setMaxMotorImpulse(hi.z());
            cone->setMotorTarget(target);
        }
        return cone;
    }
    case 4: {
        auto slider = std::make_unique<btSliderConstraint>(a, b, fa, fb, true);
        slider->setLowerLinLimit(lo.x());
        slider->setUpperLinLimit(hi.x());
        slider->setLowerAngLimit(alo.x());
        slider->setUpperAngLimit(ahi.x());
        slider->setPoweredLinMotor(sp.x() >= 1);
        slider->setTargetLinMotorVelocity(sp.y());
        slider->setMaxLinMotorForce(sp.z());
        slider->setPoweredAngMotor(sa.x() >= 1);
        slider->setTargetAngMotorVelocity(sa.y());
        slider->setMaxAngMotorForce(sa.z());
        return slider;
    }
    case 5: {
        auto hinge = std::make_unique<btHingeConstraint>(a, b, fa, fb, true);
        hinge->setLimit(alo.x(), ahi.x(), sp.x(), sp.y(), sp.z());
        hinge->enableAngularMotor(sa.x() >= 1, sa.y(), sa.z());
        return hinge;
    }
    default: throw std::runtime_error("unsupported PMX joint type");
    }
}

// As in the host readback, only the legacy spring joint has a stretch
// recovery bound. Corrections are applied in file order to shared endpoints.
struct StretchLimit {
    btRigidBody& a;
    btRigidBody& b;
    btScalar radius;

    void Apply() const {
        const auto delta = b.getCenterOfMassPosition() - a.getCenterOfMassPosition();
        const auto distance = delta.length();
        const auto total = a.getInvMass() + b.getInvMass();
        if (distance < radius + 2 || total <= 0) return;
        const auto axis = delta / distance;
        const auto speed = axis.dot(b.getLinearVelocity() - a.getLinearVelocity());
        const auto correct = [&](btRigidBody& body, btScalar share) {
            if (!share) return;
            auto t = body.getWorldTransform();
            t.setOrigin(t.getOrigin() + axis * ((distance - radius) * share));
            body.setCenterOfMassTransform(t);
            if (speed > 0) body.setLinearVelocity(body.getLinearVelocity() + axis * (speed * share));
        };
        correct(a, a.getInvMass() / total);
        correct(b, -b.getInvMass() / total);
    }
};

struct World {
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    btSoftRigidDynamicsWorld world{&dispatcher, &broadphase, &solver, &config};
    btStaticPlaneShape plane{btVector3(0, 1, 0), 0};
    btRigidBody ground{0, nullptr, &plane};
    std::vector<Body> bodies;
    std::vector<std::unique_ptr<btTypedConstraint>> joints;
    std::vector<StretchLimit> limits;
    SoftWorld soft;
    RigidStep* external = nullptr;
    std::vector<btRigidBody*> slots;
    std::vector<WeightedImpulseMorph> impulses;

    void ApplyImpulses() {
        for (const auto& command : impulses)
            for (const auto& entry : command.morph->impulses)
                bodies[entry.rigid].ApplyImpulse(entry, command.weight);
    }

    ~World() {
        soft.Clear();
        while (world.getNumConstraints()) world.removeConstraint(world.getConstraint(world.getNumConstraints() - 1));
        while (world.getNumCollisionObjects())
            world.removeRigidBody(btRigidBody::upcast(world.getCollisionObjectArray()[world.getNumCollisionObjects() - 1]));
    }

    void Create(const Model& model, unsigned rate, RigidStep* step) {
        const auto tuning = bake::SolverSettings({}, rate);
        world.getSolverInfo().m_erp = tuning.erp;
        world.getSolverInfo().m_globalCfm = tuning.cfm;
        world.getSolverInfo().m_numIterations = tuning.solverIterations;
        world.setGravity(btVector3(0, -97.99999237060546875f, 0));
        world.getWorldInfo().m_gravity = world.getGravity();
        ground.setRestitution(.88f);
        world.addRigidBody(&ground, 0x8000, -1);

        // Motion states are referenced by the bodies for the whole run.
        bodies.resize(model.bodies.size());
        for (std::size_t i = 0; i < bodies.size(); ++i) bodies[i].Create(model.bodies[i]);
        external = step;
        if (external) {
            // Re-registering on a VMD mode change can reorder Bullet's own array.
            slots.reserve(bodies.size() + 1);
            slots.push_back(&ground);
            for (auto& body : bodies) slots.push_back(body.rigid.get());
        } else {
            // Bullet has accumulated gravity at pre-tick. PMX reset commands
            // must clear that force as well as velocities and prior impulses.
            world.setInternalTickCallback([](btDynamicsWorld* current, btScalar) {
                static_cast<World*>(current->getWorldUserInfo())->ApplyImpulses();
            }, this, true);
        }
        for (const auto& j : model.joints) {
            auto& a = bodies[j.a];
            auto& b = bodies[j.b];
            const auto bind = Bind(j.position, j.rotation);
            const auto fa = a.inverseBind * bind, fb = b.inverseBind * bind;
            joints.push_back(MakeJoint(j, *a.rigid, *b.rigid, fa, fb, tuning.jointErp));
            if (!j.type) {
                auto extent = Vector(j.linearMin).absolute();
                extent.setMax(Vector(j.linearMax).absolute());
                limits.push_back({*a.rigid, *b.rigid, fa.getOrigin().length() + fb.getOrigin().length() + extent.length()});
            }
        }
    }

    void Step(const Model& model, const std::vector<Matrix>& skin, const std::vector<std::uint8_t>& enabled,
              btScalar dt, bool initial, const Pose* animated) {
        for (std::size_t i = 0; i < bodies.size(); ++i)
            bodies[i].Sync(world, model.bodies[i], skin, enabled, initial);
        if (animated) {
            if (initial) {
                std::vector<btRigidBody*> rigid;
                for (auto& body : bodies) rigid.push_back(body.rigid.get());
                soft.Create(world, model, rigid, *animated);
            } else soft.Sync(*animated);
        }
        if (initial) {
            for (auto& j : joints) world.addConstraint(j.get(), false);
        } else {
            for (auto& j : joints)
                j->setEnabled(j->getRigidBodyA().getInvMass() > 0 || j->getRigidBodyB().getInvMass() > 0);
            if (external) {
                world.applyGravity();
                ApplyImpulses();
            } else if (world.stepSimulation(dt, 1, dt) != 1)
                throw std::runtime_error("Bullet fixed step failed");
        }
        if (external) external->Advance(model, slots, joints, initial);
        for (const auto& limit : limits) limit.Apply();
        if (animated) soft.Capture();
    }
};

Matrix Interpolate(const Matrix& lower, const Matrix& upper, const Vec3& pivot, btScalar fraction) {
    const auto a = Transform(lower), b = Transform(upper);
    const auto p = Vector(pivot);
    const auto position = (a * p).lerp(b * p, fraction);
    btTransform result(a.getRotation().slerp(b.getRotation(), fraction));
    result.setOrigin(position - result.getBasis() * p);
    return SkinMatrix(result);
}

struct Samples {
    World simulation;
    std::uint64_t next = 0;
    Pose animated;
    std::vector<Matrix> lower, upper, interpolated;
    std::vector<std::uint8_t> enabled, mask, active;

    Samples(const Model& model, unsigned rate, RigidStep* step)
        : lower(model.bones.size()), upper(model.bones.size()), mask(model.bones.size()), active(model.bones.size()) {
        simulation.Create(model, rate, step);
    }

    bool Sample(const Model& model, const Motion& motion, double frame, unsigned rate, Pose& result,
                std::string& error, VertexSkinner* skinner) {
        // Whole authored frames use the same integer quotient and remainder
        // as baking. Only the fractional part needs floating point.
        const auto whole = static_cast<std::uint64_t>(frame);
        const auto ticks = whole * rate;
        const double remainder = (double(ticks % 30) + (frame - double(whole)) * rate) / 30.0;
        auto last = ticks / 30 + static_cast<std::uint64_t>(std::ceil(remainder));
        const auto endpoint = [rate](std::uint64_t tick) { return double(tick) * 30.0 / rate; };
        // Compare in the same author-frame representation used by the
        // evaluator. 8.8 at 150 Hz is exactly tick 44, not an early tick 45.
        while (last && endpoint(last - 1) >= frame) --last;
        while (endpoint(last) < frame) ++last;
        const double fraction = !last || endpoint(last) == frame ? 0.0 :
            (frame - endpoint(last - 1)) / (endpoint(last) - endpoint(last - 1));
        const auto dt = btScalar(1) / btScalar(rate);
        for (; next <= last; ++next) {
            const double time = endpoint(next);
            // A newly enabled body must start at this key's animated pose,
            // independent of the last endpoint or any display sample.
            auto& skin = animated.skin;
            if (!EvaluateBones(model, motion, time, upper, active, skin, enabled, error,
                               next ? &simulation.impulses : nullptr)) return false;
            const bool deform = !model.softBodies.empty();
            if (deform && !Skin(model, motion, time, animated, error)) return false;
            simulation.Step(model, skin, enabled, dt, !next, deform ? &animated : nullptr);
            lower.swap(upper);
            // Shared bone writers retain PMX order. Disabled endpoints carry
            // the animated pose for interpolation across a physics switch.
            for (std::size_t i = 0; i < model.bodies.size(); ++i) {
                const auto& p = model.bodies[i];
                const auto& body = simulation.bodies[i];
                const auto& pose = body.rigid->getWorldTransform();
                if (!Finite(pose.getOrigin()) || !Finite(pose.getBasis()[0]) || !Finite(pose.getBasis()[1]) ||
                    !Finite(pose.getBasis()[2]) || !Finite(body.rigid->getLinearVelocity()) ||
                    !Finite(body.rigid->getAngularVelocity()))
                    throw std::runtime_error("non-finite Bullet body state");
                if (!p.mode || p.bone < 0) continue;
                mask[p.bone] = p.mode;
                active[p.bone] = enabled[p.bone] ? p.mode : 0;
                upper[p.bone] = enabled[p.bone] ? SkinMatrix(pose * body.inverseBind) : skin[p.bone];
            }
        }
        // A display sample never becomes an input to a subsequent step.
        if (fraction) {
            interpolated.resize(mask.size());
            for (std::size_t i = 0; i < mask.size(); ++i)
                if (mask[i]) interpolated[i] = Interpolate(lower[i], upper[i], model.bones[i].position, btScalar(fraction));
        }
        if (!EvaluateBones(model, motion, frame, fraction ? interpolated : upper, mask, result.skin, enabled, error) ||
            !Skin(model, motion, frame, result, error, skinner)) return false;
        if (!model.softBodies.empty()) simulation.soft.Apply(result, fraction);
        return true;
    }
};

template<class Consumer>
bool Run(const Model& model, const Motion& motion, const double* frames, std::size_t count, unsigned rate,
         Consumer&& consume, std::string& error, RigidStep* step = nullptr, VertexSkinner* skinner = nullptr) {
    try {
        if (!rate || rate > unsigned((std::numeric_limits<int>::max)()))
            throw std::runtime_error("invalid physics rate");
        for (std::size_t i = 0; i < count; ++i)
            if (!std::isfinite(frames[i]) || frames[i] < 0 || frames[i] > frame_limits::maximum)
                throw std::runtime_error("invalid physics frame");
        Validate(model);
        std::unique_ptr<Samples> samples;
        for (std::size_t i = 0; i < count; ++i) {
            Pose result;
            if (model.bodies.empty() && model.softBodies.empty()) {
                if (!Evaluate(model, motion, frames[i], result, error, skinner)) return false;
            } else {
                if (i && frames[i] < frames[i - 1]) samples.reset();
                if (!samples) samples = std::make_unique<Samples>(model, rate, step);
                if (!samples->Sample(model, motion, frames[i], rate, result, error, skinner)) return false;
            }
            error.clear();
            if (!consume(frames[i], std::move(result))) {
                if (error.empty()) error = "physics sequence cancelled";
                return false;
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace

bool SimulateWithRigidStep(RigidStep& step, const Model& model, const Motion& motion,
                           const std::vector<double>& frames, unsigned rate,
                           const std::function<bool(double, const Pose&)>& consume, std::string& error,
                           VertexSkinner* skinner) {
    return Run(model, motion, frames.data(), frames.size(), rate, consume, error, &step, skinner);
}

bool Simulate(const Model& model, const Motion& motion, double frame, unsigned rate, Pose& output, std::string& error) {
    return Run(model, motion, &frame, 1, rate, [&](double, Pose&& result) {
        output = std::move(result);
        return true;
    }, error);
}

bool SimulateSequence(const Model& model, const Motion& motion, const std::vector<double>& frames, unsigned rate,
                      const std::function<bool(double, const Pose&)>& consume, std::string& error,
                      VertexSkinner* skinner) {
    if (!consume) {
        error = "missing physics sequence consumer";
        return false;
    }
    return Run(model, motion, frames.data(), frames.size(), rate, consume, error, nullptr, skinner);
}

} // namespace mikumikustudio::core
