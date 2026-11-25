#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "btBulletDynamicsCommon.h"

#if !MMD_ORIGINAL_PROFILE
#include "bullet3_api.hpp"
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
#if MMD_ORIGINAL_PROFILE
Engine selected=Engine::Bullet275;
#else
Engine selected=Engine::Bullet3;
struct EmbeddedApi {
    Bullet3Api api{};
    bool Ready() {
        if (api.abiVersion) return true;
        MmsBullet3GetApi(&api);
        runtime_log::Trace("PHYSICS Bullet3 CPU embedded version=%u",api.bulletVersion);
        return api.abiVersion==1 && api.bulletVersion>=300 && api.create && api.step && api.destroy && api.lastError;
    }
} module;

void Copy(float* out,const btVector3& value) {
    for (int axis=0;axis<3;++axis) out[axis]=value[axis];
}
unsigned Motion(const btRigidBody& body) {
    if (body.isKinematicObject()) return Bullet3Kinematic;
    return body.getInvMass()>0.f?Bullet3Dynamic:Bullet3Static;
}
bool KeepsHostPose(const Bullet3State& input, const Bullet3State& output) {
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
// Builds the per-body point clouds for a solver that advertised
// MMS_PHYSICS_CAP_MESH_HULLS. The published models and the captured body
// arrays are matched by Bullet body pointer; each point is transformed into
// the body-local space of the scene's initial state.
void BuildBodyHulls(const std::vector<Bullet3Body>& bodies,
                    const std::vector<Bullet3State>& states,
                    const std::vector<btRigidBody*>& native,
                    std::vector<mesh_hull::Hull>& hulls) {
    const auto& published = mesh_hull_source::Published();
    if (published.empty() || native.empty()) return;
    std::unordered_map<const btRigidBody*, std::uint32_t> indices;
    indices.reserve(native.size());
    for (std::uint32_t i = 0; i < native.size(); ++i) indices.emplace(native[i], i);
    std::vector<std::vector<mesh_hull::RigidCandidate>> candidates(published.size());
    std::vector<mesh_hull::ModelInput> models;
    models.reserve(published.size());
    for (std::size_t model = 0; model < published.size(); ++model) {
        const auto& source = published[model];
        auto& list = candidates[model];
        list.reserve(source.rigidCount);
        for (std::uint32_t rigid = 0; rigid < source.rigidCount; ++rigid) {
            const auto& binding = source.rigids[rigid];
            if (!binding.body) continue;
            const auto found = indices.find(binding.body);
            if (found == indices.end()) continue;
            const auto index = found->second;
            if (bodies[index].shape == MMS_PHYSICS_SHAPE_PLANE) continue;
            mesh_hull::RigidCandidate candidate;
            candidate.bodyIndex = index;
            candidate.shape = bodies[index].shape;
            candidate.boneIndex = binding.boneIndex;
            for (int value = 0; value < 16; ++value)
                candidate.initialWorld[value] = states[index].world[value];
            list.push_back(candidate);
        }
        if (list.empty()) continue;
        models.push_back({source.format, source.vertices, source.vertexCount, source.boneCount,
                          list.data(), static_cast<std::uint32_t>(list.size())});
    }
    mesh_hull::BuildHulls(models.data(), models.size(), mesh_hull::Limits{}, hulls);
}
struct Session {
    void* engine=nullptr;
    MmsHandle provider = 0;
    // Set once the persisted engine settings were offered to this provider.
    MmsHandle settingsApplied = 0;
    std::shared_ptr<physics_solver::World> external;
    std::vector<btRigidBody*> native, boundNative;
    std::vector<Bullet3Body> bodies;
    std::vector<Bullet3Joint> joints;
    std::vector<Bullet3JointErp> jointLimits;
    std::vector<Bullet3State> input,output;
    bool warned=false, warnedExternal=false;
    bool hasSoftBodies = false;
    ~Session() { Reset(); }
    void ResetEmbedded() {
        if (engine) module.api.destroy(engine);
        engine=nullptr;
    }
    void Reset() {
        external.reset();
        ResetEmbedded();
    }
    bool Fail(const char* reason) {
        Reset();
        if (!warned) {
            runtime_log::Write("PHYSICS Bullet3 CPU fallback to Bullet 2.75: %s",reason);
            runtime_log::Trace("PHYSICS Bullet3 CPU fallback to Bullet 2.75: %s",reason);
            warned=true;
        }
        return false;
    }
    bool Gather(const btDiscreteDynamicsWorld& world,std::vector<Bullet3Body>& descriptors,
                std::vector<Bullet3Joint>& constraints) {
        native.clear();
        jointLimits.clear();
        hasSoftBodies = false;
        std::unordered_map<const btRigidBody*,unsigned> indices;
        const auto& objects=world.getCollisionObjectArray();
        for (int i=0;i<objects.size();++i) {
            auto* rigid=btRigidBody::upcast(objects[i]);
            if (!rigid) {
                if (objects[i]->getInternalType()==btCollisionObject::CO_SOFT_BODY) {
                    hasSoftBodies = true;
                    continue;
                }
                return false;
            }
            if (!rigid->getBroadphaseHandle()) return false;
            const int nativeCallbacks=btCollisionObject::CF_NO_CONTACT_RESPONSE|
                                      btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK;
            if (rigid->getCollisionFlags()&nativeCallbacks) return false;
            const auto* shape=rigid->getCollisionShape();
            if (!shape) return false;
            Bullet3Body body{};
            body.id = native.size() + 1;
            body.motion=Motion(*rigid);
            body.margin=shape->getMargin();
            switch (shape->getShapeType()) {
            case SPHERE_SHAPE_PROXYTYPE:
                body.shape=Bullet3Sphere;
                body.size[0]=static_cast<const btSphereShape*>(shape)->getRadius();
                break;
            case BOX_SHAPE_PROXYTYPE:
                body.shape=Bullet3Box;
                Copy(body.size,static_cast<const btBoxShape*>(shape)->getHalfExtentsWithMargin());
                break;
            case CAPSULE_SHAPE_PROXYTYPE: {
                const auto* capsule=static_cast<const btCapsuleShape*>(shape);
                if (capsule->getUpAxis()!=1) return false;
                body.shape=Bullet3Capsule;
                body.size[0]=capsule->getRadius();
                body.size[1]=2.f*capsule->getHalfHeight();
                break;
            }
            case STATIC_PLANE_PROXYTYPE: {
                const auto* plane=static_cast<const btStaticPlaneShape*>(shape);
                body.shape=Bullet3Plane;
                Copy(body.plane,plane->getPlaneNormal());
                body.plane[3]=plane->getPlaneConstant();
                break;
            }
            default: return false;
            }
            if (body.motion==Bullet3Dynamic) {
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
            indices.emplace(rigid,static_cast<unsigned>(native.size()));
            native.push_back(rigid);
            descriptors.push_back(body);
        }
        for (int i=0;i<world.getNumConstraints();++i) {
            const auto* joint=dynamic_cast<const PlaybackSpringConstraint*>(world.getConstraint(i));
            if (!joint) return false;
            const auto a=indices.find(&joint->getRigidBodyA()),b=indices.find(&joint->getRigidBodyB());
            if (a==indices.end()||b==indices.end()) return false;
            if (a->second==b->second) continue;
            Bullet3Joint state{};
            state.bodyA=a->second;
            state.bodyB=b->second;
            state.useLinearReferenceFrameA=1;
            joint->getFrameOffsetA().getOpenGLMatrix(state.frameA);
            joint->getFrameOffsetB().getOpenGLMatrix(state.frameB);
            auto& bodyA=const_cast<btRigidBody&>(joint->getRigidBodyA());
            auto& bodyB=const_cast<btRigidBody&>(joint->getRigidBodyB());
            state.disableLinkedCollision=!bodyA.checkCollideWith(&bodyB);
            const auto* linear=const_cast<PlaybackSpringConstraint*>(joint)->getTranslationalLimitMotor();
            Copy(state.linearLower,linear->m_lowerLimit);
            Copy(state.linearUpper,linear->m_upperLimit);
            auto& limits = jointLimits.emplace_back();
            limits.linear = linear->m_restitution;
            for (int axis=0;axis<3;++axis) {
                const auto* angular=const_cast<PlaybackSpringConstraint*>(joint)->getRotationalLimitMotor(axis);
                limits.angular[axis] = angular->m_ERP;
                state.angularLower[axis]=angular->m_loLimit;
                state.angularUpper[axis]=angular->m_hiLimit;
            }
            for (int axis=0;axis<6;++axis) {
                state.springEnabled[axis]=joint->SpringEnabled(axis);
                state.stiffness[axis]=joint->SpringStiffness(axis);
                state.damping[axis]=joint->SpringDamping(axis);
                state.equilibrium[axis]=joint->SpringEquilibrium(axis);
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
    bool ValidateOutput(bool externalResult) const {
        for (std::size_t i = 0; i < output.size(); ++i) {
            const auto& state = output[i];
            if (externalResult && (state.id != input[i].id || std::abs(state.world[3]) > 1e-4f ||
                                   std::abs(state.world[7]) > 1e-4f || std::abs(state.world[11]) > 1e-4f ||
                                   std::abs(state.world[15] - 1.f) > 1e-4f)) return false;
            for (const auto value:state.world) if (!std::isfinite(value)) return false;
            for (const auto value:state.linearVelocity) if (!std::isfinite(value)) return false;
            for (const auto value:state.angularVelocity) if (!std::isfinite(value)) return false;
            if (externalResult) {
                if (bodies[i].motion != Bullet3Dynamic && !KeepsHostPose(input[i], state)) return false;
                const btVector3 x(state.world[0], state.world[1], state.world[2]);
                const btVector3 y(state.world[4], state.world[5], state.world[6]);
                const btVector3 z(state.world[8], state.world[9], state.world[10]);
                constexpr float tolerance = .002f;
                if (std::abs(x.length2() - 1.f) > tolerance || std::abs(y.length2() - 1.f) > tolerance ||
                    std::abs(z.length2() - 1.f) > tolerance || std::abs(x.dot(y)) > tolerance ||
                    std::abs(y.dot(z)) > tolerance || std::abs(z.dot(x)) > tolerance ||
                    x.cross(y).dot(z) < 0.f) return false;
            }
        }
        return true;
    }
    bool StepExternal(const Bullet3Step& step, const StepTiming& timing) {
        if (!external || !external->Available()) {
            uint64_t required = joints.empty() ? 0 : MMS_PHYSICS_CAP_SPRING_6DOF;
            for (const auto& body : bodies) {
                required |= UINT64_C(1) << body.shape;
                if (body.motion == Bullet3Kinematic) required |= MMS_PHYSICS_CAP_KINEMATIC;
            }
            const MmsPhysicsSceneV1 baseScene{{sizeof(MmsPhysicsSceneV1), 1, 0},
                static_cast<uint32_t>(bodies.size()), static_cast<uint32_t>(joints.size()),
                bodies.data(), input.data(), joints.data()};
            // Only a solver that advertised MMS_PHYSICS_CAP_MESH_HULLS may
            // observe the extended create scene; every other solver keeps the
            // exact 1.0 scene and its analytic primitives.
            const bool meshHulls = physics_solver::WantsMeshHulls(provider);
            std::vector<mesh_hull::Hull> hulls;
            std::vector<MmsPhysicsBodyHullV1> hullEntries;
            if (meshHulls) {
                BuildBodyHulls(bodies, input, native, hulls);
                hullEntries.reserve(hulls.size());
                for (const auto& hull : hulls)
                    hullEntries.push_back({hull.bodyIndex,
                        static_cast<std::uint32_t>(hull.points.size() / 3),
                        hull.points.data()});
            }
            if (provider && settingsApplied != provider) {
                // Engine-specific settings are per registration. Offer the
                // persisted values once, before the solver's first world, so a
                // plugin selected in an earlier session starts configured
                // without opening the settings dialog.
                const auto applied = physics_engine_settings::ApplyPersisted(provider);
                if (applied != MMS_OK)
                    runtime_log::Trace("PHYSICS external solver %llu rejected persisted engine settings (%d)",
                                       static_cast<unsigned long long>(provider), int(applied));
                settingsApplied = provider;
            }
            if (meshHulls) {
                MmsPhysicsSceneV1_1 extended{baseScene,
                    static_cast<std::uint32_t>(hullEntries.size()),
                    hullEntries.empty() ? nullptr : hullEntries.data()};
                extended.base.h = {sizeof(MmsPhysicsSceneV1_1), 1, 1};
                external = physics_solver::Create(provider, extended, required);
            } else {
                external = physics_solver::Create(provider, baseScene, required);
            }
            if (!external) return false;
        }
        if (!step.stateCount) return true;
        std::fill(output.begin(), output.end(), Bullet3State{});
        const MmsPhysicsStepV1 request{{sizeof(MmsPhysicsStepV1), 1, 0}, step.stateCount,
            step.solverIterations, step.seconds, step.erp, step.cfm, 0, input.data(), output.data()};
        // Only a solver that advertised MMS_PHYSICS_CAP_STEP_TIMING may
        // observe the 1.3 record; everyone else keeps the exact 1.0 call.
        bool stepped = false;
        if (external->WantsStepTiming()) {
            MmsPhysicsStepV1_1 extended{request, timing.timelineSpeed, timing.stepRateHz,
                timing.referenceRateHz, timing.frameBudgetSeconds};
            extended.base.h = {sizeof(MmsPhysicsStepV1_1), 1, 1};
            stepped = external->Step(extended);
        } else {
            stepped = external->Step(request);
        }
        if (stepped && ValidateOutput(true)) return true;
        external.reset();
        if (!warnedExternal) {
            runtime_log::Trace("PHYSICS external solver %llu rejected its step result",
                               static_cast<unsigned long long>(provider));
            warnedExternal = true;
        }
        return false;
    }
    bool Step(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
              MmsHandle selectedProvider, bool useBullet3) {
        std::vector<Bullet3Body> descriptors;
        std::vector<Bullet3Joint> constraints;
        if (!Gather(world,descriptors,constraints)) {
            if (useBullet3) return Fail("unsupported native shape or constraint");
            Reset();
            return false;
        }
        if (provider != selectedProvider) {
            Reset();
            provider = selectedProvider;
            warnedExternal = false;
        }
        if (native != boundNative || !Same(descriptors,bodies) || !Same(constraints,joints)) {
            Reset();
            boundNative = native;
            bodies=std::move(descriptors);
            joints=std::move(constraints);
        }
        if (native.empty()) {
            if (hasSoftBodies && physics_solver::HasWorldSoftSolver()) StepExternal(Bullet3Step{}, timing);
            else external.reset();
            return true;
        }
        Bullet3Step step{};
        step.stateCount=static_cast<unsigned>(native.size());
        step.seconds=seconds;
        step.solverIterations=world.getSolverInfo().m_numIterations;
        step.erp=world.getSolverInfo().m_erp;
        step.cfm=world.getSolverInfo().m_globalCfm;
        step.jointLimits = jointLimits.data();
        step.hostKinematicVelocities = true;
        const bool externalResult = provider && StepExternal(step, timing);
        if (externalResult) {
            ResetEmbedded();
        } else {
            if (!useBullet3) return false;
            if (!module.Ready()) return Fail("embedded Bullet3 is incompatible");
            if (!engine) {
                const Bullet3Scene scene{static_cast<unsigned>(bodies.size()),static_cast<unsigned>(joints.size()),
                                          bodies.data(),input.data(),joints.data()};
                if (module.api.create(&scene,&engine)!=0) return Fail(module.api.lastError());
                runtime_log::Trace("PHYSICS Bullet3 CPU scene bodies=%u joints=%u",scene.bodyCount,scene.jointCount);
            }
            if (module.api.step(engine,&step,input.data(),output.data())!=0) return Fail(module.api.lastError());
            if (!ValidateOutput(false)) return Fail("non-finite solver output");
        }
        for (std::size_t i=0;i<native.size();++i) {
            auto& rigid=*native[i];
            if (!externalResult && bodies[i].motion != Bullet3Dynamic) continue;
            const auto& state=output[i];
            const auto* pose = externalResult && bodies[i].motion != Bullet3Dynamic ? input[i].world : state.world;
            btTransform transform;
            transform.setFromOpenGLMatrix(pose);
            rigid.setCenterOfMassTransform(transform);
            rigid.setLinearVelocity(btVector3(state.linearVelocity[0],state.linearVelocity[1],state.linearVelocity[2]));
            rigid.setAngularVelocity(btVector3(state.angularVelocity[0],state.angularVelocity[1],state.angularVelocity[2]));
        }
        return true;
    }
};
std::unordered_map<btDiscreteDynamicsWorld*,std::unique_ptr<Session>> sessions;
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
                    const physics_solver::World* world) {
    struct RigidTarget { btRigidBody* body; btVector3 relative; };
    std::vector<btSoftBody::Node*> sources;
    std::vector<MmsPhysicsSoftNodeV1> nodes;
    std::vector<MmsPhysicsSoftLinkV1> links;
    std::vector<MmsPhysicsSoftFaceV1> faces;
    std::vector<MmsPhysicsSoftAnchorV1> anchors;
    std::vector<MmsPhysicsSoftContactV1> contacts;
    std::vector<RigidTarget> anchorTargets, contactTargets;
    std::unordered_map<const btSoftBody::Node*, uint32_t> indices;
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
        std::unordered_map<uint64_t, float> restLengths;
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
    std::vector<MmsPhysicsSoftPositionV1> output(nodes.size());
    std::vector<MmsPhysicsSoftReactionV1> anchorReactions(anchors.size()), contactReactions(contacts.size());
    for (auto& node : output)
        std::fill_n(node.position, 3, std::numeric_limits<float>::quiet_NaN());
    const MmsPhysicsSoftStepV1 step{{sizeof(MmsPhysicsSoftStepV1),1,0}, uint32_t(nodes.size()),
        uint32_t(links.size()), uint32_t(faces.size()), uint32_t(anchors.size()), uint32_t(contacts.size()),
        iterations, dt, nodes.data(), links.data(), faces.data(), anchors.data(), contacts.data(), output.data(),
        anchorReactions.data(), contactReactions.data()};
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
    const bool externalRigid = !embeddedSolverOnly_ && physics_backend::Step(*this, dt, stepTiming_);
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
        performDiscreteCollisionDetection();
        updateActions(dt);
        updateActivationState(dt);
        if (m_internalTickCallback) (*m_internalTickCallback)(this,dt);
    }
    if (!externalRigid && !soft.size()) {
        DynamicsWorldBase::internalSingleStepSimulation(dt);
        return;
    }
    if (!externalRigid) btDiscreteDynamicsWorld::internalSingleStepSimulation(dt);
    AddSoftGroundContacts(soft);
    if (!externalSoft) AddMixedSoftContacts(*this);
    for (int i = 0; i < soft.size(); ++i) RepairVertexContacts(*soft[i]);
    if (externalSoft && StepDeformable(soft, dt, softWorld.get())) {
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
    runtime_log::Trace("PHYSICS selected=%s",engine==Engine::Bullet3?"Bullet3 CPU":"Bullet 2.75 CPU");
}
Engine Selected() { return selected; }
const wchar_t* Name() { return selected==Engine::Bullet3?L"Bullet3":L"Bullet 2.75"; }
bool Step(btDiscreteDynamicsWorld& world,float seconds,const StepTiming& timing) {
#if MMD_ORIGINAL_PROFILE
    (void)world;
    (void)seconds;
    (void)timing;
    return false;
#else
    if (physics_solver::Busy() || !std::isfinite(seconds) || seconds <= 0.f) return false;
    const auto provider = physics_solver::Active();
    const bool useBullet3 = selected == Engine::Bullet3;
    if (!provider && !useBullet3) return false;
    auto& session=sessions[&world];
    if (!session) session=std::make_unique<Session>();
    return session->Step(world, seconds, timing, provider, useBullet3);
#endif
}
bool Step(btDiscreteDynamicsWorld& world,float seconds) {
    return Step(world, seconds, StepTiming{});
}
void Release(btDiscreteDynamicsWorld& world) {
#if !MMD_ORIGINAL_PROFILE
    // Remove the map entry before its solver's destroy callback can release
    // another native world.
    const auto retired = sessions.extract(&world);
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
