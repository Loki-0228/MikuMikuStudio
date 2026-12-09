#ifndef MMS_PHYSICS_BACKEND_H
#define MMS_PHYSICS_BACKEND_H

#include "plugin.h"

#define MMS_PHYSICS_BACKEND_SERVICE "mms.physics.backend"
#define MMS_PHYSICS_SHAPE_SPHERE 0u
#define MMS_PHYSICS_SHAPE_BOX 1u
#define MMS_PHYSICS_SHAPE_CAPSULE_Y 2u
#define MMS_PHYSICS_SHAPE_PLANE 3u
#define MMS_PHYSICS_MOTION_STATIC 0u
#define MMS_PHYSICS_MOTION_DYNAMIC 1u
#define MMS_PHYSICS_MOTION_KINEMATIC 2u

#define MMS_PHYSICS_CAP_SPHERE (UINT64_C(1) << MMS_PHYSICS_SHAPE_SPHERE)
#define MMS_PHYSICS_CAP_BOX (UINT64_C(1) << MMS_PHYSICS_SHAPE_BOX)
#define MMS_PHYSICS_CAP_CAPSULE_Y (UINT64_C(1) << MMS_PHYSICS_SHAPE_CAPSULE_Y)
#define MMS_PHYSICS_CAP_PLANE (UINT64_C(1) << MMS_PHYSICS_SHAPE_PLANE)
#define MMS_PHYSICS_CAP_KINEMATIC (UINT64_C(1) << 4)
#define MMS_PHYSICS_CAP_SPRING_6DOF (UINT64_C(1) << 5)
#define MMS_PHYSICS_CAP_SOFT_BODY (UINT64_C(1) << 6)
#define MMS_PHYSICS_CAP_STEP_TIMING (UINT64_C(1) << 7)
#define MMS_PHYSICS_CAP_ENGINE_SETTINGS (UINT64_C(1) << 8)
#define MMS_PHYSICS_CAP_MESH_HULLS (UINT64_C(1) << 9)
#define MMS_PHYSICS_CAP_OFFLINE_BAKE (UINT64_C(1) << 10)
/* Solver is skipped for real-time viewport physics and only runs during offline baking. */
#define MMS_PHYSICS_CAP_OFFLINE_BAKE_ONLY (UINT64_C(1) << 11)
/* Solver supports incremental kinematic input / dynamic output sync via MmsPhysicsStepV1. */
#define MMS_PHYSICS_CAP_INCREMENTAL_SYNC (UINT64_C(1) << 12)

typedef struct MmsPhysicsWorldOpaque* MmsPhysicsWorld;

/* Extensible on-demand physics data query. Calling with outStruct == NULL and
   outSize == 0 probes availability (MMS_OK if available, MMS_E_UNSUPPORTED otherwise). */
typedef MmsResult (MMS_CALL *MmsPhysicsQueryDataV1)(void* dataContext, MmsString dataId,
    void* outStruct, uint32_t outSize);

#pragma pack(push, 8)
typedef struct MmsPhysicsBodyV1 {
    uint64_t id;
    uint32_t shape, motion;
    float size[3], margin, plane[4];
    float mass, inertia[3], linearDamping, angularDamping, friction, restitution;
    int32_t collisionGroup, collisionMask;
} MmsPhysicsBodyV1;

typedef struct MmsPhysicsStateV1 {
    uint64_t id;
    float world[16], linearVelocity[3], angularVelocity[3], force[3], torque[3];
} MmsPhysicsStateV1;

typedef struct MmsPhysicsJointV1 {
    uint32_t bodyA, bodyB, disableLinkedCollision, useLinearReferenceFrameA;
    float frameA[16], frameB[16];
    float linearLower[3], linearUpper[3], angularLower[3], angularUpper[3];
    uint32_t springEnabled[6];
    float stiffness[6], damping[6], equilibrium[6];
} MmsPhysicsJointV1;

typedef struct MmsPhysicsBodyHullV1 {
    uint32_t bodyIndex;
    uint32_t pointCount;
    const float* points; /* pointCount * 3 floats in body-local space. */
} MmsPhysicsBodyHullV1;

