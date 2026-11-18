#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "btBulletDynamicsCommon.h"

#if !MMD_ORIGINAL_PROFILE
#include "bullet3_api.hpp"
#include "playback_constraint.hpp"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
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
struct Module {
    HMODULE library=nullptr;
    Bullet3Api api{};
    bool attempted=false;
    ~Module() { if (library) FreeLibrary(library); }
    bool Load() {
        if (attempted) return library!=nullptr;
        attempted=true;
        wchar_t executable[32768]{};
        const DWORD size=GetModuleFileNameW(nullptr,executable,DWORD(std::size(executable)));
        if (!size||size>=std::size(executable)) return false;
        auto* slash=wcsrchr(executable,L'\\');
        if (!slash) return false;
        wcscpy_s(slash+1,std::size(executable)-std::size_t(slash+1-executable),L"MMSBullet3.dll");
        library=LoadLibraryExW(executable,nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!library) return false;
        auto get=reinterpret_cast<Bullet3GetApi>(GetProcAddress(library,"MmsBullet3GetApi"));
        if (!get) get=reinterpret_cast<Bullet3GetApi>(GetProcAddress(library,"_MmsBullet3GetApi"));
        if (get) get(&api);
        if (!get||api.abiVersion!=1||api.bulletVersion<300||
            !api.create||!api.step||!api.destroy||!api.lastError) {
            FreeLibrary(library);
            library=nullptr;
            return false;
        }
        runtime_log::Trace("PHYSICS Bullet3 CPU loaded version=%u path=%ls",api.bulletVersion,executable);
        return true;
    }
} module;

void Copy(float* out,const btVector3& value) {
    for (int axis=0;axis<3;++axis) out[axis]=value[axis];
}
unsigned Motion(const btRigidBody& body) {
    if (body.isKinematicObject()) return Bullet3Kinematic;
    return body.getInvMass()>0.f?Bullet3Dynamic:Bullet3Static;
}
struct Session {
    void* engine=nullptr;
    std::vector<btRigidBody*> native;
    std::vector<Bullet3Body> bodies;
    std::vector<Bullet3Joint> joints;
    std::vector<Bullet3State> input,output;
    bool warned=false;
    ~Session() { Reset(); }
    void Reset() {
        if (engine) module.api.destroy(engine);
        engine=nullptr;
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
    bool Gather(btDiscreteDynamicsWorld& world,std::vector<Bullet3Body>& descriptors,
                std::vector<Bullet3Joint>& constraints) {
        native.clear();
        std::unordered_map<const btRigidBody*,unsigned> indices;
        const auto& objects=world.getCollisionObjectArray();
        for (int i=0;i<objects.size();++i) {
            auto* rigid=btRigidBody::upcast(objects[i]);
            if (!rigid) {
                if (objects[i]->getInternalType()==btCollisionObject::CO_SOFT_BODY) continue;
                return false;
            }
            if (!rigid->getBroadphaseHandle()) return false;
            const int nativeCallbacks=btCollisionObject::CF_NO_CONTACT_RESPONSE|
                                      btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK;
            if (rigid->getCollisionFlags()&nativeCallbacks) return false;
            const auto* shape=rigid->getCollisionShape();
            Bullet3Body body{};
            body.id=reinterpret_cast<std::uintptr_t>(rigid);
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
            for (int axis=0;axis<3;++axis) {
                const auto* angular=const_cast<PlaybackSpringConstraint*>(joint)->getRotationalLimitMotor(axis);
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
    bool Step(btDiscreteDynamicsWorld& world,float seconds) {
        if (!module.Load()) return Fail("MMSBullet3.dll is unavailable or incompatible");
        std::vector<Bullet3Body> descriptors;
        std::vector<Bullet3Joint> constraints;
        if (!Gather(world,descriptors,constraints)) return Fail("unsupported native shape or constraint");
        if (native.empty()) return true;
        if (!engine||!Same(descriptors,bodies)||!Same(constraints,joints)) {
            Reset();
            bodies=std::move(descriptors);
            joints=std::move(constraints);
            const Bullet3Scene scene{static_cast<unsigned>(bodies.size()),static_cast<unsigned>(joints.size()),
                                      bodies.data(),input.data(),joints.data()};
            if (module.api.create(&scene,&engine)!=0) return Fail(module.api.lastError());
            runtime_log::Trace("PHYSICS Bullet3 CPU scene bodies=%u joints=%u",scene.bodyCount,scene.jointCount);
        }
        Bullet3Step step{};
        step.stateCount=static_cast<unsigned>(native.size());
        step.seconds=seconds;
        step.solverIterations=world.getSolverInfo().m_numIterations;
        step.erp=world.getSolverInfo().m_erp;
        step.cfm=world.getSolverInfo().m_globalCfm;
        if (module.api.step(engine,&step,input.data(),output.data())!=0) return Fail(module.api.lastError());
        for (const auto& state:output) {
            for (const auto value:state.world) if (!std::isfinite(value)) return Fail("non-finite output transform");
            for (const auto value:state.linearVelocity) if (!std::isfinite(value)) return Fail("non-finite linear velocity");
            for (const auto value:state.angularVelocity) if (!std::isfinite(value)) return Fail("non-finite angular velocity");
        }
        for (std::size_t i=0;i<native.size();++i) {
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
};
std::unordered_map<btDiscreteDynamicsWorld*,std::unique_ptr<Session>> sessions;
#endif
}
void Select(Engine engine) {
    selected=engine;
    runtime_log::Trace("PHYSICS selected=%s",engine==Engine::Bullet3?"Bullet3 CPU":"Bullet 2.75 CPU");
}
Engine Selected() { return selected; }
const wchar_t* Name() { return selected==Engine::Bullet3?L"Bullet3":L"Bullet 2.75"; }
bool Step(btDiscreteDynamicsWorld& world,float seconds) {
#if MMD_ORIGINAL_PROFILE
    (void)world;
    (void)seconds;
    return false;
#else
    if (selected!=Engine::Bullet3) return false;
    auto& session=sessions[&world];
    if (!session) session=std::make_unique<Session>();
    return session->Step(world,seconds);
#endif
}
void Release(btDiscreteDynamicsWorld& world) {
#if !MMD_ORIGINAL_PROFILE
    sessions.erase(&world);
#else
    (void)world;
#endif
}
}
