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
#include "BulletCollision/CollisionDispatch/btSimulationIslandManager.h"
#include "LinearMath/btStackAlloc.h"
#include "BulletCollision/CollisionDispatch/btConvexPlaneCollisionAlgorithm.h"
#include "BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h"
#include "../app/playback_step_audit.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "playback_constraint.hpp"
#include "physics_parallel_pool.hpp"
#include "tuned_constraint_solver.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <memory_resource>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#endif

namespace mikumikustudio::physics_backend {
namespace {
Engine selected=Engine::Bullet275;
#if !MMD_ORIGINAL_PROFILE

struct OwnedBody {
    btRigidBody* body;
    MmsHandle solver;
};

MmsHandle BodyOwner(const std::vector<OwnedBody>& owners, std::size_t index, const btRigidBody* body) {
    if (index < owners.size() && owners[index].body == body) return owners[index].solver;
    // A callback can change topology during a hybrid step and move native indices.
    for (const auto& entry : owners) if (entry.body == body) return entry.solver;
    return 0;
}

void Copy(float* out,const btVector3& value) {
    for (int axis=0;axis<3;++axis) out[axis]=value[axis];
}
void ReadRigidState(btRigidBody& rigid, std::uint64_t id, MmsPhysicsStateV1& state) {
    state.id = id;
    rigid.getWorldTransform().getOpenGLMatrix(state.world);
    Copy(state.linearVelocity, rigid.getLinearVelocity());
    Copy(state.angularVelocity, rigid.getAngularVelocity());
    Copy(state.force, rigid.getTotalForce());
    Copy(state.torque, rigid.getTotalTorque());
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
        unsigned bodyA = 0, bodyB = 0;
        std::uint8_t disableLinkedCollision = 0;
    };
    MmsHandle provider = 0;
    // Set once the persisted engine settings were offered to this provider.
    MmsHandle settingsApplied = 0;
    std::shared_ptr<physics_solver::World> external;
    std::vector<btRigidBody*> native, boundNative;
    std::vector<btSoftBody*> boundSoft;
    std::vector<MmsPhysicsBodyV1> bodies, scratchDescriptors;
    std::vector<MmsPhysicsJointV1> joints, scratchConstraints;
    std::unordered_map<const btRigidBody*, unsigned> bodyIndices;
    std::vector<CachedConstraint> cachedConstraints;
    std::vector<unsigned> passiveJointEnds;
    std::vector<MmsPhysicsStateV1> input,output;
    std::vector<std::uint32_t> dynamicIndices;
    bool supportsIncrementalSync = false;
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
    void SyncSoftBatch(const btAlignedObjectArray<btSoftBody*>* batch) {
        // Routing can replace a solver's ordered node set without changing
        // Bullet topology or any rigid descriptor. Retire private history
        // before the next rigid step, including when the last cloth leaves.
        const auto count = batch ? static_cast<std::size_t>(batch->size()) : 0;
        if (boundSoft.size() == count &&
            (!count || std::equal(boundSoft.begin(), boundSoft.end(), &(*batch)[0]))) return;
        Reset();
        boundSoft.clear();
        if (count) boundSoft.assign(&(*batch)[0], &(*batch)[0] + count);
    }
    bool Gather(const btDiscreteDynamicsWorld& world,std::vector<MmsPhysicsBodyV1>& descriptors,
                std::vector<MmsPhysicsJointV1>& constraints,
                const std::vector<OwnedBody>* bodySolvers = nullptr,
                MmsHandle targetSolver = 0, bool readStates = true) {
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
                if (BodyOwner(*bodySolvers, native.size(), rigid) != targetSolver)
                    body.motion = MMS_PHYSICS_MOTION_KINEMATIC;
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
                    cached.bodyA >= native.size() || cached.bodyB >= native.size() ||
                    &cached.raw->getRigidBodyA() != native[cached.bodyA] ||
                    &cached.raw->getRigidBodyB() != native[cached.bodyB]) {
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
                auto& bodyA = const_cast<btRigidBody&>(raw->getRigidBodyA());
                auto& bodyB = const_cast<btRigidBody&>(raw->getRigidBodyB());
                const auto index = [&](const btRigidBody& body) {
                    const auto found = bodyIndices.find(&body);
                    // A one-body constraint uses Bullet's private fixed body.
                    return found != bodyIndices.end() ? found->second : static_cast<unsigned>(native.size());
                };
                const std::uint8_t disableLinked = bodyA.checkCollideWith(&bodyB) ? 0u : 1u;
                cachedConstraints.push_back({raw, index(bodyA), index(bodyB), disableLinked});
            }
            constraintsValid = true;
        }
        passiveJointEnds.clear();
        for (const auto& entry : cachedConstraints) {
            // Only joints that can write this solver's dynamic bodies require
            // support. A two-way joint between dynamic owners must stay in one
            // solver, so both affected owners fall back to Bullet together.
            // A snapshot has no target solver and must retain every joint.
            if (targetSolver) {
                const auto owns = [&](unsigned i) {
                    return i < descriptors.size() && descriptors[i].motion == MMS_PHYSICS_MOTION_DYNAMIC;
                };
                const bool ownsA = owns(entry.bodyA), ownsB = owns(entry.bodyB);
                if (!ownsA && !ownsB) continue;
                if (bodySolvers && ownsA != ownsB) {
                    const auto other = ownsA ? entry.bodyB : entry.bodyA;
                    if (other >= native.size() || Motion(*native[other]) == MMS_PHYSICS_MOTION_DYNAMIC)
                        return false;
                    passiveJointEnds.push_back(other);
                }
            }
            if (entry.bodyA >= native.size() || entry.bodyB >= native.size()) return false;
            const auto* joint = dynamic_cast<const PlaybackSpringConstraint*>(entry.raw);
            if (!joint) return false;
            if (entry.bodyA == entry.bodyB) continue;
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
        output.resize(native.size());
        if (readStates) {
            input.resize(native.size());
            for (std::size_t i = 0; i < native.size(); ++i)
                ReadRigidState(*native[i], descriptors[i].id, input[i]);
        }
        return true;
    }
    template<class T> static bool Same(const std::vector<T>& a,const std::vector<T>& b) {
        return a.size()==b.size()&&(a.empty()||std::memcmp(a.data(),b.data(),a.size()*sizeof(T))==0);
    }
    static bool ValidateDynamicState(const MmsPhysicsStateV1& state, std::uint64_t expectedId) noexcept {
        if (state.id != expectedId) return false;
        for (const auto value : state.linearVelocity) if (!std::isfinite(value)) return false;
        for (const auto value : state.angularVelocity) if (!std::isfinite(value)) return false;
        if (std::abs(state.world[3]) > 1e-4f ||
            std::abs(state.world[7]) > 1e-4f || std::abs(state.world[11]) > 1e-4f ||
            std::abs(state.world[15] - 1.f) > 1e-4f) return false;
        for (const auto value : state.world) if (!std::isfinite(value)) return false;
        const btVector3 x(state.world[0], state.world[1], state.world[2]);
        const btVector3 y(state.world[4], state.world[5], state.world[6]);
        const btVector3 z(state.world[8], state.world[9], state.world[10]);
        constexpr float tolerance = .002f;
        if (std::abs(x.length2() - 1.f) > tolerance || std::abs(y.length2() - 1.f) > tolerance ||
            std::abs(z.length2() - 1.f) > tolerance || std::abs(x.dot(y)) > tolerance ||
            std::abs(y.dot(z)) > tolerance || std::abs(z.dot(x)) > tolerance ||
            x.cross(y).dot(z) < 0.f) return false;
        return true;
    }
    bool ValidateOutput(const std::vector<MmsPhysicsStateV1>& states) const {
        if (supportsIncrementalSync) {
            for (std::size_t k = 0; k < dynamicIndices.size(); ++k) {
                const std::uint32_t idx = dynamicIndices[k];
                if (!ValidateDynamicState(output[idx], states[idx].id)) return false;
            }
            return true;
        }
        for (std::size_t i = 0; i < output.size(); ++i) {
            const auto& state = output[i];
            if (state.id != states[i].id) return false;
            if (bodies[i].motion != MMS_PHYSICS_MOTION_DYNAMIC) {
                // Fast path: solver echoed host input pose unchanged (already finite & orthonormal).
                if (std::memcmp(states[i].world, state.world, sizeof(state.world)) == 0) {
                    for (const auto value : state.linearVelocity) if (!std::isfinite(value)) return false;
                    for (const auto value : state.angularVelocity) if (!std::isfinite(value)) return false;
                    continue;
                }
                if (!KeepsHostPose(states[i], state)) return false;
                for (const auto value : state.linearVelocity) if (!std::isfinite(value)) return false;
                for (const auto value : state.angularVelocity) if (!std::isfinite(value)) return false;
                continue;
            }
            if (!ValidateDynamicState(state, states[i].id)) return false;
        }
        return true;
    }
    bool EnsureExternal(bool allowInactive, bool skipPersistedSettings,
                        const std::vector<MmsPhysicsStateV1>& states) {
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
            BuildBodyHulls(bodies, states, native, fallbackHulls, hullEntries, keepAlive);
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
            bodies.data(), states.data(), joints.data(),
            meshHulls ? static_cast<std::uint32_t>(hullEntries.size()) : 0u,
            (meshHulls && !hullEntries.empty()) ? hullEntries.data() : nullptr,
            nullptr, queryData};
        external = physics_solver::Create(provider, scene, required, allowInactive);
        return bool(external);
    }
    bool FillInput(const std::vector<OwnedBody>* bodySolvers, MmsHandle targetSolver, bool readStates) {
        constexpr int nativeCallbacks = btCollisionObject::CF_NO_CONTACT_RESPONSE |
                                        btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK;
        if (readStates) input.resize(native.size());
        output.resize(native.size());
        // A kinematic joint end can become a foreign dynamic body without
        // changing its proxy motion or the world's topology generation.
        for (const auto i : passiveJointEnds)
            if (Motion(*native[i]) == MMS_PHYSICS_MOTION_DYNAMIC) return false;
        for (std::size_t i = 0; i < native.size(); ++i) {
            auto& rigid = *native[i];
            unsigned expectedMotion = Motion(rigid);
            if (bodySolvers && expectedMotion == MMS_PHYSICS_MOTION_DYNAMIC) {
                if (BodyOwner(*bodySolvers, i, &rigid) != targetSolver)
                    expectedMotion = MMS_PHYSICS_MOTION_KINEMATIC;
            }
            if (!rigid.getBroadphaseHandle() || (rigid.getCollisionFlags() & nativeCallbacks) ||
                expectedMotion != bodies[i].motion)
                return false;
            if (readStates) ReadRigidState(rigid, bodies[i].id, input[i]);
        }
        return true;
    }
    bool SyncTopology(const btDiscreteDynamicsWorld& world, MmsHandle selectedProvider,
                      const std::vector<OwnedBody>* bodySolvers = nullptr, bool readStates = true) {
        if (!selectedProvider) return false;
        if (const auto* dynamicWorld = dynamic_cast<const DynamicsWorld*>(&world)) {
            const auto gen = dynamicWorld->TopologyGeneration();
            const int expectedObjects = static_cast<int>(boundNative.size()) +
                dynamicWorld->getSoftBodyArray().size();
            if (topologySynced && provider == selectedProvider && external && external->Available() &&
                topologyGeneration == gen &&
                world.getCollisionObjectArray().size() == expectedObjects &&
                world.getNumConstraints() == static_cast<int>(cachedConstraints.size()) &&
                FillInput(bodySolvers, selectedProvider, readStates)) {
                return true;
            }
        }
        if (!Gather(world, scratchDescriptors, scratchConstraints, bodySolvers, selectedProvider, readStates)) {
            Reset();
            return false;
        }
        if (provider != selectedProvider) {
            Reset();
            provider = selectedProvider;
            supportsIncrementalSync = physics_solver::SupportsIncrementalSync(provider);
            warnedExternal = false;
        }
        if (native != boundNative || !Same(scratchDescriptors, bodies) || !Same(scratchConstraints, joints)) {
            Reset();
            boundNative = native;
            bodies.swap(scratchDescriptors);
            joints.swap(scratchConstraints);
            dynamicIndices.clear();
            for (std::uint32_t i = 0; i < bodies.size(); ++i) {
                if (bodies[i].motion == MMS_PHYSICS_MOTION_DYNAMIC) dynamicIndices.push_back(i);
            }
            supportsIncrementalSync = physics_solver::SupportsIncrementalSync(provider);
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
                return EnsureExternal(false, false, input);
            external.reset();
            return true;
        }
        return EnsureExternal(false, false, input);
    }
    bool StepExternal(std::uint32_t stateCount, std::uint32_t solverIterations,
                      float seconds, float erp, float cfm, const StepTiming& timing,
                      bool allowInactive, bool skipPersistedSettings,
                      const std::vector<MmsPhysicsStateV1>& states) {
        if (!EnsureExternal(allowInactive, skipPersistedSettings, states)) return false;
        if (!stateCount) return true;
        if (supportsIncrementalSync) {
            for (const auto index : dynamicIndices) output[index].id = 0;
        } else {
            for (auto& entry : output) entry.id = 0;
        }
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
            solverIterations, seconds, erp, cfm,
            supportsIncrementalSync ? MMS_PHYSICS_OUTPUT_DYNAMIC_INDEXED : MMS_PHYSICS_OUTPUT_FULL,
            states.data(), output.data(),
            timing.timelineSpeed, timing.stepRateHz, timing.referenceRateHz, timing.frameBudgetSeconds,
            nullptr, stepQueryData};
        if (external->Step(request) && ValidateOutput(states)) return true;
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
                StepExternal(0, 0, seconds, 0.f, 0.f, timing, allowInactive, skipPersistedSettings, input);
            else external.reset();
            return true;
        }
        const auto stateCount = static_cast<std::uint32_t>(native.size());
        const auto solverIterations = static_cast<std::uint32_t>(world.getSolverInfo().m_numIterations);
        const float erp = world.getSolverInfo().m_erp;
        const float cfm = world.getSolverInfo().m_globalCfm;
        if (!StepExternal(stateCount, solverIterations, seconds, erp, cfm, timing,
                          allowInactive, skipPersistedSettings, input)) {
            return false;
        }
        for (std::size_t k = 0; k < dynamicIndices.size(); ++k) {
            const std::uint32_t idx = dynamicIndices[k];
            auto& rigid = *native[idx];
            const auto& state = output[idx];
            rigid.setLinearVelocity(btVector3(state.linearVelocity[0], state.linearVelocity[1], state.linearVelocity[2]));
            rigid.setAngularVelocity(btVector3(state.angularVelocity[0], state.angularVelocity[1], state.angularVelocity[2]));
            btTransform transform;
            transform.setFromOpenGLMatrix(state.world);
            rigid.setCenterOfMassTransform(transform);
        }
        return true;
    }
    struct PendingWrite {
        btRigidBody* rigid = nullptr;
        MmsPhysicsStateV1 state{};
    };
    bool StepFiltered(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
                      MmsHandle selectedProvider,
                      const std::vector<OwnedBody>& bodySolvers,
                      const std::vector<MmsPhysicsStateV1>* frameStates,
                      bool skipPersistedSettings,
                      std::vector<PendingWrite>& pendingWrites) {
        if (!SyncTopology(world, selectedProvider, &bodySolvers, !frameStates)) return false;
        const auto& states = frameStates ? *frameStates : input;
        if (states.size() != native.size()) return false;
        const auto stateCount = static_cast<std::uint32_t>(native.size());
        const auto solverIterations = static_cast<std::uint32_t>(world.getSolverInfo().m_numIterations);
        const float erp = world.getSolverInfo().m_erp;
        const float cfm = world.getSolverInfo().m_globalCfm;
        if (!StepExternal(stateCount, solverIterations, seconds, erp, cfm, timing,
                          true, skipPersistedSettings, states)) {
            return false;
        }
        for (std::size_t k = 0; k < dynamicIndices.size(); ++k) {
            const std::uint32_t idx = dynamicIndices[k];
            pendingWrites.push_back({native[idx], output[idx]});
        }
        return true;
    }
};
std::unordered_map<btDiscreteDynamicsWorld*,std::unique_ptr<Session>> sessions;
bool StepSingle(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
                const EngineOverride& engineOverride, std::shared_ptr<physics_solver::World>* soft) {
    const bool overridden = engineOverride.active;
    const auto provider = overridden
        ? static_cast<MmsHandle>(engineOverride.solver)
        : physics_solver::Active();
    if (!provider || (!overridden && physics_solver::OfflineBakeOnly(provider))) return false;
    auto& session = sessions[&world];
    if (!session) session = std::make_unique<Session>();
    const bool accepted = session->Step(world, seconds, timing, provider,
                                        overridden, engineOverride.skipPersistedSettings);
    if (accepted && soft && session->external && session->external->HasSoftStep())
        *soft = session->external;
    return accepted;
}
class HybridPoolUpstream final : public std::pmr::memory_resource {
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        // The host disables aligned new. Pool chunks can require alignment
        // larger than their node type, so provide it without changing that ABI.
        alignment = std::max(alignment, alignof(void*));
        const auto overhead = alignment - 1 + sizeof(void*);
        if (bytes > std::numeric_limits<std::size_t>::max() - overhead) throw std::bad_alloc();
        void* allocation = ::operator new(bytes + overhead);
        void* aligned = static_cast<char*>(allocation) + sizeof(void*);
        auto space = bytes + alignment - 1;
        std::align(alignment, bytes, aligned, space);
        static_cast<void**>(aligned)[-1] = allocation;
        return aligned;
    }
    void do_deallocate(void* memory, std::size_t, std::size_t) override {
        ::operator delete(static_cast<void**>(memory)[-1]);
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
};
struct HybridScratch {
    struct SavedBody {
        btRigidBody* body;
        btScalar mass;
        btVector3 localInertia;
        int collisionFlags;
        int activationState;
        btScalar deactivationTime;
    };
    // A binding may change in place without a Bullet topology change.
    // Compare the source in order so duplicate bindings stay first-wins.
    struct Binding {
        const btRigidBody* body;
        std::uint64_t model;
    };
    std::vector<Binding> bindings;
    std::uint64_t topology = 0, routing = 0;
    bool ownersValid = false;
    HybridPoolUpstream upstream;
    std::pmr::unsynchronized_pool_resource nodes{&upstream};
    std::pmr::unordered_map<const btRigidBody*, MmsHandle> bodyToSolver{&nodes};
    std::vector<OwnedBody> bodySolvers;
    std::vector<MmsHandle> externalSolvers;
    std::vector<MmsPhysicsStateV1> frameStates;
    std::vector<Session::PendingWrite> pendingWrites;
    std::vector<SavedBody> savedBodies;
    bool inUse = false;

