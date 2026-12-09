#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "btBulletDynamicsCommon.h"

#if !MMD_ORIGINAL_PROFILE
#include <mms/physics_backend.h>
#include "mesh_hull.hpp"
#include "mesh_hull_source.hpp"
#include "physics_engine_settings.hpp"
#include "physics_world_snapshot.hpp"
#include "../plugins/physics_solver_registry.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "playback_constraint.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>
#endif

namespace mikumikustudio::physics_backend {
namespace {
Engine selected=Engine::Bullet275;
#if !MMD_ORIGINAL_PROFILE

void Copy(float* out,const btVector3& value) {
    for (int axis=0;axis<3;++axis) out[axis]=value[axis];
}
unsigned Motion(const btRigidBody& body) {
    if (body.isKinematicObject()) return MMS_PHYSICS_MOTION_KINEMATIC;
    return body.getInvMass()>0.f?MMS_PHYSICS_MOTION_DYNAMIC:MMS_PHYSICS_MOTION_STATIC;
}
bool KeepsHostPose(const MmsPhysicsStateV1& input, const MmsPhysicsStateV1& output) {
    // Translation is passed through directly. A solver round trip through a
    // quaternion may change the basis slightly without changing the pose.
    for (int axis = 0; axis < 3; ++axis)
        if (input.world[12 + axis] != output.world[12 + axis]) return false;
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            const int i = 4 * column + row;
            if (!(std::abs(input.world[i] - output.world[i]) <= 1e-4f)) return false;
        }
    }
    return true;
}
// Collects per-body hull point clouds for a solver that advertised
// MMS_PHYSICS_CAP_MESH_HULLS. Published models reuse the hulls precomputed at
// physics creation (zero real-time vertex scanning); synthetic test models
// without precomputed hulls fall back to mesh_hull::BuildHulls().
void BuildBodyHulls(const std::vector<MmsPhysicsBodyV1>& bodies,
                    const std::vector<MmsPhysicsStateV1>& states,
                    const std::vector<btRigidBody*>& native,
                    std::vector<mesh_hull::Hull>& fallbackHulls,
                    std::vector<MmsPhysicsBodyHullV1>& hullEntries,
                    std::vector<std::shared_ptr<const mesh_hull_source::PrecomputedModel>>& keepAlive) {
    const auto& published = mesh_hull_source::Published();
    if (published.empty() || native.empty()) return;
    std::unordered_map<const btRigidBody*, std::uint32_t> indices;
    indices.reserve(native.size());
    for (std::uint32_t i = 0; i < native.size(); ++i) indices.emplace(native[i], i);

    const mesh_hull::Limits limits{};
    std::size_t totalPoints = 0;
    std::vector<bool> emitted(native.size(), false);
    std::vector<std::vector<mesh_hull::RigidCandidate>> candidates(published.size());
    std::vector<mesh_hull::ModelInput> fallbackModels;
    fallbackModels.reserve(published.size());
    hullEntries.reserve(native.size());

    for (std::size_t model = 0; model < published.size(); ++model) {
        const auto& source = published[model];
        if (source.precomputed) {
            keepAlive.push_back(source.precomputed);
            for (std::uint32_t rigid = 0; rigid < source.rigidCount; ++rigid) {
                const auto& binding = source.rigids[rigid];
                if (!binding.body) continue;
                const auto found = indices.find(binding.body);
                if (found == indices.end()) continue;
                const auto index = found->second;
                if (emitted[index] || bodies[index].shape == MMS_PHYSICS_SHAPE_PLANE) continue;
                const auto* points = mesh_hull_source::FindPrecomputedHull(
                    source.precomputed.get(), binding.body);
                if (!points || points->size() < 12) continue;
                const auto pointCount = static_cast<std::uint32_t>(points->size() / 3);
                if (totalPoints + pointCount > limits.maximumPointsTotal) continue;
                totalPoints += pointCount;
                emitted[index] = true;
                hullEntries.push_back({index, pointCount, points->data()});
            }
            continue;
        }
        auto& list = candidates[model];
        list.reserve(source.rigidCount);
        for (std::uint32_t rigid = 0; rigid < source.rigidCount; ++rigid) {
            const auto& binding = source.rigids[rigid];
            if (!binding.body) continue;
            const auto found = indices.find(binding.body);
            if (found == indices.end()) continue;
            const auto index = found->second;
            if (emitted[index] || bodies[index].shape == MMS_PHYSICS_SHAPE_PLANE) continue;
            mesh_hull::RigidCandidate candidate;
            candidate.bodyIndex = index;
            candidate.shape = bodies[index].shape;
            candidate.boneIndex = binding.boneIndex;
            for (int value = 0; value < 16; ++value)
                candidate.initialWorld[value] = states[index].world[value];
            candidate.hasRestInverse = binding.hasRestInverse;
            if (binding.hasRestInverse) {
                for (int value = 0; value < 16; ++value)
                    candidate.restInverse[value] = binding.restInverse[value];
            }
            list.push_back(candidate);
        }
        if (list.empty()) continue;
        fallbackModels.push_back({source.format, source.vertices, source.vertexCount, source.boneCount,
                                  list.data(), static_cast<std::uint32_t>(list.size())});
    }
    if (!fallbackModels.empty()) {
        mesh_hull::Limits remaining = limits;
        remaining.maximumPointsTotal = totalPoints < limits.maximumPointsTotal
            ? limits.maximumPointsTotal - totalPoints : 0;
        if (remaining.maximumPointsTotal >= 4) {
            mesh_hull::BuildHulls(fallbackModels.data(), fallbackModels.size(), remaining, fallbackHulls);
            for (const auto& hull : fallbackHulls) {
                if (hull.bodyIndex >= emitted.size() || emitted[hull.bodyIndex]) continue;
                emitted[hull.bodyIndex] = true;
                hullEntries.push_back({hull.bodyIndex,
                    static_cast<std::uint32_t>(hull.points.size() / 3),
                    hull.points.data()});
            }
        }
    }
}
struct Session {
    struct CachedConstraint {
        const btTypedConstraint* raw = nullptr;
        const PlaybackSpringConstraint* spring = nullptr;
        unsigned bodyA = 0, bodyB = 0;
        std::uint8_t disableLinkedCollision = 0;
    };
    MmsHandle provider = 0;
    // Set once the persisted engine settings were offered to this provider.
    MmsHandle settingsApplied = 0;
    std::shared_ptr<physics_solver::World> external;
    std::vector<btRigidBody*> native, boundNative;
    std::vector<MmsPhysicsBodyV1> bodies, scratchDescriptors;
    std::vector<MmsPhysicsJointV1> joints, scratchConstraints;
    std::unordered_map<const btRigidBody*, unsigned> bodyIndices;
    std::vector<CachedConstraint> cachedConstraints;
    std::vector<MmsPhysicsStateV1> input,output;
    bool warnedExternal=false;
    bool hasSoftBodies = false;
    bool constraintsValid = false;
    bool topologySynced = false;
    std::uint64_t topologyGeneration = 0;
    ~Session() { Reset(); }
    void Reset() {
        external.reset();
        topologySynced = false;
    }
    bool Gather(const btDiscreteDynamicsWorld& world,std::vector<MmsPhysicsBodyV1>& descriptors,
                std::vector<MmsPhysicsJointV1>& constraints,
                const std::unordered_map<const btRigidBody*, MmsHandle>* bodySolvers = nullptr,
                MmsHandle targetSolver = 0) {
        native.clear();
        descriptors.clear();
        constraints.clear();
        hasSoftBodies = false;
        const auto& objects=world.getCollisionObjectArray();
        native.reserve(static_cast<std::size_t>(objects.size()));
        descriptors.reserve(static_cast<std::size_t>(objects.size()));
        bool sameBodies = !boundNative.empty();
        for (int i=0;i<objects.size();++i) {
            auto* rigid=btRigidBody::upcast(objects[i]);
            if (!rigid) {
                if (objects[i]->getInternalType()==btCollisionObject::CO_SOFT_BODY) {
                    hasSoftBodies = true;
                    continue;
                }
                constraintsValid = false;
                return false;
            }
            if (!rigid->getBroadphaseHandle()) {
                constraintsValid = false;
                return false;
            }
            const int nativeCallbacks=btCollisionObject::CF_NO_CONTACT_RESPONSE|
                                      btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK;
            if (rigid->getCollisionFlags()&nativeCallbacks) {
                constraintsValid = false;
                return false;
            }
            const auto* shape=rigid->getCollisionShape();
            if (!shape) {
                constraintsValid = false;
                return false;
            }
            MmsPhysicsBodyV1 body{};
            body.id = native.size() + 1;
            body.motion=Motion(*rigid);
            if (bodySolvers && body.motion == MMS_PHYSICS_MOTION_DYNAMIC) {
                const auto it = bodySolvers->find(rigid);
                const MmsHandle owner = it != bodySolvers->end() ? it->second : MmsHandle{0};
                if (owner != targetSolver) body.motion = MMS_PHYSICS_MOTION_KINEMATIC;
            }
            body.margin=shape->getMargin();
            switch (shape->getShapeType()) {
            case SPHERE_SHAPE_PROXYTYPE:
                body.shape=MMS_PHYSICS_SHAPE_SPHERE;
                body.size[0]=static_cast<const btSphereShape*>(shape)->getRadius();
                break;
            case BOX_SHAPE_PROXYTYPE:
                body.shape=MMS_PHYSICS_SHAPE_BOX;
                Copy(body.size,static_cast<const btBoxShape*>(shape)->getHalfExtentsWithMargin());
                break;
            case CAPSULE_SHAPE_PROXYTYPE: {
                const auto* capsule=static_cast<const btCapsuleShape*>(shape);
                if (capsule->getUpAxis()!=1) {
                    constraintsValid = false;
                    return false;
                }
                body.shape=MMS_PHYSICS_SHAPE_CAPSULE_Y;
                body.size[0]=capsule->getRadius();
                body.size[1]=2.f*capsule->getHalfHeight();
                break;
            }
            case STATIC_PLANE_PROXYTYPE: {
                const auto* plane=static_cast<const btStaticPlaneShape*>(shape);
                body.shape=MMS_PHYSICS_SHAPE_PLANE;
                Copy(body.plane,plane->getPlaneNormal());
                body.plane[3]=plane->getPlaneConstant();
                break;
            }
            default:
                constraintsValid = false;
                return false;
            }
            if (body.motion==MMS_PHYSICS_MOTION_DYNAMIC) {
                body.mass=1.f/rigid->getInvMass();
                for (int axis=0;axis<3;++axis) {
                    const auto inverse=rigid->getInvInertiaDiagLocal()[axis];
                    body.inertia[axis]=inverse>0.f?1.f/inverse:0.f;
                }
            }
            body.linearDamping=rigid->getLinearDamping();
            body.angularDamping=rigid->getAngularDamping();
            body.friction=rigid->getFriction();
            body.restitution=rigid->getRestitution();
            body.collisionGroup=static_cast<unsigned short>(rigid->getBroadphaseHandle()->m_collisionFilterGroup);
            body.collisionMask=static_cast<unsigned short>(rigid->getBroadphaseHandle()->m_collisionFilterMask);
            if (sameBodies && (native.size() >= boundNative.size() || boundNative[native.size()] != rigid))
                sameBodies = false;
            native.push_back(rigid);
            descriptors.push_back(body);
        }
        if (sameBodies && native.size() != boundNative.size()) sameBodies = false;
        const int numConstraints = world.getNumConstraints();
        constraints.reserve(static_cast<std::size_t>(numConstraints));
        bool reuseConstraints = sameBodies && constraintsValid &&
            static_cast<std::size_t>(numConstraints) == cachedConstraints.size();
        if (reuseConstraints) {
            for (int i = 0; i < numConstraints; ++i) {
                const auto& cached = cachedConstraints[static_cast<std::size_t>(i)];
                if (world.getConstraint(i) != cached.raw ||
                    &cached.spring->getRigidBodyA() != native[cached.bodyA] ||
                    &cached.spring->getRigidBodyB() != native[cached.bodyB]) {
                    reuseConstraints = false;
                    break;
                }
            }
        }
        if (!reuseConstraints) {
            bodyIndices.clear();
            bodyIndices.reserve(native.size());
            for (std::size_t i = 0; i < native.size(); ++i)
                bodyIndices.emplace(native[i], static_cast<unsigned>(i));
            cachedConstraints.clear();
            cachedConstraints.reserve(static_cast<std::size_t>(numConstraints));
            for (int i = 0; i < numConstraints; ++i) {
                const auto* raw = world.getConstraint(i);
                const auto* joint = dynamic_cast<const PlaybackSpringConstraint*>(raw);
                if (!joint) {
                    constraintsValid = false;
                    return false;
                }
                const auto a = bodyIndices.find(&joint->getRigidBodyA());
                const auto b = bodyIndices.find(&joint->getRigidBodyB());
                if (a == bodyIndices.end() || b == bodyIndices.end()) {
                    constraintsValid = false;
                    return false;
                }
                auto& bodyA = const_cast<btRigidBody&>(joint->getRigidBodyA());
                auto& bodyB = const_cast<btRigidBody&>(joint->getRigidBodyB());
                const std::uint8_t disableLinked = bodyA.checkCollideWith(&bodyB) ? 0u : 1u;
                cachedConstraints.push_back({raw, joint, a->second, b->second, disableLinked});
            }
            constraintsValid = true;
        }
        for (const auto& entry : cachedConstraints) {
            if (entry.bodyA == entry.bodyB) continue;
            if (bodySolvers &&
                descriptors[entry.bodyA].motion != MMS_PHYSICS_MOTION_DYNAMIC &&
                descriptors[entry.bodyB].motion != MMS_PHYSICS_MOTION_DYNAMIC)
                continue;
            const auto* joint = entry.spring;
            MmsPhysicsJointV1 state{};
            state.bodyA = entry.bodyA;
            state.bodyB = entry.bodyB;
            state.useLinearReferenceFrameA = 1;
            joint->getFrameOffsetA().getOpenGLMatrix(state.frameA);
            joint->getFrameOffsetB().getOpenGLMatrix(state.frameB);
            state.disableLinkedCollision = entry.disableLinkedCollision;
            const auto* linear = const_cast<PlaybackSpringConstraint*>(joint)->getTranslationalLimitMotor();
            Copy(state.linearLower, linear->m_lowerLimit);
            Copy(state.linearUpper, linear->m_upperLimit);
            for (int axis = 0; axis < 3; ++axis) {
                const auto* angular = const_cast<PlaybackSpringConstraint*>(joint)->getRotationalLimitMotor(axis);
                state.angularLower[axis] = angular->m_loLimit;
                state.angularUpper[axis] = angular->m_hiLimit;
            }
            for (int axis = 0; axis < 6; ++axis) {
                state.springEnabled[axis] = joint->SpringEnabled(axis);
                state.stiffness[axis] = joint->SpringStiffness(axis);
                state.damping[axis] = joint->SpringDamping(axis);
                state.equilibrium[axis] = joint->SpringEquilibrium(axis);
            }
            constraints.push_back(state);
        }
        input.resize(native.size());
        output.resize(native.size());
        for (std::size_t i=0;i<native.size();++i) {
            auto& state=input[i];
            auto& rigid=*native[i];
            state={};
            state.id=descriptors[i].id;
            rigid.getWorldTransform().getOpenGLMatrix(state.world);
            Copy(state.linearVelocity,rigid.getLinearVelocity());
            Copy(state.angularVelocity,rigid.getAngularVelocity());
            Copy(state.force,rigid.getTotalForce());
            Copy(state.torque,rigid.getTotalTorque());
        }
        return true;
    }
    template<class T> static bool Same(const std::vector<T>& a,const std::vector<T>& b) {
        return a.size()==b.size()&&(a.empty()||std::memcmp(a.data(),b.data(),a.size()*sizeof(T))==0);
    }
    bool ValidateOutput() const {
        for (std::size_t i = 0; i < output.size(); ++i) {
            const auto& state = output[i];
            if (state.id != input[i].id) return false;
            for (const auto value:state.linearVelocity) if (!std::isfinite(value)) return false;
            for (const auto value:state.angularVelocity) if (!std::isfinite(value)) return false;
            if (bodies[i].motion != MMS_PHYSICS_MOTION_DYNAMIC) {
                // Fast path: solver echoed host input pose unchanged (already finite & orthonormal).
                if (std::memcmp(input[i].world, state.world, sizeof(state.world)) == 0) {
                    continue;
                }
                if (!KeepsHostPose(input[i], state)) return false;
            }
            if (std::abs(state.world[3]) > 1e-4f ||
                std::abs(state.world[7]) > 1e-4f || std::abs(state.world[11]) > 1e-4f ||
                std::abs(state.world[15] - 1.f) > 1e-4f) return false;
            for (const auto value:state.world) if (!std::isfinite(value)) return false;
            const btVector3 x(state.world[0], state.world[1], state.world[2]);
            const btVector3 y(state.world[4], state.world[5], state.world[6]);
            const btVector3 z(state.world[8], state.world[9], state.world[10]);
            constexpr float tolerance = .002f;
            if (std::abs(x.length2() - 1.f) > tolerance || std::abs(y.length2() - 1.f) > tolerance ||
                std::abs(z.length2() - 1.f) > tolerance || std::abs(x.dot(y)) > tolerance ||
                std::abs(y.dot(z)) > tolerance || std::abs(z.dot(x)) > tolerance ||
                x.cross(y).dot(z) < 0.f) return false;
        }
        return true;
    }
    bool EnsureExternal(bool allowInactive, bool skipPersistedSettings) {
        if (external && external->Available()) return true;
        uint64_t required = joints.empty() ? 0 : MMS_PHYSICS_CAP_SPRING_6DOF;
        for (const auto& body : bodies) {
            required |= UINT64_C(1) << body.shape;
            if (body.motion == MMS_PHYSICS_MOTION_KINEMATIC) required |= MMS_PHYSICS_CAP_KINEMATIC;
        }
        const bool meshHulls = physics_solver::WantsMeshHulls(provider);
        std::vector<mesh_hull::Hull> fallbackHulls;
        std::vector<MmsPhysicsBodyHullV1> hullEntries;
        std::vector<std::shared_ptr<const mesh_hull_source::PrecomputedModel>> keepAlive;
        if (meshHulls) {
            BuildBodyHulls(bodies, input, native, fallbackHulls, hullEntries, keepAlive);
        }
        if (provider && settingsApplied != provider) {
            if (!skipPersistedSettings) {
                const auto applied = physics_engine_settings::ApplyPersisted(provider);
                if (applied != MMS_OK)
                    runtime_log::Trace("PHYSICS external solver %llu rejected persisted engine settings (%d)",
                                       static_cast<unsigned long long>(provider), int(applied));
            }
            settingsApplied = provider;
        }
        static auto queryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
            if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
            if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
            if (outStruct) {
                if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                MmsHeader header{};
                std::memcpy(&header, outStruct, sizeof(header));
                if (header.size != outSize) return MMS_E_ARGUMENT;
                if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
            }
            return MMS_E_UNSUPPORTED;
        };
        const MmsPhysicsSceneV1 scene{{sizeof(MmsPhysicsSceneV1), 1, 0},
            static_cast<uint32_t>(bodies.size()), static_cast<uint32_t>(joints.size()),
            bodies.data(), input.data(), joints.data(),
            meshHulls ? static_cast<std::uint32_t>(hullEntries.size()) : 0u,
            (meshHulls && !hullEntries.empty()) ? hullEntries.data() : nullptr,
            nullptr, queryData};
        external = physics_solver::Create(provider, scene, required, allowInactive);
        return bool(external);
    }
    bool FillInput(const btDiscreteDynamicsWorld& world,
                   const std::unordered_map<const btRigidBody*, MmsHandle>* bodySolvers = nullptr,
                   MmsHandle targetSolver = 0) {
        constexpr int nativeCallbacks = btCollisionObject::CF_NO_CONTACT_RESPONSE |
                                        btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK;
        input.resize(native.size());
        output.resize(native.size());
        for (std::size_t i = 0; i < native.size(); ++i) {
            auto& rigid = *native[i];
            unsigned expectedMotion = Motion(rigid);
            if (bodySolvers && expectedMotion == MMS_PHYSICS_MOTION_DYNAMIC) {
                const auto it = bodySolvers->find(&rigid);
                const MmsHandle owner = it != bodySolvers->end() ? it->second : MmsHandle{0};
                if (owner != targetSolver) expectedMotion = MMS_PHYSICS_MOTION_KINEMATIC;
            }
            if (!rigid.getBroadphaseHandle() || (rigid.getCollisionFlags() & nativeCallbacks) ||
                expectedMotion != bodies[i].motion)
                return false;
            auto& state = input[i];
            state = {};
            state.id = bodies[i].id;
            rigid.getWorldTransform().getOpenGLMatrix(state.world);
            Copy(state.linearVelocity, rigid.getLinearVelocity());
            Copy(state.angularVelocity, rigid.getAngularVelocity());
            Copy(state.force, rigid.getTotalForce());
            Copy(state.torque, rigid.getTotalTorque());
        }
        return true;
    }
    bool SyncTopology(const btDiscreteDynamicsWorld& world, MmsHandle selectedProvider,
                      const std::unordered_map<const btRigidBody*, MmsHandle>* bodySolvers = nullptr) {
        if (!selectedProvider) return false;
        if (const auto* dynamicWorld = dynamic_cast<const DynamicsWorld*>(&world)) {
            const auto gen = dynamicWorld->TopologyGeneration();
            const int expectedObjects = static_cast<int>(boundNative.size()) +
                dynamicWorld->getSoftBodyArray().size();
            if (topologySynced && provider == selectedProvider && external && external->Available() &&
                topologyGeneration == gen &&
                world.getCollisionObjectArray().size() == expectedObjects &&
                world.getNumConstraints() == static_cast<int>(cachedConstraints.size()) &&
                FillInput(world, bodySolvers, selectedProvider)) {
                return true;
            }
        }
        if (!Gather(world, scratchDescriptors, scratchConstraints, bodySolvers, selectedProvider)) {
            Reset();
            return false;
        }
        if (provider != selectedProvider) {
            Reset();
            provider = selectedProvider;
            warnedExternal = false;
        }
        if (native != boundNative || !Same(scratchDescriptors, bodies) || !Same(scratchConstraints, joints)) {
            Reset();
            boundNative = native;
            bodies.swap(scratchDescriptors);
            joints.swap(scratchConstraints);
        }
        if (const auto* dynamicWorld = dynamic_cast<const DynamicsWorld*>(&world)) {
            topologyGeneration = dynamicWorld->TopologyGeneration();
            topologySynced = true;
        } else {
            topologySynced = false;
        }
        return true;
    }
    bool Prepare(const btDiscreteDynamicsWorld& world, MmsHandle selectedProvider) {
        if (!SyncTopology(world, selectedProvider)) return false;
        if (native.empty()) {
            if (hasSoftBodies && physics_solver::HasWorldSoftSolver(provider))
                return EnsureExternal(false, false);
            external.reset();
            return true;
        }
        return EnsureExternal(false, false);
    }
    bool StepExternal(std::uint32_t stateCount, std::uint32_t solverIterations,
                      float seconds, float erp, float cfm, const StepTiming& timing,
                      bool allowInactive, bool skipPersistedSettings) {
        if (!EnsureExternal(allowInactive, skipPersistedSettings)) return false;
        if (!stateCount) return true;
        // Clear only opaque IDs instead of zero-filling the entire output buffer
        // (ValidateOutput rejects any entry whose ID was not written by the solver).
        for (auto& entry : output) entry.id = 0;
        static auto stepQueryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
            if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
            if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
            if (outStruct) {
                if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                MmsHeader header{};
                std::memcpy(&header, outStruct, sizeof(header));
                if (header.size != outSize) return MMS_E_ARGUMENT;
                if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
            }
            return MMS_E_UNSUPPORTED;
        };
        const MmsPhysicsStepV1 request{{sizeof(MmsPhysicsStepV1), 1, 0}, stateCount,
            solverIterations, seconds, erp, cfm, 0, input.data(), output.data(),
            timing.timelineSpeed, timing.stepRateHz, timing.referenceRateHz, timing.frameBudgetSeconds,
            0u, 0u, nullptr, nullptr, nullptr, stepQueryData};
        const bool stepped = external->Step(request);
        if (stepped && ValidateOutput()) return true;
        external.reset();
        if (!warnedExternal) {
            runtime_log::Trace("PHYSICS external solver %llu rejected its step result",
                               static_cast<unsigned long long>(provider));
            warnedExternal = true;
        }
        return false;
    }
    bool Step(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
              MmsHandle selectedProvider, bool allowInactive, bool skipPersistedSettings) {
        if (!SyncTopology(world, selectedProvider)) return false;
        if (native.empty()) {
            if (hasSoftBodies && physics_solver::HasWorldSoftSolver(provider))
                StepExternal(0, 0, seconds, 0.f, 0.f, timing, allowInactive, skipPersistedSettings);
            else external.reset();
            return true;
        }
        const auto stateCount = static_cast<std::uint32_t>(native.size());
        const auto solverIterations = static_cast<std::uint32_t>(world.getSolverInfo().m_numIterations);
        const float erp = world.getSolverInfo().m_erp;
        const float cfm = world.getSolverInfo().m_globalCfm;
        if (!StepExternal(stateCount, solverIterations, seconds, erp, cfm, timing,
                          allowInactive, skipPersistedSettings)) {
            return false;
        }
        for (std::size_t i=0;i<native.size();++i) {
            if (bodies[i].motion != MMS_PHYSICS_MOTION_DYNAMIC) continue;
            auto& rigid=*native[i];
            const auto& state=output[i];
            btTransform transform;
            transform.setFromOpenGLMatrix(state.world);
            rigid.setCenterOfMassTransform(transform);
            rigid.setLinearVelocity(btVector3(state.linearVelocity[0],state.linearVelocity[1],state.linearVelocity[2]));
            rigid.setAngularVelocity(btVector3(state.angularVelocity[0],state.angularVelocity[1],state.angularVelocity[2]));
        }
        return true;
    }
    struct PendingWrite {
        btRigidBody* rigid = nullptr;
        MmsPhysicsStateV1 state{};
    };
    bool StepFiltered(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
                      MmsHandle selectedProvider,
                      const std::unordered_map<const btRigidBody*, MmsHandle>& bodySolvers,
                      bool skipPersistedSettings,
                      std::vector<PendingWrite>& pendingWrites) {
        if (!SyncTopology(world, selectedProvider, &bodySolvers)) return false;
        if (native.empty()) return true;
        const auto stateCount = static_cast<std::uint32_t>(native.size());
        const auto solverIterations = static_cast<std::uint32_t>(world.getSolverInfo().m_numIterations);
        const float erp = world.getSolverInfo().m_erp;
        const float cfm = world.getSolverInfo().m_globalCfm;
        if (!StepExternal(stateCount, solverIterations, seconds, erp, cfm, timing,
                          true, skipPersistedSettings)) {
            return false;
        }
        for (std::size_t i = 0; i < native.size(); ++i) {
            if (bodies[i].motion != MMS_PHYSICS_MOTION_DYNAMIC) continue;
            pendingWrites.push_back({native[i], output[i]});
        }
        return true;
    }
};
std::unordered_map<btDiscreteDynamicsWorld*,std::unique_ptr<Session>> sessions;
std::unordered_map<btDiscreteDynamicsWorld*,std::unordered_map<MmsHandle, std::unique_ptr<Session>>> hybridSessions;
std::unordered_map<std::int32_t, std::uint64_t> modelSolverOverrides;

