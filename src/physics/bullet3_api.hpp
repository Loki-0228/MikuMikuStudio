#pragma once
#include <mms/physics_backend.h>

enum Bullet3Shape : unsigned {
    Bullet3Sphere = MMS_PHYSICS_SHAPE_SPHERE, Bullet3Box = MMS_PHYSICS_SHAPE_BOX,
    Bullet3Capsule = MMS_PHYSICS_SHAPE_CAPSULE_Y, Bullet3Plane = MMS_PHYSICS_SHAPE_PLANE
};
enum Bullet3Motion : unsigned {
    Bullet3Static = MMS_PHYSICS_MOTION_STATIC, Bullet3Dynamic = MMS_PHYSICS_MOTION_DYNAMIC,
    Bullet3Kinematic = MMS_PHYSICS_MOTION_KINEMATIC
};
using Bullet3Body = MmsPhysicsBodyV1;
using Bullet3State = MmsPhysicsStateV1;
using Bullet3Joint = MmsPhysicsJointV1;

#pragma pack(push,8)
struct Bullet3Scene {
    unsigned bodyCount, jointCount;
    const Bullet3Body* bodies;
    const Bullet3State* states;
    const Bullet3Joint* joints;
};
struct Bullet3JointErp {
    float linear, angular[3];
};
struct Bullet3Step {
    unsigned stateCount, solverIterations;
    float seconds, gravity[3], erp, cfm;
    const Bullet3JointErp* jointLimits = nullptr;
    bool hostKinematicVelocities = false;
};
struct Bullet3Api {
    unsigned abiVersion;
    unsigned bulletVersion;
    int (*create)(const Bullet3Scene*, void**);
    void (*destroy)(void*);
    int (*step)(void*, const Bullet3Step*, const Bullet3State*, Bullet3State*);
    const char* (*lastError)();
};
#pragma pack(pop)
static_assert(sizeof(Bullet3Body)==88 && sizeof(Bullet3State)==120 && sizeof(Bullet3Joint)==288,
              "Bullet3 internal solver interface");


extern "C" void MmsBullet3GetApi(Bullet3Api* output);