/* Unified V1.0 scene description (includes optional per-body mesh hulls & queryData). */
typedef struct MmsPhysicsSceneV1 {
    MmsHeader h;
    uint32_t bodyCount, jointCount;
    const MmsPhysicsBodyV1* bodies;
    const MmsPhysicsStateV1* initialStates;
    const MmsPhysicsJointV1* joints;
    uint32_t hullCount;
    const MmsPhysicsBodyHullV1* hulls;
    void* dataContext;
    MmsPhysicsQueryDataV1 queryData;
} MmsPhysicsSceneV1;

/* Unified V1.0 rigid step record (includes timeline timing, incremental sync & queryData). */
typedef struct MmsPhysicsStepV1 {
    MmsHeader h;
    uint32_t stateCount, solverIterations;
    float seconds, erp, cfm;
    uint32_t reserved;
    const MmsPhysicsStateV1* input;
    MmsPhysicsStateV1* output;
    float timelineSpeed;      /* Authored seconds per playback/output second. */
    uint32_t stepRateHz;      /* Steps per playback/output second (physics rate). */
    uint32_t referenceRateHz; /* Authored steps per authored second (60 default). */
    float frameBudgetSeconds; /* Host per-frame physics budget; 0 offline. */
    /* Optional incremental sync views when MMS_PHYSICS_CAP_INCREMENTAL_SYNC is negotiated. */
    uint32_t kinematicCount;
    uint32_t dynamicOutputCount;
    const MmsPhysicsStateV1* kinematicInputs;
    MmsPhysicsStateV1* dynamicOutputs;
    void* dataContext;
    MmsPhysicsQueryDataV1 queryData;
} MmsPhysicsStepV1;

typedef struct MmsPhysicsSoftNodeV1 {
    float predicted[3], previous[3];
    float inverseMass; /* Zero for a pinned node. */
} MmsPhysicsSoftNodeV1;

typedef struct MmsPhysicsSoftLinkV1 {
    uint32_t node[2];
    float restLength, stiffness;
} MmsPhysicsSoftLinkV1;

typedef struct MmsPhysicsSoftFaceV1 {
    uint32_t node[3];
    float restLength[3]; /* Edges 0-1, 0-2 and 1-2. */
    float shearStiffness;
} MmsPhysicsSoftFaceV1;

typedef struct MmsPhysicsSoftAnchorV1 {
    uint32_t node;
    float target[3], stiffness;
} MmsPhysicsSoftAnchorV1;

typedef struct MmsPhysicsSoftContactV1 {
    /* A plane (one node) or a vertex/triangle pair (four nodes). */
    uint32_t count, node[4];
    float weight[4], normal[3], offset, width, friction;
    float surfaceMotion[3]; /* Rigid surface displacement during this step, for friction. */
} MmsPhysicsSoftContactV1;

typedef struct MmsPhysicsSoftPositionV1 { float position[3]; } MmsPhysicsSoftPositionV1;
typedef struct MmsPhysicsSoftReactionV1 { float impulse[3]; } MmsPhysicsSoftReactionV1;

typedef struct MmsPhysicsSoftStepV1 {
    MmsHeader h;
    uint32_t nodeCount, linkCount, faceCount, anchorCount, contactCount, iterations;
    float seconds;
    const MmsPhysicsSoftNodeV1* nodes;
    const MmsPhysicsSoftLinkV1* links;
    const MmsPhysicsSoftFaceV1* faces;
    const MmsPhysicsSoftAnchorV1* anchors;
    const MmsPhysicsSoftContactV1* contacts;
    MmsPhysicsSoftPositionV1* positions;
    /* Optional outputs in input order. Write the impulse acting on the rigid body. */
    MmsPhysicsSoftReactionV1* anchorReactions;
    MmsPhysicsSoftReactionV1* contactReactions;
    /* Static soft-body topology generation; increments when nodes/links/faces change. */
    uint64_t topologyGeneration;
    void* dataContext;
    MmsPhysicsQueryDataV1 queryData;
} MmsPhysicsSoftStepV1;

/* Unified V1.0 solver registration table: supports rigid, optional world-scoped
   soft body stepping, and optional engine-specific settings simultaneously. */