MmsHandle ResolveEffectiveSolver(std::int32_t modelSlot, MmsHandle globalProvider) noexcept {
    const auto it = modelSolverOverrides.find(modelSlot);
    if (it == modelSolverOverrides.end() || it->second == kModelSolverFollowGlobal)
        return globalProvider;
    if (it->second == kModelSolverBuiltin)
        return 0;
    const auto candidate = static_cast<MmsHandle>(it->second);
    if (!physics_solver::IsRegistered(candidate) || physics_solver::OfflineBakeOnly(candidate))
        return 0;
    return candidate;
}

template <class RunBuiltinFn>
StepResult RunHybridStep(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
                         const EngineOverride& engineOverride, RunBuiltinFn&& runBuiltin) {
    if (physics_solver::Busy() || !std::isfinite(seconds) || seconds <= 0.f)
        return StepResult::NotHandled;
    if (engineOverride.active || modelSolverOverrides.empty()) {
        return Step(world, seconds, timing, engineOverride) ? StepResult::HandledAll : StepResult::NotHandled;
    }
    MmsHandle globalProvider = physics_solver::Active();
    if (globalProvider && physics_solver::OfflineBakeOnly(globalProvider)) globalProvider = 0;

    std::unordered_map<const btRigidBody*, std::int32_t> bodyToSlot;
    for (const auto& model : mesh_hull_source::Published()) {
        if (!model.rigids || model.modelSlot < 0) continue;
        for (std::uint32_t r = 0; r < model.rigidCount; ++r) {
            if (model.rigids[r].body) bodyToSlot.emplace(model.rigids[r].body, model.modelSlot);
        }
    }

    std::unordered_map<const btRigidBody*, MmsHandle> bodySolvers;
    std::vector<MmsHandle> externalSolvers;
    bool hasBuiltinDynamic = false;
    const auto& objects = world.getCollisionObjectArray();
    for (int i = 0; i < objects.size(); ++i) {
        const auto* rigid = btRigidBody::upcast(objects[i]);
        if (!rigid) continue;
        MmsHandle owner = globalProvider;
        if (const auto slotIt = bodyToSlot.find(rigid); slotIt != bodyToSlot.end())
            owner = ResolveEffectiveSolver(slotIt->second, globalProvider);
        bodySolvers.emplace(rigid, owner);
        if (Motion(*rigid) == MMS_PHYSICS_MOTION_DYNAMIC) {
            if (owner == 0) {
                hasBuiltinDynamic = true;
            } else if (std::find(externalSolvers.begin(), externalSolvers.end(), owner) == externalSolvers.end()) {
                externalSolvers.push_back(owner);
            }
        }
    }
    if (externalSolvers.empty()) return StepResult::NotHandled;

    auto& worldHybrid = hybridSessions[&world];
    std::vector<Session::PendingWrite> pendingWrites;
    for (const MmsHandle solver : externalSolvers) {
        auto& sub = worldHybrid[solver];
        if (!sub) sub = std::make_unique<Session>();
        if (!sub->StepFiltered(world, seconds, timing, solver, bodySolvers,
                               engineOverride.skipPersistedSettings, pendingWrites)) {
            hasBuiltinDynamic = true;
        }
    }
    if (pendingWrites.empty()) return StepResult::NotHandled;

    if (hasBuiltinDynamic) {
        struct SavedBody {
            btRigidBody* body;
            btScalar mass;
            btVector3 localInertia;
            int collisionFlags;
            int activationState;
            btScalar deactivationTime;
        };
        std::vector<SavedBody> savedBodies;
        savedBodies.reserve(pendingWrites.size());
        for (const auto& entry : pendingWrites) {
            auto* body = entry.rigid;
            const btScalar invMass = body->getInvMass();
            const btScalar mass = invMass > btScalar(0) ? btScalar(1) / invMass : btScalar(0);
            const auto& invIn = body->getInvInertiaDiagLocal();
            const btVector3 localInertia(
                invIn.x() > btScalar(0) ? btScalar(1) / invIn.x() : btScalar(0),
                invIn.y() > btScalar(0) ? btScalar(1) / invIn.y() : btScalar(0),
                invIn.z() > btScalar(0) ? btScalar(1) / invIn.z() : btScalar(0));
            savedBodies.push_back({body, mass, localInertia, body->getCollisionFlags(),
                                   body->getActivationState(), body->getDeactivationTime()});
            body->setMassProps(btScalar(0), btVector3(0, 0, 0));
            body->setCollisionFlags(body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
            body->updateInertiaTensor();
        }
        struct RestoreGuard {
            const std::vector<SavedBody>& bodies;
            ~RestoreGuard() {
                for (const auto& s : bodies) {
                    s.body->setCollisionFlags(s.collisionFlags);
                    s.body->setMassProps(s.mass, s.localInertia);
                    s.body->updateInertiaTensor();
                    s.body->forceActivationState(s.activationState);
                    s.body->setDeactivationTime(s.deactivationTime);
                }
            }
        } guard{savedBodies};
        runBuiltin();
    }

    for (const auto& entry : pendingWrites) {
        entry.rigid->setLinearVelocity(btVector3(
            entry.state.linearVelocity[0], entry.state.linearVelocity[1], entry.state.linearVelocity[2]));
        entry.rigid->setAngularVelocity(btVector3(
            entry.state.angularVelocity[0], entry.state.angularVelocity[1], entry.state.angularVelocity[2]));
        btTransform transform;
        transform.setFromOpenGLMatrix(entry.state.world);
        entry.rigid->setCenterOfMassTransform(transform);
    }
    return hasBuiltinDynamic ? StepResult::HandledPartialHybrid : StepResult::HandledAll;
}
#endif
}
}

