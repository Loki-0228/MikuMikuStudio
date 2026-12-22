#pragma once

#include "BulletDynamics/Dynamics/btDiscreteDynamicsWorld.h"
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "BulletCollision/CollisionDispatch/btCollisionDispatcher.h"
#include "BulletCollision/CollisionShapes/btBoxShape.h"
#include "BulletSoftBody/btSoftRigidDynamicsWorld.h"
#include <map>
#include <vector>
#include "mikumikustudio/physics_bake_settings.hpp"
#include "mikumikustudio/physics_preview.hpp"
#endif
#include <cstdint>
#include "mikumikustudio/physics_backend.hpp"

namespace mikumikustudio {

// The diagnostics use the same accumulator as Bullet's stepSimulation.
// Access the protected member through its owning class, independent of ABI.
#if MMD_ORIGINAL_PROFILE
using DynamicsWorldBase = btDiscreteDynamicsWorld;
#else
using DynamicsWorldBase = btSoftRigidDynamicsWorld;

class SoftGroundDispatcher final : public btCollisionDispatcher {
public:
    explicit SoftGroundDispatcher(btCollisionConfiguration* config);
    void SetGround(const btRigidBody* ground) noexcept { ground_ = ground; }
    const btRigidBody* Ground() const noexcept { return ground_; }

    bool needsCollision(btCollisionObject* first, btCollisionObject* second) override {
        if ((btSoftBody::upcast(first) || btSoftBody::upcast(second)) &&
            (first == ground_ || second == ground_ || !first->hasContactResponse() || !second->hasContactResponse()))
            return false;
        return btCollisionDispatcher::needsCollision(first, second);
    }
private:
    const btRigidBody* ground_ = nullptr;
};
#endif
class DynamicsWorld final : public DynamicsWorldBase {
public:
    using DynamicsWorldBase::DynamicsWorldBase;
    ~DynamicsWorld() override { physics_backend::Release(*this); }

    btScalar LocalTime() const { return m_localTime; }
    void ResetLocalTime() { m_localTime = btScalar(0); }
    // Membership changes include same-count replacements. Scaling a body
    // changes the external solver topology but does not replace any joints.
    bool UpdateSpringTuning(btScalar erp, btScalar cfm) noexcept {
        if (!springTuningDirty_ && springErp_ == erp && springCfm_ == cfm) return false;
        springTuningDirty_ = false;
        springErp_ = erp;
        springCfm_ = cfm;
        return true;
    }
    void addConstraint(btTypedConstraint* constraint, bool disableCollisionsBetweenLinkedBodies = false) override {
#if !MMD_ORIGINAL_PROFILE
        ++topologyGeneration_;
#endif
        springTuningDirty_ = true;
        DynamicsWorldBase::addConstraint(constraint, disableCollisionsBetweenLinkedBodies);
    }
    void removeConstraint(btTypedConstraint* constraint) override {
#if !MMD_ORIGINAL_PROFILE
        ++topologyGeneration_;
#endif
        springTuningDirty_ = true;
        DynamicsWorldBase::removeConstraint(constraint);
    }
#if !MMD_ORIGINAL_PROFILE
    physics_preview::Budget previewBudget;
    using StepHook = void (*)(btDiscreteDynamicsWorld&);
    inline static StepHook beforeStep = nullptr;
    void SetRateCompensation(double rate) noexcept {
        softStepRatio_ = rate > 0 ? 60.0 / rate : 1.0;
    }
    physics_backend::StepTiming StepTiming() const noexcept { return stepTiming_; }
    void SetStepTiming(const physics_backend::StepTiming& timing) noexcept { stepTiming_ = timing; }
    void SetOffline() noexcept { offline_ = true; }
    bool IsOffline() const noexcept { return offline_; }
    void SetEngineOverride(const physics_backend::EngineOverride& engineOverride) noexcept {
        engineOverride_ = engineOverride;
    }
    const physics_backend::EngineOverride& EngineOverride() const noexcept { return engineOverride_; }
    void UseEmbeddedSolver() noexcept { embeddedSolverOnly_ = true; }
    void SetGround(btRigidBody* ground, SoftGroundDispatcher& dispatcher) noexcept {
        softGroundDispatcher_ = &dispatcher;
        dispatcher.SetGround(ground);
    }
    void BumpTopology() noexcept { ++topologyGeneration_; }
    std::uint64_t TopologyGeneration() const noexcept { return topologyGeneration_; }
    void addCollisionObject(btCollisionObject* collisionObject,
                            short int collisionFilterGroup = btBroadphaseProxy::DefaultFilter,
                            short int collisionFilterMask = btBroadphaseProxy::AllFilter) override {
        ++topologyGeneration_;
        DynamicsWorldBase::addCollisionObject(collisionObject, collisionFilterGroup, collisionFilterMask);
    }
    void addRigidBody(btRigidBody* body) override {
        ++topologyGeneration_;
        DynamicsWorldBase::addRigidBody(body);
    }
    void addRigidBody(btRigidBody* body, short group, short mask) override {
        ++topologyGeneration_;
        DynamicsWorldBase::addRigidBody(body, group, mask);
    }
    void removeRigidBody(btRigidBody* body) override {
        ++topologyGeneration_;
        if (softGroundDispatcher_ && softGroundDispatcher_->Ground() == body)
            softGroundDispatcher_->SetGround(nullptr);
        DynamicsWorldBase::removeRigidBody(body);
    }
    void addSoftBody(btSoftBody* body, short int collisionFilterGroup = btBroadphaseProxy::DefaultFilter,
                     short int collisionFilterMask = btBroadphaseProxy::AllFilter) {
        ++topologyGeneration_;
        DynamicsWorldBase::addSoftBody(body, collisionFilterGroup, collisionFilterMask);
    }
    void removeSoftBody(btSoftBody* body) {
        ++topologyGeneration_;
        const auto contact = softGround_.find(body);
        if (contact != softGround_.end()) {
            getWorldInfo().m_sparsesdf.RemoveReferences(&contact->second.shape);
            softGround_.erase(contact);
        }
        DynamicsWorldBase::removeSoftBody(body);
    }
    void removeCollisionObject(btCollisionObject* object) override {
        ++topologyGeneration_;
        if (auto* body = btSoftBody::upcast(object)) removeSoftBody(body);
        else DynamicsWorldBase::removeCollisionObject(object);
    }
    // History reserves the existing arrays during prepare, then replaces
    // pointer entries without destroying/recreating Bullet bodies or proxies.
    btAlignedObjectArray<btRigidBody*>& HistoryBodies() noexcept { ++topologyGeneration_; return m_nonStaticRigidBodies; }
    btAlignedObjectArray<btTypedConstraint*>& HistoryConstraints() noexcept {
        ++topologyGeneration_;
        springTuningDirty_ = true;
        return m_constraints;
    }
    bool HasActions() const noexcept { return m_actions.size() != 0; }
    std::uint64_t StepSerial() const noexcept { return stepSerial_; }
    int stepSimulation(btScalar dt, int steps = 1,
                       btScalar fixed = btScalar(1.) / btScalar(60.)) override {
        ++stepSerial_;
        getWorldInfo().m_gravity = getGravity();
        return DynamicsWorldBase::stepSimulation(dt, steps, fixed);
    }
    void performDiscreteCollisionDetection() override;
private:
    static constexpr btScalar kGroundHalfSpan = 64;
    static constexpr btScalar kGroundHalfDepth = 10;
    struct SoftGroundContact {
        btBoxShape shape{btVector3(kGroundHalfSpan, kGroundHalfDepth, kGroundHalfSpan)};
        btCollisionObject object;