    void SyncOwners(DynamicsWorld&, MmsHandle);

    void BeginStep() {
        externalSolvers.clear();
        pendingWrites.clear();
        savedBodies.clear();
    }
};
struct HybridWorld {
    std::unordered_map<MmsHandle, std::unique_ptr<Session>> solvers;
    std::shared_ptr<HybridScratch> scratch;
};
std::unordered_map<btDiscreteDynamicsWorld*, HybridWorld> hybridSessions;
std::unordered_map<std::uint64_t, std::uint64_t> modelSolverOverrides;
thread_local const mdl::ModelRecord* const* liveModelRecords = nullptr;
thread_local std::size_t liveModelCount = 0;

MmsHandle ResolveEffectiveSolver(std::uint64_t modelIdentity, MmsHandle globalProvider) noexcept {
    const auto it = modelSolverOverrides.find(modelIdentity);
    if (it == modelSolverOverrides.end() || it->second == kModelSolverFollowGlobal)
        return globalProvider;
    if (it->second == kModelSolverBuiltin)
        return 0;
    const auto candidate = static_cast<MmsHandle>(it->second);
    if (!physics_solver::IsRegistered(candidate) || physics_solver::OfflineBakeOnly(candidate))
        return 0;
    return candidate;
}

void HybridScratch::SyncOwners(DynamicsWorld& world, MmsHandle globalProvider) {
    const auto generation = world.TopologyGeneration();
    const auto revision = physics_solver::RoutingRevision();
    if (topology != generation || routing != revision) ownersValid = false;

    std::size_t count = 0;
    const auto visit = [&](const btRigidBody* body, std::uint64_t identity) {
        if (!body) return;
        if (count == bindings.size()) {
            ownersValid = false;
            bindings.push_back({body, identity});
        } else if (bindings[count].body != body || bindings[count].model != identity) {
            ownersValid = false;
            bindings[count] = {body, identity};
        }
        ++count;
    };
    if (liveModelRecords && liveModelCount) {
        for (std::size_t slot = 0; slot < liveModelCount; ++slot) {
            const auto* rec = liveModelRecords[slot];
            if (!rec || !rec->rigidCount || !rec->rigidTable) continue;
            const auto identity = mdl::KeyPoolIdentity(rec->displayKeys);
            for (std::uint32_t r = 0; r < rec->rigidCount; ++r)
                visit(static_cast<const btRigidBody*>(rec->rigidTable[r].body), identity);
        }
    } else {
        for (const auto& model : mesh_hull_source::Published()) {
            if (!model.rigids) continue;
            for (std::uint32_t r = 0; r < model.rigidCount; ++r)
                visit(model.rigids[r].body, model.modelIdentity);
        }
    }
    if (ownersValid && count == bindings.size()) return;
    ownersValid = false;
    bindings.resize(count);
    bodyToSolver.clear();
    MmsHandle owner = globalProvider;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& binding = bindings[i];
        if (i == 0 || bindings[i - 1].model != binding.model)
            owner = ResolveEffectiveSolver(binding.model, globalProvider);
        bodyToSolver.emplace(binding.body, owner);
    }
    const auto& objects = world.getCollisionObjectArray();
    bodySolvers.clear();
    bodySolvers.reserve(static_cast<std::size_t>(objects.size()));
    for (int i = 0; i < objects.size(); ++i) {
        auto* rigid = btRigidBody::upcast(objects[i]);
        if (!rigid) continue;
        const auto found = bodyToSolver.find(rigid);
        bodySolvers.push_back({rigid, found == bodyToSolver.end() ? globalProvider : found->second});
    }
    topology = generation;
    routing = revision;
    ownersValid = true;
}

