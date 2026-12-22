#include "module_step.hpp"
#include "rigid_step.hpp"
#include "solver_module.hpp"
#include "mikumikustudio/physics_bake_settings.hpp"

#include <btBulletDynamicsCommon.h>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mikumikustudio::core {
namespace {
static_assert(sizeof(btScalar) == sizeof(float));
static_assert(MMS_PHYSICS_SHAPE_SPHERE == 0 && MMS_PHYSICS_SHAPE_BOX == 1 && MMS_PHYSICS_SHAPE_CAPSULE_Y == 2);

void Require(MmsResult result, const char* operation) {
    if (result == MMS_OK) return;
    const char* reason = result == MMS_E_UNSUPPORTED ? "unsupported scene or solver capability" :
                         result == MMS_E_CANCELLED ? "cancelled" : "failed";
    throw std::runtime_error(std::string("native solver ") + operation + " " + reason +
                             " (" + std::to_string(result) + ")");
}

void Copy(float (&dst)[3], const btVector3& value) {
    for (int i = 0; i < 3; ++i) dst[i] = value[i];
}

std::uint32_t MotionType(const btRigidBody& body) {
    if (body.isKinematicObject()) return MMS_PHYSICS_MOTION_KINEMATIC;
    return body.getInvMass() > 0 ? MMS_PHYSICS_MOTION_DYNAMIC : MMS_PHYSICS_MOTION_STATIC;
}

MmsPhysicsBodyV1 Describe(const btRigidBody& rigid, const Model& model, std::size_t slot) {
    MmsPhysicsBodyV1 body{};
    body.id = slot + 1;
    body.motion = MotionType(rigid);
    if (slot) {
        const auto& pmx = model.bodies[slot - 1];
        body.shape = pmx.shape;
        std::copy(pmx.size.begin(), pmx.size.end(), body.size);
    } else {
        body.shape = MMS_PHYSICS_SHAPE_PLANE;
        body.plane[1] = 1.f;
    }
    body.margin = rigid.getCollisionShape()->getMargin();
    if (body.motion == MMS_PHYSICS_MOTION_DYNAMIC) {
        body.mass = 1.f / rigid.getInvMass();
        for (int axis = 0; axis < 3; ++axis) {
            const auto inv = rigid.getInvInertiaDiagLocal()[axis];
            body.inertia[axis] = inv > 0.f ? 1.f / inv : 0.f;
        }
    }
    body.linearDamping = rigid.getLinearDamping();
    body.angularDamping = rigid.getAngularDamping();
    body.friction = rigid.getFriction();
    body.restitution = rigid.getRestitution();
    const auto* filter = rigid.getBroadphaseHandle();
    body.collisionGroup = static_cast<std::uint16_t>(filter->m_collisionFilterGroup);
    body.collisionMask = static_cast<std::uint16_t>(filter->m_collisionFilterMask);
    return body;
}

MmsPhysicsJointV1 Describe(const Joint& joint, const btTypedConstraint& native) {
    MmsPhysicsJointV1 out{};
    // Slot zero is the ground. The core adds PMX joints without suppressing
    // collision between their endpoints.
    out.bodyA = static_cast<std::uint32_t>(joint.a) + 1;
    out.bodyB = static_cast<std::uint32_t>(joint.b) + 1;
    const auto& dof = dynamic_cast<const btGeneric6DofConstraint&>(native);
    out.useLinearReferenceFrameA = dof.getUseLinearReferenceFrameA();
    dof.getFrameOffsetA().getOpenGLMatrix(out.frameA);
    dof.getFrameOffsetB().getOpenGLMatrix(out.frameB);
    btVector3 limits;
    dof.getLinearLowerLimit(limits);
    Copy(out.linearLower, limits);
    dof.getLinearUpperLimit(limits);
    Copy(out.linearUpper, limits);
    dof.getAngularLowerLimit(limits);
    Copy(out.angularLower, limits);
    dof.getAngularUpperLimit(limits);
    Copy(out.angularUpper, limits);
    // PMX type 1 shares the same six limit rows with all springs disabled.
    if (!joint.type) {
        const auto& spring = dynamic_cast<const btGeneric6DofSpringConstraint&>(native);
        for (int axis = 0; axis < 6; ++axis) {
            out.springEnabled[axis] = spring.isSpringEnabled(axis);
            out.stiffness[axis] = spring.getStiffness(axis);
            out.damping[axis] = spring.getDamping(axis);
            out.equilibrium[axis] = spring.getEquilibriumPoint(axis);
        }
    }
    return out;
}

class ModuleStep final : public RigidStep {
    SolverModule& module_;
    std::vector<MmsPhysicsBodyV1> bodies_;
    std::vector<MmsPhysicsStateV1> states_;
    MmsPhysicsStepV1 step_{};

public:
    ModuleStep(SolverModule& module, unsigned rate) : module_(module) {
        const bake::Settings settings;
        const auto tuning = bake::SolverSettings(settings, rate);
        step_.h = {sizeof(step_), 1, 0};
        step_.solverIterations = tuning.solverIterations;
        step_.seconds = 1.f / rate;
        step_.erp = tuning.erp;
        step_.cfm = tuning.cfm;
        step_.timelineSpeed = 1.f;
        step_.stepRateHz = rate;
        step_.referenceRateHz = settings.parameterReferenceRateHz;
        step_.frameBudgetSeconds = 0;
        step_.outputMode = (module.Capabilities() & MMS_PHYSICS_CAP_INCREMENTAL_SYNC) ?
            MMS_PHYSICS_OUTPUT_DYNAMIC_INDEXED : MMS_PHYSICS_OUTPUT_FULL;
    }

