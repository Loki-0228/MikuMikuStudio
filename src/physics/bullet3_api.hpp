#pragma once
#include <cstdint>

enum Bullet3Shape : unsigned { Bullet3Sphere, Bullet3Box, Bullet3Capsule, Bullet3Plane };
enum Bullet3Motion : unsigned { Bullet3Static, Bullet3Dynamic, Bullet3Kinematic };

#pragma pack(push,8)
struct Bullet3Body {
    std::uint64_t id;
    unsigned shape, motion;
    float size[3], margin, plane[4];
    float mass, inertia[3], linearDamping, angularDamping, friction, restitution;
    int collisionGroup, collisionMask;
};
struct Bullet3State {
    std::uint64_t id;
    float world[16], linearVelocity[3], angularVelocity[3], force[3], torque[3];
};
struct Bullet3Joint {
    unsigned bodyA, bodyB, disableLinkedCollision, useLinearReferenceFrameA;
    float frameA[16], frameB[16];
    float linearLower[3], linearUpper[3], angularLower[3], angularUpper[3];
    unsigned springEnabled[6];
    float stiffness[6], damping[6], equilibrium[6];
};
struct Bullet3Scene {
    unsigned bodyCount, jointCount;
    const Bullet3Body* bodies;
    const Bullet3State* states;
    const Bullet3Joint* joints;
};
struct Bullet3Step {
    unsigned stateCount, solverIterations;
    float seconds, gravity[3], erp, cfm;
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
              "Bullet3 module ABI");
using Bullet3GetApi = void (*)(Bullet3Api*);