typedef struct MmsPhysicsSolverV1 {
    MmsHeader h;
    uint64_t capabilities;
    void* user;
    MmsResult (MMS_CALL *create)(void* user, const MmsPhysicsSceneV1*, MmsPhysicsWorld*);
    MmsResult (MMS_CALL *step)(void* user, MmsPhysicsWorld, const MmsPhysicsStepV1*);
    void (MMS_CALL *destroy)(void* user, MmsPhysicsWorld);
    /* Optional: required iff MMS_PHYSICS_CAP_SOFT_BODY is set. */
    MmsResult (MMS_CALL *stepSoftWorld)(void* user, MmsPhysicsWorld world, const MmsPhysicsSoftStepV1*);
    /* Optional: both required iff MMS_PHYSICS_CAP_ENGINE_SETTINGS is set. */
    const char* (MMS_CALL *settingsSchema)(void* user);
    MmsResult (MMS_CALL *applySettings)(void* user, const char* json);
} MmsPhysicsSolverV1;

typedef struct MmsPhysicsSolverInfoV1 {
    MmsHeader h;
    uint64_t capabilities;
    uint32_t active, reserved;
} MmsPhysicsSolverInfoV1;

typedef struct MmsPhysicsBackendApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *registerSolver)(void* context, const MmsPhysicsSolverV1*, MmsHandle*);
    MmsResult (MMS_CALL *querySolver)(void* context, MmsHandle, MmsPhysicsSolverInfoV1*);
    /* A zero handle deactivates the caller's solver and restores the built-in choice. */
    MmsResult (MMS_CALL *selectSolver)(void* context, MmsHandle);
    MmsResult (MMS_CALL *unregisterSolver)(void* context, MmsHandle);
} MmsPhysicsBackendApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsPhysicsBodyV1) == 88 && offsetof(MmsPhysicsBodyV1, collisionGroup) == 80);
static_assert(sizeof(MmsPhysicsStateV1) == 120 && offsetof(MmsPhysicsStateV1, force) == 96);
static_assert(sizeof(MmsPhysicsJointV1) == 288 && offsetof(MmsPhysicsJointV1, springEnabled) == 192);
static_assert(sizeof(MmsPhysicsBodyHullV1) == 16 && offsetof(MmsPhysicsBodyHullV1, points) == 8);
static_assert(sizeof(MmsPhysicsSceneV1) == 72 &&
    offsetof(MmsPhysicsSceneV1, hullCount) == 40 &&
    offsetof(MmsPhysicsSceneV1, hulls) == 48 &&
    offsetof(MmsPhysicsSceneV1, dataContext) == 56 &&
    offsetof(MmsPhysicsSceneV1, queryData) == 64);
static_assert(sizeof(MmsPhysicsStepV1) == 104 &&
    offsetof(MmsPhysicsStepV1, timelineSpeed) == 48 &&
    offsetof(MmsPhysicsStepV1, stepRateHz) == 52 &&
    offsetof(MmsPhysicsStepV1, referenceRateHz) == 56 &&
    offsetof(MmsPhysicsStepV1, frameBudgetSeconds) == 60 &&
    offsetof(MmsPhysicsStepV1, kinematicCount) == 64 &&
    offsetof(MmsPhysicsStepV1, dynamicOutputCount) == 68 &&
    offsetof(MmsPhysicsStepV1, kinematicInputs) == 72 &&
    offsetof(MmsPhysicsStepV1, dynamicOutputs) == 80 &&
    offsetof(MmsPhysicsStepV1, dataContext) == 88 &&
    offsetof(MmsPhysicsStepV1, queryData) == 96);
static_assert(sizeof(MmsPhysicsSolverV1) == 72 &&
    offsetof(MmsPhysicsSolverV1, stepSoftWorld) == 48 &&
    offsetof(MmsPhysicsSolverV1, settingsSchema) == 56 &&
    offsetof(MmsPhysicsSolverV1, applySettings) == 64);
static_assert(sizeof(MmsPhysicsSolverInfoV1) == 24 &&
    sizeof(MmsPhysicsSoftStepV1) == 128 &&
    offsetof(MmsPhysicsSoftStepV1, topologyGeneration) == 104 &&
    offsetof(MmsPhysicsSoftStepV1, dataContext) == 112 &&
    offsetof(MmsPhysicsSoftStepV1, queryData) == 120);
static_assert(sizeof(MmsPhysicsBackendApiV1) == 48);
#endif
#endif