    void Advance(const Model& model, const std::vector<btRigidBody*>& slots,
                 const std::vector<std::unique_ptr<btTypedConstraint>>& joints, bool initial) override {
        bool rebuild = initial;
        states_.resize(slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i) {
            auto& body = *slots[i];
            if (!initial && body.isKinematicObject()) body.saveKinematicState(step_.seconds);
            if (!rebuild && MotionType(body) != bodies_[i].motion) rebuild = true;
            auto& state = states_[i];
            state.id = i + 1;
            body.getWorldTransform().getOpenGLMatrix(state.world);
            Copy(state.linearVelocity, body.getLinearVelocity());
            Copy(state.angularVelocity, body.getAngularVelocity());
            // Already includes gravity and any ordered PMX force resets.
            Copy(state.force, body.getTotalForce());
            Copy(state.torque, body.getTotalTorque());
        }
        if (rebuild) {
            // A rewind starts from the freshly synchronized frame-zero state.
            // A motion switch instead retains the other bodies' live states.
            Require(module_.Reset(), "reset");
            bodies_.resize(slots.size());
            for (std::size_t i = 0; i < slots.size(); ++i)
                bodies_[i] = Describe(*slots[i], model, i);
            std::vector<MmsPhysicsJointV1> constraints;
            constraints.reserve(joints.size());
            for (std::size_t i = 0; i < joints.size(); ++i)
                constraints.push_back(Describe(model.joints[i], *joints[i]));
            MmsPhysicsSceneV1 scene{};
            scene.h = {sizeof(scene), 1, 0};
            scene.bodyCount = static_cast<std::uint32_t>(slots.size());
            scene.jointCount = static_cast<std::uint32_t>(joints.size());
            scene.bodies = bodies_.data();
            scene.initialStates = states_.data();
            scene.joints = constraints.data();
            Require(module_.CreateWorld(scene), "create");
        }
        if (initial) return;

        // SolverModule stages and validates the full result before publishing,
        // so the input buffer can also receive the accepted dynamic states.
        step_.stateCount = static_cast<std::uint32_t>(slots.size());
        step_.input = step_.output = states_.data();
        Require(module_.Step(step_), "step");
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (bodies_[i].motion != MMS_PHYSICS_MOTION_DYNAMIC) continue;
            auto& body = *slots[i];
            const auto& state = states_[i];
            btTransform pose;
            pose.setFromOpenGLMatrix(state.world);
            body.setCenterOfMassTransform(pose);
            const auto& v = state.linearVelocity;
            const auto& w = state.angularVelocity;
            body.setLinearVelocity(btVector3(v[0], v[1], v[2]));
            body.setAngularVelocity(btVector3(w[0], w[1], w[2]));
            body.clearForces();
        }
    }
};
} // namespace

bool SimulateWithSolver(SolverModule& module, const Model& model, const Motion& motion,
                        const std::vector<double>& frames, unsigned rate,
                        const std::function<bool(double, const Pose&)>& consume, std::string& error,
                        VertexSkinner* skinner) {
    if (!module.IsOpen() || module.HasWorld()) error = "expected an open native solver without an active world";
    else if (!consume) error = "missing physics sequence consumer";
    else if (!rate || rate > 1000) error = "native solver requires 1 to 1000 Hz";
    else if (!model.softBodies.empty()) error = "native rigid solver cannot step PMX soft bodies";
    else if (model.bodies.empty()) error = "native rigid solver requires PMX rigid bodies";
    else if (model.bodies.size() >= std::numeric_limits<int>::max() ||
             model.joints.size() > std::numeric_limits<int>::max()) error = "native solver scene too large";
    else {
        for (const auto& joint : model.joints) {
            if (joint.type <= 1) continue;
            error = "native rigid solver cannot represent PMX joint type " + std::to_string(joint.type);
            return false;
        }
        ModuleStep step(module, rate);
        const bool ok = SimulateWithRigidStep(step, model, motion, frames, rate, consume, error, skinner);
        if (module.HasWorld()) {
            if (const auto status = module.Reset()) {
                if (!error.empty()) error += ", ";
                error += "native solver cleanup failed (" + std::to_string(status) + ")";
                return false;
            }
        }
        return ok;
    }
    return false;
}
} // namespace mikumikustudio::core