        SoftGroundContact() {
            object.setCollisionShape(&shape);
            object.setCollisionFlags(btCollisionObject::CF_STATIC_OBJECT);
        }
    };
    void AddSoftGroundContacts(btAlignedObjectArray<btSoftBody*>& bodies) {
        const auto* ground = softGroundDispatcher_ ? softGroundDispatcher_->Ground() : nullptr;
        if (!bodies.size() || !ground || !ground->hasContactResponse()) return;
        const auto floor = ground->getWorldTransform();
        const auto inverse = floor.inverse();
        // The floor is a scene setting. The PMX mask still filters every
        // registered model pair, including model rigid bodies in group 16.
        for (int i = 0; i < bodies.size(); ++i) {
            auto* body = bodies[i];
            if (!body->isActive()) continue;
            btVector3 low, high;
            body->getAabb(low, high);
            const auto center = inverse * ((low + high) * btScalar(.5));
            const auto halfSpan = inverse.getBasis().absolute() * ((high - low) * btScalar(.5));
            const auto margin = body->getCollisionShape()->getMargin();
            if (center.y() - halfSpan.y() > margin + btScalar(.1)) continue;

            // Keep the support shape local to the soft body. A world-sized
            // box makes Bullet 2.75's distance calculation lose precision.
            auto& contact = softGround_.try_emplace(body).first->second;
            const auto scale = contact.shape.getLocalScaling();
            const btVector3 required(
                btMax(scale.x(), (halfSpan.x() + margin + 4) / kGroundHalfSpan),
                1,
                btMax(scale.z(), (halfSpan.z() + margin + 4) / kGroundHalfSpan));
            if (required != scale) {
                getWorldInfo().m_sparsesdf.RemoveReferences(&contact.shape);
                contact.shape.setLocalScaling(required);
            }
            auto transform = floor;
            transform.setOrigin(floor * btVector3(center.x(), -kGroundHalfDepth, center.z()));
            contact.object.setWorldTransform(transform);
            contact.object.setInterpolationWorldTransform(transform);
            contact.object.setFriction(ground->getFriction());
            contact.object.setRestitution(ground->getRestitution());
            body->defaultCollisionHandler(&contact.object);
        }
    }
    void calculateSimulationIslands() override;
    void solveConstraints(btContactSolverInfo& info) override;
    void internalSingleStepSimulation(btScalar dt) override;
    std::uint64_t stepSerial_ = 0;
    std::uint64_t topologyGeneration_ = 1;
    std::map<btSoftBody*, SoftGroundContact> softGround_;
    SoftGroundDispatcher* softGroundDispatcher_ = nullptr;
    double softStepRatio_ = 1.0;
    physics_backend::StepTiming stepTiming_;
    physics_backend::EngineOverride engineOverride_;
    bool embeddedSolverOnly_ = false;
    bool offline_ = false;
    std::vector<btScalar> savedDamping_;
#endif
private:
    btScalar springErp_ = 0, springCfm_ = 0;
    bool springTuningDirty_ = true;
};

}  // namespace mikumikustudio