#if !MMD_ORIGINAL_PROFILE
namespace mikumikustudio {
namespace {
void AddMixedSoftContacts(DynamicsWorld& world) {
    using Mode = btSoftBody::fCollision;
    const auto& bodies = world.getSoftBodyArray();
    int modes = 0;
    for (int i = 0; i < bodies.size(); ++i) modes |= bodies[i]->m_cfg.collisions;
    if ((modes & Mode::SVSmask) != (Mode::CL_SS | Mode::VF_SS)) return;
    const auto& pairs = world.getBroadphase()->getOverlappingPairCache()->getOverlappingPairArray();
    for (int i = 0; i < pairs.size(); ++i) {
        const auto& pair = pairs[i];
        if (!pair.m_pProxy0 || !pair.m_pProxy1 || !pair.m_pProxy0->m_clientObject || !pair.m_pProxy1->m_clientObject) continue;
        auto* first = btSoftBody::upcast(static_cast<btCollisionObject*>(pair.m_pProxy0->m_clientObject));
        auto* second = btSoftBody::upcast(static_cast<btCollisionObject*>(pair.m_pProxy1->m_clientObject));
        if (!first || !second) continue;
        const int a = first->m_cfg.collisions & Mode::SVSmask;
        const int b = second->m_cfg.collisions & Mode::SVSmask;
        const bool mixed = (a == Mode::CL_SS && b == Mode::VF_SS) || (a == Mode::VF_SS && b == Mode::CL_SS);
        if (!mixed || !world.getDispatcher()->needsCollision(first, second)) continue;

        // Bullet's usual dispatch produces neither mode for a mixed pair.
        // Add vertex/face contacts here and preserve both objects' settings.
        auto& clustered = a == Mode::CL_SS ? *first : *second;
        if (clustered.m_faces.size() && clustered.m_fdbvt.empty()) clustered.initializeFaceTree();
        struct RestoreMode {
            int& mode;
            int saved;
            ~RestoreMode() { mode = saved; }
        } restore{clustered.m_cfg.collisions, clustered.m_cfg.collisions};
        restore.mode = (restore.saved & ~Mode::SVSmask) | Mode::VF_SS;
        first->defaultCollisionHandler(second);
    }
}

bool FiniteVector(const btVector3& value) {
    return std::isfinite(value.x()) && std::isfinite(value.y()) && std::isfinite(value.z());
}

// Bullet's vertex/face handler divides by the separation length. At exact
// contact use the face orientation and the previous positions to select a side.
void RepairVertexContacts(btSoftBody& body) {
    auto& contacts = body.m_scontacts;
    int valid = 0;
    for (int i = 0; i < contacts.size(); ++i) {
        auto& contact = contacts[i];
        if (!FiniteVector(contact.m_weights)) continue;
        if (!FiniteVector(contact.m_normal) || contact.m_normal.length2() <= SIMD_EPSILON) {
            auto& face = *contact.m_face;
            const auto normal = (face.m_n[1]->m_x - face.m_n[0]->m_x).cross(face.m_n[2]->m_x - face.m_n[0]->m_x);
            if (!FiniteVector(normal) || normal.length2() <= SIMD_EPSILON * SIMD_EPSILON) continue;
            btVector3 previous = contact.m_node->m_q;
            for (int j = 0; j < 3; ++j) previous -= face.m_n[j]->m_q * contact.m_weights[j];
            contact.m_normal = normal.normalized() * (previous.dot(normal) < 0 ? -1.f : 1.f);
        }
        if (valid != i) contacts[valid] = contact;
        ++valid;
    }
    contacts.resize(valid);
}

void ApplyPinnedNodeReactions(const btSoftBody& body) {
    for (int i = 0; i < body.m_rcontacts.size(); ++i) {
        const auto& contact = body.m_rcontacts[i];
        if (contact.m_node->m_im != 0) continue;
        auto* rigid = btRigidBody::upcast(contact.m_cti.m_colObj);
        if (!rigid || rigid->isStaticOrKinematicObject()) continue;
        // The external soft solver cannot displace a fixed vertex. Resolve
        // the complementary rigid-body impulse using the contact's mass row.
        const auto& normal = contact.m_cti.m_normal;
        const auto relative = contact.m_node->m_x - contact.m_node->m_q -
            rigid->getVelocityInLocalPoint(contact.m_c1) * body.m_sst.sdt;
        const auto approach = relative.dot(normal);
        if (approach > SIMD_EPSILON) continue;
        const auto penetration = btMin(contact.m_node->m_x.dot(normal) + contact.m_cti.m_offset, btScalar(0));
        const auto tangent = relative - normal * approach;
        const auto impulse = contact.m_c0 * (relative - tangent * contact.m_c3 + normal * (penetration * contact.m_c4));
        if (FiniteVector(impulse)) rigid->applyImpulse(impulse, contact.m_c1);
    }
}

bool StepDeformable(const btAlignedObjectArray<btSoftBody*>& bodies, float dt,
                    const physics_solver::World* world, uint64_t topologyGeneration) {
    struct RigidTarget { btRigidBody* body; btVector3 relative; };
    struct DeformableScratch {
        std::vector<btSoftBody::Node*> sources;
        std::vector<MmsPhysicsSoftNodeV1> nodes;
        std::vector<MmsPhysicsSoftLinkV1> links;
        std::vector<MmsPhysicsSoftFaceV1> faces;
        std::vector<MmsPhysicsSoftAnchorV1> anchors;
        std::vector<MmsPhysicsSoftContactV1> contacts;
        std::vector<RigidTarget> anchorTargets, contactTargets;
        std::unordered_map<const btSoftBody::Node*, uint32_t> indices;
        std::unordered_map<uint64_t, float> restLengths;
        std::vector<MmsPhysicsSoftPositionV1> output;
        std::vector<MmsPhysicsSoftReactionV1> anchorReactions, contactReactions;
    };
    static thread_local DeformableScratch scratch;
    auto& sources = scratch.sources;
    auto& nodes = scratch.nodes;
    auto& links = scratch.links;
    auto& faces = scratch.faces;
    auto& anchors = scratch.anchors;
    auto& contacts = scratch.contacts;
    auto& anchorTargets = scratch.anchorTargets;
    auto& contactTargets = scratch.contactTargets;
    auto& indices = scratch.indices;
    auto& restLengths = scratch.restLengths;
    sources.clear();
    nodes.clear();
    links.clear();
    faces.clear();
    anchors.clear();
    contacts.clear();
    anchorTargets.clear();
    contactTargets.clear();
    indices.clear();
    uint32_t iterations = 10;
    for (int i = 0; i < bodies.size(); ++i) {
        auto& body = *bodies[i];
        iterations = std::max(iterations, uint32_t(std::clamp(body.m_cfg.piterations, 0, 64)));
        for (int j = 0; j < body.m_nodes.size(); ++j) {
            auto& node = body.m_nodes[j];
            indices.emplace(&node, uint32_t(nodes.size()));
            sources.push_back(&node);
            auto& input = nodes.emplace_back();
            physics_backend::Copy(input.predicted, node.m_x);
            physics_backend::Copy(input.previous, node.m_q);
            input.inverseMass = node.m_im;
        }
    }
    const auto edge = [](uint32_t a, uint32_t b) {
        return (uint64_t(std::min(a,b)) << 32) | std::max(a,b);
    };
    for (int i = 0; i < bodies.size(); ++i) {
        const auto& body = *bodies[i];
        restLengths.clear();
        for (int j = 0; j < body.m_links.size(); ++j) {
            const auto& link = body.m_links[j];
            const auto a = indices.at(link.m_n[0]);
            const auto b = indices.at(link.m_n[1]);
            if (link.m_rl <= SIMD_EPSILON) continue;
            const float stiffness = link.m_material->m_kLST;
            if (stiffness > 0) links.push_back({{a, b}, link.m_rl, stiffness});
            if (!link.m_bbending && body.m_faces.size()) restLengths.emplace(edge(a,b), link.m_rl);
        }
        for (int j = 0; j < body.m_faces.size(); ++j) {
            const auto& face = body.m_faces[j];
            if (face.m_material->m_kAST <= 0) continue;
            const auto a = indices.at(face.m_n[0]);
            const auto b = indices.at(face.m_n[1]);
            const auto c = indices.at(face.m_n[2]);
            const auto ab = restLengths.find(edge(a,b));
            const auto ac = restLengths.find(edge(a,c));
            const auto bc = restLengths.find(edge(b,c));
            if (ab != restLengths.end() && ac != restLengths.end() && bc != restLengths.end())
                faces.push_back({{a,b,c}, {ab->second,ac->second,bc->second}, face.m_material->m_kAST});
        }
        for (int j = 0; j < body.m_anchors.size(); ++j) {
            const auto& anchor = body.m_anchors[j];
            auto& input = anchors.emplace_back();
            input.node = indices.at(anchor.m_node);
            const auto point = anchor.m_body->getWorldTransform() * anchor.m_local;
            physics_backend::Copy(input.target, point);
            anchorTargets.push_back({anchor.m_body, point - anchor.m_body->getCenterOfMassPosition()});
            input.stiffness = body.m_cfg.kAHR;
        }
        const float width = std::max(.004f, body.m_sst.radmrg * .125f);
        for (int j = 0; j < body.m_rcontacts.size(); ++j) {
            const auto& contact = body.m_rcontacts[j];
            if (contact.m_node->m_im == 0) continue;
            auto& input = contacts.emplace_back();
            input.count = 1;
            input.node[0] = indices.at(contact.m_node);
            input.weight[0] = 1;
            physics_backend::Copy(input.normal, contact.m_cti.m_normal);
            input.offset = contact.m_cti.m_offset;
            input.width = width;
            input.friction = body.m_cfg.kDF * contact.m_cti.m_colObj->getFriction();
            auto* rigid = btRigidBody::upcast(contact.m_cti.m_colObj);
            contactTargets.push_back({rigid, contact.m_c1});
            if (rigid) physics_backend::Copy(input.surfaceMotion, rigid->getVelocityInLocalPoint(contact.m_c1) * dt);
        }
        for (int j = 0; j < body.m_scontacts.size(); ++j) {
            const auto& contact = body.m_scontacts[j];
            auto& input = contacts.emplace_back();
            input.count = 4;
            input.node[0] = indices.at(contact.m_node);
            input.weight[0] = 1;
            for (int k = 0; k < 3; ++k) {
                input.node[k+1] = indices.at(contact.m_face->m_n[k]);
                input.weight[k+1] = -contact.m_weights[k];
            }
            physics_backend::Copy(input.normal, contact.m_normal);
            input.offset = -contact.m_margin;
            input.width = width;
            input.friction = contact.m_friction;
            contactTargets.push_back({nullptr, btVector3(0,0,0)});
        }
    }
    if (nodes.empty()) return true;
    auto& output = scratch.output;
    auto& anchorReactions = scratch.anchorReactions;
    auto& contactReactions = scratch.contactReactions;
    output.resize(nodes.size());
    anchorReactions.assign(anchors.size(), MmsPhysicsSoftReactionV1{});
    contactReactions.assign(contacts.size(), MmsPhysicsSoftReactionV1{});
    for (auto& node : output)
        std::fill_n(node.position, 3, std::numeric_limits<float>::quiet_NaN());
    static auto softQueryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
        if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
        if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
        if (outStruct) {
            if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
            MmsHeader header{};
            std::memcpy(&header, outStruct, sizeof(header));
            if (header.size != outSize) return MMS_E_ARGUMENT;
            if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
        }
        return MMS_E_UNSUPPORTED;
    };
    const MmsPhysicsSoftStepV1 step{{sizeof(MmsPhysicsSoftStepV1),1,0}, uint32_t(nodes.size()),
        uint32_t(links.size()), uint32_t(faces.size()), uint32_t(anchors.size()), uint32_t(contacts.size()),
        iterations, dt, nodes.data(), links.data(), faces.data(), anchors.data(), contacts.data(), output.data(),
        anchorReactions.data(), contactReactions.data(),
        topologyGeneration, nullptr, softQueryData};
    if (!(world ? world->StepSoft(step) : physics_solver::StepStatelessSoft(step))) return false;
    for (std::size_t i = 0; i < output.size(); ++i)
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(output[i].position[axis]) ||
                (!nodes[i].inverseMass && output[i].position[axis] != nodes[i].predicted[axis])) return false;
    const auto finiteReactions = [](const auto& reactions) {
        return std::all_of(reactions.begin(), reactions.end(), [](const auto& reaction) {
            const auto& p = reaction.impulse;
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        });
    };
    if (!finiteReactions(anchorReactions) || !finiteReactions(contactReactions)) return false;
    for (std::size_t i = 0; i < output.size(); ++i) {
        const auto& p = output[i].position;
        sources[i]->m_x = btVector3(p[0],p[1],p[2]);
    }
    for (int i = 0; i < bodies.size(); ++i) {
        auto& body = *bodies[i];
        const float velocityScale = body.m_sst.isdt * (1 - body.m_cfg.kDP);
        for (int j = 0; j < body.m_nodes.size(); ++j) {
            auto& node = body.m_nodes[j];
            node.m_v = node.m_im > 0 ? (node.m_x - node.m_q) * velocityScale : btVector3(0,0,0);
        }
    }
    const auto applyReactions = [](const auto& targets, const auto& reactions) {
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const auto& target = targets[i];
            if (!target.body || target.body->isStaticOrKinematicObject()) continue;
            const auto& p = reactions[i].impulse;
            const btVector3 impulse(p[0],p[1],p[2]);
            if (impulse.length2() > 0) {
                target.body->activate();
                target.body->applyImpulse(impulse, target.relative);
            }
        }
    };
    applyReactions(anchorTargets, anchorReactions);
    applyReactions(contactTargets, contactReactions);
    for (int i = 0; i < bodies.size(); ++i) ApplyPinnedNodeReactions(*bodies[i]);
    return true;
}