struct SoftBatch {
    MmsHandle provider = 0;
    std::shared_ptr<physics_solver::World> world;
    btAlignedObjectArray<btSoftBody*> bodies;
};
struct SoftDispatch {
    std::shared_ptr<physics_solver::World> single;
    std::vector<SoftBatch> batches;
    std::vector<std::size_t> batchIndices;
    bool stateless = false;

    void Assign(btSoftBody& body, MmsHandle owner) {
        std::size_t index = 0;
        while (index < batches.size() && batches[index].provider != owner) ++index;
        if (index == batches.size()) {
            if (index == 1) batchIndices.resize(batches.front().bodies.size(), 0);
            batches.emplace_back().provider = owner;
        }
        if (batches.size() > 1) batchIndices.push_back(index);
        batches[index].bodies.push_back(&body);
    }
    bool HasExternal() const {
        return single || std::any_of(batches.begin(), batches.end(),
            [](const auto& batch) { return bool(batch.world); });
    }
};

MmsHandle SoftOwner(const btSoftBody& body, const HybridScratch& scratch, MmsHandle globalProvider) {
    // PMX marks the actual model copy. Never dereference a foreign user pointer.
    if (const auto* model = body.getUserPointer()) {
        for (std::size_t i = 0; liveModelRecords && i < liveModelCount; ++i)
            if (liveModelRecords[i] == model)
                return ResolveEffectiveSolver(mdl::KeyPoolIdentity(liveModelRecords[i]->displayKeys), globalProvider);
    }
    // A native, untagged soft body may still be bound to one known owner.
    MmsHandle owner = globalProvider;
    bool found = false;
    for (int i = 0; i < body.m_anchors.size(); ++i) {
        const auto entry = scratch.bodyToSolver.find(body.m_anchors[i].m_body);
        if (entry == scratch.bodyToSolver.end()) continue;
        if (found && owner != entry->second) return 0;
        owner = entry->second;
        found = true;
    }
    return owner;
}