// Ask Bullet for vertex contacts even for PMX bodies authored in cluster mode.
// Cluster impulses are part of the built-in solvers and must not move PPF nodes.
class SoftContactMode {
public:
    SoftContactMode(btAlignedObjectArray<btSoftBody*>& bodies, bool active) : bodies_(bodies) {
        if (!active) return;
        saved_.reserve(bodies.size());
        for (int i = 0; i < bodies.size(); ++i) {
            auto& body = *bodies[i];
            saved_.push_back(body.m_cfg.collisions);
            body.m_cfg.collisions = btSoftBody::fCollision::SDF_RS | btSoftBody::fCollision::VF_SS;
            if (body.m_faces.size() && body.m_fdbvt.empty() && !body.m_bUpdateRtCst)
                body.initializeFaceTree();
        }
    }
    ~SoftContactMode() {
        for (std::size_t i = 0; i < saved_.size(); ++i) bodies_[int(i)]->m_cfg.collisions = saved_[i];
    }
private:
    btAlignedObjectArray<btSoftBody*>& bodies_;
    std::vector<int> saved_;
};
}

void DynamicsWorld::internalSingleStepSimulation(btScalar dt) {
    if (beforeStep) beforeStep(*this);
    auto& soft = getSoftBodyArray();
    const bool compensate = softStepRatio_ != 1.0;
    if (compensate) {
        savedDamping_.resize(soft.size());
        for (int i = 0; i < soft.size(); ++i) {
            savedDamping_[i] = soft[i]->m_cfg.kDP;
            soft[i]->m_cfg.kDP = bake::PerStepFraction(soft[i]->m_cfg.kDP, softStepRatio_);
        }
    }
    struct RestoreDamping {
        btAlignedObjectArray<btSoftBody*>& bodies;
        const std::vector<btScalar>& damping;
        bool active;
        ~RestoreDamping() { if (active) for (int i = 0; i < bodies.size(); ++i) bodies[i]->m_cfg.kDP = damping[i]; }
    } restore{soft, savedDamping_, compensate};
    const auto hybridResult = embeddedSolverOnly_
        ? physics_backend::StepResult::NotHandled
        : physics_backend::RunHybridStep(*this, dt, stepTiming_, engineOverride_, [&] {
              btDiscreteDynamicsWorld::internalSingleStepSimulation(dt);
          });
    const bool externalRigid = hybridResult == physics_backend::StepResult::HandledAll;
    const bool partialHybrid = hybridResult == physics_backend::StepResult::HandledPartialHybrid;
    std::shared_ptr<physics_solver::World> softWorld;
    if (externalRigid && soft.size()) {
        const auto session = physics_backend::sessions.find(this);
        if (session != physics_backend::sessions.end() && session->second->external &&
            session->second->external->HasSoftStep()) softWorld = session->second->external;
    }
    const bool externalSoft = !embeddedSolverOnly_ && soft.size() &&
        (softWorld || physics_solver::HasStatelessSoftSolver());
    SoftContactMode contactMode(soft, externalSoft);
    if (externalRigid) {
        for (int i = 0; i < soft.size(); ++i) soft[i]->predictMotion(dt);
        // The external rigid solver already performed rigid-body collision
        // detection. Only run Bullet 2.75 collision detection when soft bodies,
        // actions, or tick callbacks require host-side contact manifolds.
        if (soft.size() || HasActions() || m_internalTickCallback)
            performDiscreteCollisionDetection();
        updateActions(dt);
        updateActivationState(dt);
        if (m_internalTickCallback) (*m_internalTickCallback)(this,dt);
    }
    if (!externalRigid && !partialHybrid && !soft.size()) {
        DynamicsWorldBase::internalSingleStepSimulation(dt);
        return;
    }
    if (!externalRigid && !partialHybrid) btDiscreteDynamicsWorld::internalSingleStepSimulation(dt);
    if (partialHybrid && !soft.size()) return;
    AddSoftGroundContacts(soft);
    if (!externalSoft) AddMixedSoftContacts(*this);
    for (int i = 0; i < soft.size(); ++i) RepairVertexContacts(*soft[i]);
    if (externalSoft && StepDeformable(soft, dt, softWorld.get(), TopologyGeneration())) {
        updateSoftBodies();
        return;
    }
    if (externalSoft) {
        if (softWorld) softWorld->Reset();
        runtime_log::Trace("PHYSICS external soft solver rejected a step, using native constraints");
    }
    // Physics is CPU-only: soft bodies always use Bullet's own constraint
    // solver.  No device backend is dispatched from this path.
    if (soft.size()) btSoftBody::solveClusters(soft);
    for (int i = 0; i < soft.size(); ++i) soft[i]->solveConstraints();
    for (int i = 0; i < soft.size(); ++i) soft[i]->defaultCollisionHandler(soft[i]);
    updateSoftBodies();
}
}
#endif