template <class RunBuiltinFn>
StepResult RunHybridStep(DynamicsWorld& world, float seconds, const StepTiming& timing,
                         const EngineOverride& engineOverride, SoftDispatch& soft, RunBuiltinFn&& runBuiltin) {
    if (physics_solver::Busy() || !std::isfinite(seconds) || seconds <= 0.f)
        return StepResult::NotHandled;
    if (engineOverride.active || modelSolverOverrides.empty()) {
        return StepSingle(world, seconds, timing, engineOverride,
                          world.getSoftBodyArray().size() ? &soft.single : nullptr)
            ? StepResult::HandledAll : StepResult::NotHandled;
    }
    MmsHandle globalProvider = physics_solver::Active();
    if (globalProvider && physics_solver::OfflineBakeOnly(globalProvider)) globalProvider = 0;

    auto& worldHybrid = hybridSessions[&world];
    if (!worldHybrid.scratch) worldHybrid.scratch = std::make_shared<HybridScratch>();
    // A builtin tick callback can release the world or change assignments.
    // Keep this step's storage alive until writeback and restoration complete.
    auto scratch = worldHybrid.scratch;
    if (scratch->inUse) scratch = std::make_shared<HybridScratch>();
    scratch->inUse = true;
    struct ScratchGuard {
        HybridScratch& scratch;
        ~ScratchGuard() { scratch.inUse = false; }
    } scratchGuard{*scratch};
    scratch->BeginStep();
    scratch->SyncOwners(world, globalProvider);
    const auto& bodySolvers = scratch->bodySolvers;
    auto& externalSolvers = scratch->externalSolvers;
    bool hasBuiltinDynamic = false;
    // Mass and kinematic flags can change without rebinding a body.
    for (const auto& [rigid, owner] : bodySolvers) {
        if (Motion(*rigid) == MMS_PHYSICS_MOTION_DYNAMIC) {
            if (owner == 0) {
                hasBuiltinDynamic = true;
            } else if (std::find(externalSolvers.begin(), externalSolvers.end(), owner) == externalSolvers.end()) {
                externalSolvers.push_back(owner);
            }
        }
    }
    const auto& cloth = world.getSoftBodyArray();
    for (int i = 0; i < cloth.size(); ++i) {
        const auto owner = SoftOwner(*cloth[i], *scratch, globalProvider);
        const auto provider = owner && physics_solver::HasWorldSoftSolver(owner) ? owner : 0;
        soft.Assign(*cloth[i], provider);
        if (provider && std::find(externalSolvers.begin(), externalSolvers.end(), provider) == externalSolvers.end())
            externalSolvers.push_back(provider);
    }
    for (auto it = worldHybrid.solvers.begin(); it != worldHybrid.solvers.end();) {
        if (std::find(externalSolvers.begin(), externalSolvers.end(), it->first) == externalSolvers.end())
            it = worldHybrid.solvers.erase(it);
        else ++it;
    }
    if (externalSolvers.empty()) return StepResult::NotHandled;

    const auto generation = world.TopologyGeneration();
    const bool shareStates = externalSolvers.size() > 1;
    if (shareStates) {
        // External solvers finish before host writeback. All see the same frame,
        // including forces on dynamic bodies owned by another solver.
        auto& states = scratch->frameStates;
        states.resize(bodySolvers.size());
        for (std::size_t i = 0; i < bodySolvers.size(); ++i)
            ReadRigidState(*bodySolvers[i].body, i + 1, states[i]);
    }
    auto& pendingWrites = scratch->pendingWrites;
    for (const MmsHandle solver : externalSolvers) {
        auto& sub = worldHybrid.solvers[solver];
        if (!sub) sub = std::make_unique<Session>();
        const auto batch = std::find_if(soft.batches.begin(), soft.batches.end(),
            [solver](const auto& entry) { return entry.provider == solver; });
        sub->SyncSoftBatch(batch == soft.batches.end() ? nullptr : &batch->bodies);
        const auto* states = shareStates && world.TopologyGeneration() == generation
            ? &scratch->frameStates : nullptr;
        if (!sub->StepFiltered(world, seconds, timing, solver, bodySolvers, states,
                               engineOverride.skipPersistedSettings, pendingWrites)) {
            hasBuiltinDynamic = true;
        } else if (batch != soft.batches.end()) batch->world = sub->external;
    }
    if (soft.batches.size() == 1) soft.single = soft.batches.front().world;
    if (pendingWrites.empty())
        return !hasBuiltinDynamic && soft.HasExternal() ? StepResult::HandledAll : StepResult::NotHandled;

    if (hasBuiltinDynamic) {
        auto& savedBodies = scratch->savedBodies;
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
            const std::vector<HybridScratch::SavedBody>& bodies;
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

// The contact ABI indexes both sides of a soft/soft contact in one batch.
// Keep all touching owners together in Bullet if the pair spans two worlds.
void KeepCoupledContactsNative(std::vector<physics_backend::SoftBatch>& batches) {
    const auto retire = [](physics_backend::SoftBatch& batch) {
        // This solver will miss a soft step. It must not reuse its private
        // node history when the bodies separate again.
        if (batch.world) batch.world->Reset();
        batch.world.reset();
    };
    const auto faceOwner = [&](const btSoftBody::Face* face) -> physics_backend::SoftBatch* {
        const std::less<const btSoftBody::Face*> less;
        for (auto& batch : batches) {
            for (int i = 0; i < batch.bodies.size(); ++i) {
                const auto& faces = batch.bodies[i]->m_faces;
                if (faces.size() && !less(face, &faces[0]) && less(face, &faces[0] + faces.size()))
                    return &batch;
            }
        }
        return nullptr;
    };
    for (auto& batch : batches) {
        for (int i = 0; i < batch.bodies.size(); ++i) {
            const auto& contacts = batch.bodies[i]->m_scontacts;
            for (int j = 0; j < contacts.size(); ++j) {
                auto* other = faceOwner(contacts[j].m_face);
                if (other == &batch) continue;
                retire(batch);
                if (other) retire(*other);
            }
        }
    }
}

void SolveSoftBodies(btAlignedObjectArray<btSoftBody*>& bodies, btScalar dt,
                     physics_backend::SoftDispatch& dispatch, std::uint64_t generation) {
    const auto accepted = [&](const auto& input, physics_solver::World* world) {
        if (StepDeformable(input, dt, world, generation)) return true;
        if (world) world->Reset();
        runtime_log::Trace("PHYSICS external soft solver rejected a step, using native constraints");
        return false;
    };
    auto* native = &bodies;
    btAlignedObjectArray<btSoftBody*> fallback;
    if (dispatch.batches.size() > 1 && dispatch.HasExternal()) {
        KeepCoupledContactsNative(dispatch.batches);
        for (auto& batch : dispatch.batches) {
            if (batch.world && !accepted(batch.bodies, batch.world.get())) batch.world.reset();
        }
        // Preserve Bullet's original ordering across rejected and native groups.
        if (dispatch.HasExternal()) {
            for (int i = 0; i < bodies.size(); ++i)
                if (!dispatch.batches[dispatch.batchIndices[i]].world) fallback.push_back(bodies[i]);
            native = &fallback;
        }
    } else if (dispatch.single || dispatch.stateless) {
        if (accepted(bodies, dispatch.single.get())) return;
    }
    if (native->size()) btSoftBody::solveClusters(*native);
    for (int i = 0; i < native->size(); ++i) (*native)[i]->solveConstraints();
    for (int i = 0; i < native->size(); ++i) (*native)[i]->defaultCollisionHandler((*native)[i]);
}

// Ask Bullet for vertex contacts only on bodies assigned to external solvers.
class SoftContactMode {
public:
    void Enable(const btAlignedObjectArray<btSoftBody*>& bodies, const physics_backend::SoftDispatch& dispatch) {
        if (dispatch.single || dispatch.stateless) EnableBatch(bodies);
        else for (const auto& batch : dispatch.batches) if (batch.world) EnableBatch(batch.bodies);
    }
    ~SoftContactMode() {
        for (const auto& [body, mode] : saved_) body->m_cfg.collisions = mode;
    }
private:
    void EnableBatch(const btAlignedObjectArray<btSoftBody*>& bodies) {
        saved_.reserve(saved_.size() + bodies.size());
        for (int i = 0; i < bodies.size(); ++i) {
            auto& body = *bodies[i];
            saved_.emplace_back(&body, body.m_cfg.collisions);
            body.m_cfg.collisions = btSoftBody::fCollision::SDF_RS | btSoftBody::fCollision::VF_SS;
            if (body.m_faces.size() && body.m_fdbvt.empty() && !body.m_bUpdateRtCst)
                body.initializeFaceTree();
        }
    }
    std::vector<std::pair<btSoftBody*, int>> saved_;
};

using StepAudit = playback_timing::FixedStepAudit;
using playback_timing::PlaybackWorldScope;

// The host floor has an infinite broadphase box. Even objects far above it
// have a persistent manifold and would repeat Bullet's perturbed queries.
bool AboveFloor(const btCollisionObject& body, const btCollisionObject& floor, btScalar threshold) {
    const auto* plane = static_cast<const btStaticPlaneShape*>(floor.getCollisionShape());
    // Only compare physical components. Bullet leaves some padding lanes unset.
    const auto is = [](const btVector3& v, float x, float y, float z) {
        return v.x() == x && v.y() == y && v.z() == z;
    };
    const auto& base = floor.getWorldTransform();
    const auto& axes = base.getBasis();
    const auto* shape = body.getCollisionShape();
    if (!is(base.getOrigin(), 0, 0, 0) || !is(axes[0], 1, 0, 0) || !is(axes[1], 0, 1, 0) ||
        !is(axes[2], 0, 0, 1) || !is(plane->getPlaneNormal(), 0, 1, 0) || plane->getPlaneConstant() != 0 ||
        !is(shape->getLocalScaling(), 1, 1, 1) || !(threshold >= 0)) return false;

    // Legacy files can supply negative capsule dimensions. Bullet uses a
    // signed half-height in the box but considers both ends for support.
    if (shape->getShapeType() == CAPSULE_SHAPE_PROXYTYPE) {
        const auto& capsule = static_cast<const btCapsuleShape&>(*shape);
        if (!(capsule.getRadius() >= 0 && capsule.getHalfHeight() >= 0 && capsule.getMargin() >= 0))
            return false;
    }

    // The perturbed direction can select any point of the shape. Bound its
    // world Y using the local bounds and the unperturbed transform, just as
    // Bullet 2.75 transforms the selected point. Never trust a sleeping proxy.
    btVector3 low, high;
    shape->getAabb(btTransform::getIdentity(), low, high);
    const auto& transform = body.getWorldTransform();
    const btScalar extent = transform.getBasis()[1].absolute().dot(high.absolute());
    const btScalar height = transform.getOrigin().y();
    return std::isfinite(height) && height > extent * btScalar(1.001) + threshold + btScalar(.001);
}

class GroundCollision final : public btConvexPlaneCollisionAlgorithm {
public:
    using btConvexPlaneCollisionAlgorithm::btConvexPlaneCollisionAlgorithm;

    void processCollision(btCollisionObject* a, btCollisionObject* b,
                          const btDispatcherInfo& info, btManifoldResult* result) override {
        const auto* ground = static_cast<SoftGroundDispatcher*>(m_dispatcher)->Ground();
        const auto* body = a == ground ? b : b == ground ? a : nullptr;
        if (body && ground->getCollisionShape()->getShapeType() == STATIC_PLANE_PROXYTYPE) {
            btPersistentManifold* manifold = nullptr;
            btManifoldArray list;
            list.initializeFromBuffer(&manifold, 0, 1);
            getAllContactManifolds(list);
            if (manifold && !manifold->getNumContacts() &&
                AboveFloor(*body, *ground, manifold->getContactBreakingThreshold())) {
                result->setPersistentManifold(manifold);
                if (auto* audit = PlaybackWorldScope::ForDispatcher(m_dispatcher)) ++audit->groundSkip;
                return;
            }
        }
        btConvexPlaneCollisionAlgorithm::processCollision(a, b, info, result);
    }
};
static_assert(sizeof(GroundCollision) == sizeof(btConvexPlaneCollisionAlgorithm));

struct GroundFactory final : btConvexPlaneCollisionAlgorithm::CreateFunc {
    explicit GroundFactory(bool swapped) { m_swapped = swapped; }
    btCollisionAlgorithm* CreateCollisionAlgorithm(btCollisionAlgorithmConstructionInfo& ci,
                                                   btCollisionObject* a, btCollisionObject* b) override {
        auto* floor = m_swapped ? a : b;
        const auto& shape = *(m_swapped ? b : a)->getCollisionShape();
        if (floor != static_cast<SoftGroundDispatcher*>(ci.m_dispatcher1)->Ground() ||
            typeid(*floor->getCollisionShape()) != typeid(btStaticPlaneShape) ||
            (typeid(shape) != typeid(btSphereShape) && typeid(shape) != typeid(btBoxShape) &&
             typeid(shape) != typeid(btCapsuleShape)))
            return CreateFunc::CreateCollisionAlgorithm(ci, a, b);
        void* storage = ci.m_dispatcher1->allocateCollisionAlgorithm(sizeof(GroundCollision));
        return new(storage) GroundCollision(nullptr, ci, a, b, m_swapped,
                                           m_numPerturbationIterations, m_minimumPointsPerturbationThreshold);
    }
};

class WorldTimer {
    StepAudit* audit_;
    StepAudit::WorldPhase phase_;
    StepAudit::Sample start_;
public:
    WorldTimer(StepAudit* audit, StepAudit::WorldPhase phase) noexcept : audit_(audit), phase_(phase) {
        if (audit_) start_ = StepAudit::Now();
    }
    ~WorldTimer() {
        if (audit_) audit_->Accumulate(audit_->world[phase_], start_, StepAudit::Now());
    }
};

int IslandOf(const btTypedConstraint* joint) noexcept {
    const int tag = joint->getRigidBodyA().getIslandTag();
    return tag >= 0 ? tag : joint->getRigidBodyB().getIslandTag();
}

struct IslandSolver final : btSimulationIslandManager::IslandCallback {
    btAlignedObjectArray<btTypedConstraint*> sorted;
    btContactSolverInfo& info;
    btConstraintSolver& solver;
    btIDebugDraw* draw;
    btStackAlloc* stack;
    btDispatcher* dispatcher;
    StepAudit* audit;
    int cursor = 0;

    struct IslandWork {
        std::vector<btCollisionObject*> bodies;
        std::vector<btPersistentManifold*> contacts;
        btTypedConstraint** first = nullptr;
        int count = 0;
        int islandId = -1;
    };
    std::vector<IslandWork>& deferredIslands;
    bool parallelEligible = false;

    static std::vector<IslandWork>& DeferredScratch() {
        thread_local std::vector<IslandWork> scratch;
        return scratch;
    }

    static bool ParallelIslandsEnabled() noexcept {
        static const bool enabled = [] {
            const char* value = std::getenv("MMS_PARALLEL_PHYSICS_ISLANDS");
            return !value || value[0] != '0';
        }();
        return enabled;
    }

    IslandSolver(const btAlignedObjectArray<btTypedConstraint*>& joints, btContactSolverInfo& settings,
                 btConstraintSolver& target, btIDebugDraw* debug, btStackAlloc* allocator,
                 btDispatcher* dispatch, StepAudit* timing)
        : sorted(joints), info(settings), solver(target), draw(debug), stack(allocator),
          dispatcher(dispatch), audit(timing), deferredIslands(DeferredScratch()) {
        deferredIslands.clear();
        // Keep Bullet 2.75's exact permutation of equal island keys.
        sorted.quickSort([](const btTypedConstraint* a, const btTypedConstraint* b) {
            return IslandOf(a) < IslandOf(b);
        });
        if (audit) audit->constraints += sorted.size();
        parallelEligible = !draw && ParallelIslandsEnabled() &&
            dynamic_cast<TunedConstraintSolver*>(&solver) != nullptr;
    }

    void ProcessIsland(btCollisionObject** bodies, int bodyCount, btPersistentManifold** contacts,
                       int contactCount, int island) override {
        btTypedConstraint** first = nullptr;
        int count = 0;
        if (island < 0) {
            count = sorted.size();
            if (count) first = &sorted[0];
        } else {
            LARGE_INTEGER begin;
            if (audit) QueryPerformanceCounter(&begin);
            // Bullet 2.75 visits active islands in increasing order. Skip
            // static pairs and sleeping islands, then take the matching run.
            const int start = cursor;
            while (cursor < sorted.size()) {
                const int tag = IslandOf(sorted[cursor]);
                if (tag > island) break;
                if (tag == island) ++count;
                ++cursor;
            }
            if (count) first = &sorted[cursor - count];
            if (audit) audit->probes += cursor - start + (cursor < sorted.size());
            if (audit) {
                LARGE_INTEGER end;
                QueryPerformanceCounter(&end);
                audit->lookupTicks += end.QuadPart - begin.QuadPart;
                ++audit->activeIslands;
            }
        }
        if (!count && !contactCount) return;
        if (audit) ++audit->groups;
        if (parallelEligible && island >= 0) {
            IslandWork work;
            work.bodies.assign(bodies, bodies + bodyCount);
            work.contacts.assign(contacts, contacts + contactCount);
            work.first = first;
            work.count = count;
            work.islandId = island;
            deferredIslands.push_back(std::move(work));
            return;
        }
        solver.solveGroup(bodies, bodyCount, contacts, contactCount, first, count, info, draw, stack, dispatcher);
    }

    void FinishDeferred() {
        if (deferredIslands.empty()) return;
        const auto runSerial = [&] {
            for (auto& work : deferredIslands) {
                solver.solveGroup(
                    work.bodies.empty() ? nullptr : work.bodies.data(),
                    static_cast<int>(work.bodies.size()),
                    work.contacts.empty() ? nullptr : work.contacts.data(),
                    static_cast<int>(work.contacts.size()),
                    work.first, work.count, info, draw, stack, dispatcher);
            }
        };
        if (deferredIslands.size() < 2) {
            runSerial();
            return;
        }
        // Guarantee zero body overlap (dynamic, kinematic, or static) across
        // islands: Bullet 2.75's solver writes m_companionId on every body in
        // solveGroup(), including static and kinematic anchors.
        thread_local std::unordered_set<const btCollisionObject*> seenBodies;
        seenBodies.clear();
        bool disjoint = true;
        for (const auto& work : deferredIslands) {
            for (const auto* obj : work.bodies) {
                if (!seenBodies.insert(obj).second) {
                    disjoint = false;
                    break;
                }
            }
            if (!disjoint) break;
        }
        if (!disjoint) {
            runSerial();
            return;
        }
        struct WorkerScratch {
            TunedConstraintSolver solver;
            std::unique_ptr<btStackAlloc> stack = std::make_unique<btStackAlloc>(2 * 1024 * 1024);
        };
        static std::array<WorkerScratch, PhysicsParallelPool::kMaxWorkers> s_workerScratch;
        PhysicsParallelPool::Instance().ParallelFor(
            deferredIslands.size(),
            [&](std::size_t workerIndex, std::size_t idx) {
                auto& ws = s_workerScratch[workerIndex];
                auto& work = deferredIslands[idx];
                btContactSolverInfo localInfo = info;
                ws.solver.solveGroup(
                    work.bodies.empty() ? nullptr : work.bodies.data(),
                    static_cast<int>(work.bodies.size()),
                    work.contacts.empty() ? nullptr : work.contacts.data(),
                    static_cast<int>(work.contacts.size()),
                    work.first, work.count, localInfo, nullptr, ws.stack.get(), dispatcher);
            });
    }
};
}

SoftGroundDispatcher::SoftGroundDispatcher(btCollisionConfiguration* config) : btCollisionDispatcher(config) {
    if (typeid(*config) != typeid(btSoftBodyRigidBodyCollisionConfiguration) &&
        typeid(*config) != typeid(btDefaultCollisionConfiguration)) return;
    static GroundFactory normal(false), reversed(true);
    for (const int shape : {SPHERE_SHAPE_PROXYTYPE, BOX_SHAPE_PROXYTYPE, CAPSULE_SHAPE_PROXYTYPE}) {
        const auto install = [&](int a, int b, GroundFactory& factory) {
            auto* source = config->getCollisionAlgorithmCreateFunc(a, b);
            if (typeid(*source) != typeid(btConvexPlaneCollisionAlgorithm::CreateFunc)) return;
            auto& plane = static_cast<btConvexPlaneCollisionAlgorithm::CreateFunc&>(*source);
            if (plane.m_swapped == factory.m_swapped &&
                plane.m_numPerturbationIterations == factory.m_numPerturbationIterations &&
                plane.m_minimumPointsPerturbationThreshold == factory.m_minimumPointsPerturbationThreshold)
                registerCollisionCreateFunc(a, b, &factory);
        };
        install(shape, STATIC_PLANE_PROXYTYPE, normal);
        install(STATIC_PLANE_PROXYTYPE, shape, reversed);
    }
}

playback_timing::FixedStepAudit* playback_timing::PlaybackWorldScope::ForDispatcher(
    const btDispatcher* dispatcher) noexcept {
    return current_ && current_->world_ && current_->world_->getDispatcher() == dispatcher
        ? &current_->audit_ : nullptr;
}

void DynamicsWorld::performDiscreteCollisionDetection() {
    auto* audit = PlaybackWorldScope::For(this);
    WorldTimer timer(audit, StepAudit::Collision);
    ++stepSerial_;
    if (!audit) {
        btDiscreteDynamicsWorld::performDiscreteCollisionDetection();
        return;
    }
    // Keep the three calls in Bullet 2.75 order. Sweep proxies can already
    // add and remove overlapping pairs while their AABBs are updated.
    auto& info = getDispatchInfo();
    auto start = StepAudit::Now();
    const auto finish = [&](StepAudit::Sample& phase) {
        const auto now = StepAudit::Now();
        audit->Accumulate(phase, start, now);
        start = now;
    };
    updateAabbs();
    finish(audit->aabb);
    m_broadphasePairCache->calculateOverlappingPairs(m_dispatcher1);
    finish(audit->pairs);
    auto* dispatcher = getDispatcher();
    auto* cache = m_broadphasePairCache->getOverlappingPairCache();
    if (dispatcher) dispatcher->dispatchAllCollisionPairs(cache, info, m_dispatcher1);
    finish(audit->dispatch);
    if (!dispatcher) return;
    audit->objects += getNumCollisionObjects();
    audit->candidates += cache->getNumOverlappingPairs();
    const auto& pairs = cache->getOverlappingPairArray();
    for (int i = 0; i < pairs.size(); ++i) {
        const auto& pair = pairs[i];
        if (!pair.m_pProxy0 || !pair.m_pProxy1) continue;
        const auto* a = static_cast<const btCollisionObject*>(pair.m_pProxy0->m_clientObject);
        const auto* b = static_cast<const btCollisionObject*>(pair.m_pProxy1->m_clientObject);
        if (!a || !b) continue;
        const int x = a->getCollisionShape()->getShapeType();
        const int y = b->getCollisionShape()->getShapeType();
        audit->planePairs += x == STATIC_PLANE_PROXYTYPE || y == STATIC_PLANE_PROXYTYPE;
        audit->softPairs += x == SOFTBODY_SHAPE_PROXYTYPE || y == SOFTBODY_SHAPE_PROXYTYPE;
        audit->capsulePairs += x == CAPSULE_SHAPE_PROXYTYPE && y == CAPSULE_SHAPE_PROXYTYPE;
        audit->sphereCapsulePairs += (x == CAPSULE_SHAPE_PROXYTYPE && y == SPHERE_SHAPE_PROXYTYPE) ||
                                     (y == CAPSULE_SHAPE_PROXYTYPE && x == SPHERE_SHAPE_PROXYTYPE);
    }
    // Ordered, address-independent contact signature for deterministic replays.
    const auto mix = [&](unsigned value) {
        audit->contactHash = (audit->contactHash ^ value) * 1099511628211ull;
    };
    const auto vector = [&](const btVector3& v) {
        for (int axis = 0; axis < 3; ++axis) {
            unsigned bits;
            static_assert(sizeof(bits) == sizeof(btScalar));
            std::memcpy(&bits, &v[axis], sizeof(bits));
            mix(bits);
        }
    };
    const int count = dispatcher->getNumManifolds();
    audit->manifolds += count;
    for (int i = 0; i < count; ++i) {
        const auto& manifold = *dispatcher->getManifoldByIndexInternal(i);
        const int points = manifold.getNumContacts();
        audit->points += points;
        audit->emptyManifolds += !points;
        mix(points);
        for (int p = 0; p < points; ++p) {
            const auto& pt = manifold.getContactPoint(p);
            vector(pt.m_positionWorldOnA);
            vector(pt.m_positionWorldOnB);
            vector(pt.m_normalWorldOnB);
            mix(pt.getLifeTime());
        }
    }
    finish(audit->inspection);
}

void DynamicsWorld::calculateSimulationIslands() {
    WorldTimer timer(PlaybackWorldScope::For(this), StepAudit::Islands);
    btDiscreteDynamicsWorld::calculateSimulationIslands();
}

void DynamicsWorld::solveConstraints(btContactSolverInfo& info) {
    auto* audit = PlaybackWorldScope::For(this);
    WorldTimer timer(audit, StepAudit::Solve);
    // PMM bone keys can switch a dynamic body to kinematic without changing
    // its authored mass. Bullet 2.75 splits islands by flags, but its solver
    // uses inverse mass to decide whether an anchor can receive impulses.
    // A shared anchor must stay fixed in every island until the solve ends.
    struct KinematicAnchors {
        struct Entry {
            btRigidBody* body;
            btScalar mass;
            btVector3 inverseInertia;
            int flags;
        };
        std::vector<Entry> saved;
        ~KinematicAnchors() {
            for (const auto& entry : saved) {
                entry.body->setMassProps(entry.mass, btVector3(0,0,0));
                entry.body->setInvInertiaDiagLocal(entry.inverseInertia);
                entry.body->setCollisionFlags(entry.flags);
                entry.body->updateInertiaTensor();
            }
        }
    } anchors;
    for (int i = 0; i < m_nonStaticRigidBodies.size(); ++i) {
        auto* body = m_nonStaticRigidBodies[i];
        if (!body->isKinematicObject() || body->getInvMass() == 0) continue;
        anchors.saved.push_back({body, btScalar(1) / body->getInvMass(),
                                 body->getInvInertiaDiagLocal(), body->getCollisionFlags()});
        body->setMassProps(0, btVector3(0,0,0));
        body->updateInertiaTensor();
    }
    IslandSolver callback(m_constraints, info, *m_constraintSolver, m_debugDrawer, m_stackAlloc, m_dispatcher1, audit);
    m_constraintSolver->prepareSolve(getNumCollisionObjects(), m_dispatcher1->getNumManifolds());
    m_islandManager->buildAndProcessIslands(m_dispatcher1, this, &callback);
    callback.FinishDeferred();
    m_constraintSolver->allSolved(info, m_debugDrawer, m_stackAlloc);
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
    physics_backend::SoftDispatch dispatch;
    dispatch.stateless = !embeddedSolverOnly_ && soft.size() && physics_solver::HasStatelessSoftSolver();
    SoftContactMode contactMode;
    const auto hybridResult = embeddedSolverOnly_
        ? physics_backend::StepResult::NotHandled
        : physics_backend::RunHybridStep(*this, dt, stepTiming_, engineOverride_, dispatch, [&] {
              if (soft.size()) contactMode.Enable(soft, dispatch);
              btDiscreteDynamicsWorld::internalSingleStepSimulation(dt);
          });
    const bool externalRigid = hybridResult == physics_backend::StepResult::HandledAll;
    const bool partialHybrid = hybridResult == physics_backend::StepResult::HandledPartialHybrid;
    auto* audit = PlaybackWorldScope::For(this);
    if (audit) {
        audit->rigidExternal += externalRigid;
        audit->hybrid += partialHybrid;
    }
    if (!embeddedSolverOnly_ && !partialHybrid && soft.size()) contactMode.Enable(soft, dispatch);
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
    {
        WorldTimer timer(audit, StepAudit::SoftContacts);
        AddSoftGroundContacts(soft);
        if (!dispatch.single && !dispatch.stateless) AddMixedSoftContacts(*this);
        for (int i = 0; i < soft.size(); ++i) RepairVertexContacts(*soft[i]);
    }
    WorldTimer timer(audit, StepAudit::SoftSolve);
    if (soft.size()) SolveSoftBodies(soft, dt, dispatch, TopologyGeneration());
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
void SetModelSolver(std::uint64_t modelIdentity, std::uint64_t solver) {
#if !MMD_ORIGINAL_PROFILE
    if (!modelIdentity) return;
    if (solver == kModelSolverFollowGlobal) {
        if (!modelSolverOverrides.erase(modelIdentity)) return;
    } else {
        auto [entry, inserted] = modelSolverOverrides.try_emplace(modelIdentity, solver);
        if (!inserted) {
            if (entry->second == solver) return;
            entry->second = solver;
        }
    }
    hybridSessions.clear();
    for (auto& [w, sess] : sessions) {
        (void)w;
        if (sess) sess->Reset();
    }
#else
    (void)modelIdentity;
    (void)solver;
#endif
}
std::uint64_t GetModelSolver(std::uint64_t modelIdentity) {
#if !MMD_ORIGINAL_PROFILE
    const auto it = modelSolverOverrides.find(modelIdentity);
    return it != modelSolverOverrides.end() ? it->second : kModelSolverFollowGlobal;
#else
    (void)modelIdentity;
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
LiveModelScope::LiveModelScope(const mdl::ModelRecord* const* models, std::size_t count) noexcept {
#if !MMD_ORIGINAL_PROFILE
    prevModels_ = liveModelRecords;
    prevCount_ = liveModelCount;
    liveModelRecords = models;
    liveModelCount = count;
#else
    (void)models;
    (void)count;
#endif
}
LiveModelScope::~LiveModelScope() noexcept {
#if !MMD_ORIGINAL_PROFILE
    liveModelRecords = prevModels_;
    liveModelCount = prevCount_;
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
    return StepSingle(world, seconds, timing, engineOverride, nullptr);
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