namespace mikumikustudio::physics_backend {
void Select(Engine engine) {
#if !MMD_ORIGINAL_PROFILE
    physics_solver::SelectBuiltIn();
#endif
    selected=engine;
    runtime_log::Trace("PHYSICS selected=Bullet 2.75 CPU");
}
Engine Selected() { return selected; }
const wchar_t* Name() { return L"Bullet 2.75"; }
void SetModelSolver(std::int32_t modelSlot, std::uint64_t solver) {
#if !MMD_ORIGINAL_PROFILE
    if (modelSlot < 0) return;
    if (solver == kModelSolverFollowGlobal) {
        modelSolverOverrides.erase(modelSlot);
    } else {
        modelSolverOverrides[modelSlot] = solver;
    }
    hybridSessions.clear();
    for (auto& [w, sess] : sessions) {
        (void)w;
        if (sess) sess->Reset();
    }
#else
    (void)modelSlot;
    (void)solver;
#endif
}
std::uint64_t GetModelSolver(std::int32_t modelSlot) {
#if !MMD_ORIGINAL_PROFILE
    const auto it = modelSolverOverrides.find(modelSlot);
    return it != modelSolverOverrides.end() ? it->second : kModelSolverFollowGlobal;
#else
    (void)modelSlot;
    return kModelSolverFollowGlobal;
#endif
}
void ClearModelSolvers() {
#if !MMD_ORIGINAL_PROFILE
    modelSolverOverrides.clear();
    hybridSessions.clear();
    for (auto& [w, sess] : sessions) {
        (void)w;
        if (sess) sess->Reset();
    }
#endif
}
bool HasHybridAssignments() {
#if !MMD_ORIGINAL_PROFILE
    return !modelSolverOverrides.empty();
#else
    return false;
#endif
}
bool Step(btDiscreteDynamicsWorld& world,float seconds,const StepTiming& timing,
          const EngineOverride& engineOverride) {
#if MMD_ORIGINAL_PROFILE
    (void)world;
    (void)seconds;
    (void)timing;
    (void)engineOverride;
    return false;
#else
    if (physics_solver::Busy() || !std::isfinite(seconds) || seconds <= 0.f) return false;
    const bool overridden = engineOverride.active;
    const auto provider = overridden
        ? static_cast<MmsHandle>(engineOverride.solver)
        : physics_solver::Active();
    if (!provider) return false;
    // Offline-bake-only solvers are skipped during real-time viewport physics
    // so live playback stays on built-in Bullet 2.75 with zero overhead.
    if (!overridden && physics_solver::OfflineBakeOnly(provider)) return false;
    auto& session=sessions[&world];
    if (!session) session=std::make_unique<Session>();
    return session->Step(world, seconds, timing, provider,
                         overridden, engineOverride.skipPersistedSettings);
#endif
}
bool Step(btDiscreteDynamicsWorld& world,float seconds,const StepTiming& timing) {
    return Step(world, seconds, timing, EngineOverride{});
}
bool Step(btDiscreteDynamicsWorld& world,float seconds) {
    return Step(world, seconds, StepTiming{});
}
bool PrepareWorld(btDiscreteDynamicsWorld& world) {
#if MMD_ORIGINAL_PROFILE
    (void)world;
    return false;
#else
    if (physics_solver::Busy()) return false;
    const auto provider = physics_solver::Active();
    if (!provider) return false;
    auto& session = sessions[&world];
    if (!session) session = std::make_unique<Session>();
    return session->Prepare(world, provider);
#endif
}
void Release(btDiscreteDynamicsWorld& world) {
#if !MMD_ORIGINAL_PROFILE
    // Remove the map entry before its solver's destroy callback can release
    // another native world.
    const auto retired = sessions.extract(&world);
    const auto retiredHybrid = hybridSessions.extract(&world);
#else
    (void)world;
#endif
}

#if !MMD_ORIGINAL_PROFILE
MmsResult CaptureRigidWorld(const btDiscreteDynamicsWorld& world,
    std::vector<MmsPhysicsBodyV1>& bodies, std::vector<MmsPhysicsStateV1>& states,
    std::vector<MmsPhysicsJointV1>& joints, std::vector<const btRigidBody*>& native,
    uint32_t maxBodies, uint32_t maxJoints) {
    if (static_cast<uint32_t>(world.getNumCollisionObjects()) > maxBodies ||
        static_cast<uint32_t>(world.getNumConstraints()) > maxJoints) return MMS_E_MEMORY;
    Session capture;
    if (!capture.Gather(world, bodies, joints) || capture.hasSoftBodies) return MMS_E_UNSUPPORTED;
    for (const auto* body : capture.native)
        if (body->getActivationState() == DISABLE_SIMULATION) return MMS_E_UNSUPPORTED;
    native.assign(capture.native.begin(), capture.native.end());
    states = std::move(capture.input);
    // Live forces may already include this frame's gravity. Independent
    // ticks use the supplied domain gravity and per-step forces.
    for (auto& state : states) {
        std::fill_n(state.force, 3, 0.f);
        std::fill_n(state.torque, 3, 0.f);
    }
    return MMS_OK;
}
#endif
}
