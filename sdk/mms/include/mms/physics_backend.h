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
/* Optional: the solver reads the extended fields of MmsPhysicsStepV1_1. */
#define MMS_PHYSICS_CAP_STEP_TIMING (UINT64_C(1) << 7)
/* Optional: the solver exposes engine-specific settings through
   MmsPhysicsSolverWithSettingsV1. */
#define MMS_PHYSICS_CAP_ENGINE_SETTINGS (UINT64_C(1) << 8)
/* Optional: create may receive MmsPhysicsSceneV1_1 with per-body hull points. */
#define MMS_PHYSICS_CAP_MESH_HULLS (UINT64_C(1) << 9)
#define MMS_PHYSICS_BACKEND_SOFT_MINOR 1u
#define MMS_PHYSICS_BACKEND_SOFT_WORLD_MINOR 2u
#define MMS_PHYSICS_BACKEND_TIMING_MINOR 3u
#define MMS_PHYSICS_BACKEND_SETTINGS_MINOR 4u
#define MMS_PHYSICS_BACKEND_MESH_MINOR 5u

typedef struct MmsPhysicsWorldOpaque* MmsPhysicsWorld;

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

typedef struct MmsPhysicsSceneV1 {
    MmsHeader h;
    uint32_t bodyCount, jointCount;
    const MmsPhysicsBodyV1* bodies;
    const MmsPhysicsStateV1* initialStates;
    const MmsPhysicsJointV1* joints;
} MmsPhysicsSceneV1;

typedef struct MmsPhysicsStepV1 {
    MmsHeader h;
    uint32_t stateCount, solverIterations;
    float seconds, erp, cfm;
    uint32_t reserved;
    const MmsPhysicsStateV1* input;
    MmsPhysicsStateV1* output;
} MmsPhysicsStepV1;

/* Service 1.3: when the solver advertises MMS_PHYSICS_CAP_STEP_TIMING the
   host passes this record to step with h = {sizeof(MmsPhysicsStepV1_1), 1, 1};
   the base fields stay identical to MmsPhysicsStepV1. MMS_PHYSICS_CAP_STEP_TIMING
   is not a scene requirement and does not change the create contract.
   The timing attributes let a solver keep its behavior equal when the playback
   frame rate changes: the authored step is `base.seconds` (30 fps timeline
   seconds), one wall-clock second carries `timelineSpeed` authored seconds and
   `stepRateHz` solver steps, so the wall step is base.seconds / timelineSpeed
   and the authored step rate is stepRateHz / timelineSpeed. Normalize
   rate-dependent constants and internal substeps to referenceRateHz, the rate
   the host calibrates its own ERP/CFM and soft damping to (60 by default).
   frameBudgetSeconds is the wall-clock time one host catch-up pass may spend
   on physics (currently 8 ms). A solver whose step costs more than that cannot
   keep the playback clock on the wall time; size the step to fit it when it is
   non-zero. It is zero on every full-computation path: offline simulation,
   frame-step recording, image sequence export and other non-real-time work.
   Zero therefore means "no per-frame budget": compute the step in full. */
typedef struct MmsPhysicsStepV1_1 {
    MmsPhysicsStepV1 base;
    float timelineSpeed;    /* Authored seconds per playback/output second. */
    uint32_t stepRateHz;    /* Steps per playback/output second (physics rate). */
    uint32_t referenceRateHz; /* Authored steps per authored second (60 default). */
    float frameBudgetSeconds; /* Host per-frame physics budget; 0 offline. */
} MmsPhysicsStepV1_1;

/* Optional create-scene extension (service 1.5). A solver that advertises
   MMS_PHYSICS_CAP_MESH_HULLS receives a scene whose header is
   {sizeof(MmsPhysicsSceneV1_1), 1, 1}; the base fields are unchanged. Each
   hull entry names a body index from the base scene and carries that body's
   collision points in the body-local space of the scene's initial state.
   pointCount 0 means the body keeps its primitive shape (plane entries stay
   analytic and are normally omitted). The host owns the arrays for the
   duration of create only. */
typedef struct MmsPhysicsBodyHullV1 {
    uint32_t bodyIndex;
    uint32_t pointCount;
    const float* points; /* pointCount * 3 floats. */
} MmsPhysicsBodyHullV1;

typedef struct MmsPhysicsSceneV1_1 {
    MmsPhysicsSceneV1 base;
    uint32_t hullCount;
    const MmsPhysicsBodyHullV1* hulls;
} MmsPhysicsSceneV1_1;

typedef struct MmsPhysicsSolverV1 {
    MmsHeader h;
    uint64_t capabilities;
    void* user;
    MmsResult (MMS_CALL *create)(void* user, const MmsPhysicsSceneV1*, MmsPhysicsWorld*);
    MmsResult (MMS_CALL *step)(void* user, MmsPhysicsWorld, const MmsPhysicsStepV1*);
    void (MMS_CALL *destroy)(void* user, MmsPhysicsWorld);
} MmsPhysicsSolverV1;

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
    float restLength[3]; /* Edges 0–1, 0–2 and 1–2. */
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
} MmsPhysicsSoftStepV1;

/* Register via service 1.1, passing &base with h sized to this table and minor 1. */
typedef struct MmsPhysicsSolverV1_1 {
    MmsPhysicsSolverV1 base;
    MmsResult (MMS_CALL *stepSoft)(void* user, const MmsPhysicsSoftStepV1*);
} MmsPhysicsSolverV1_1;

/* Register via service 1.2, passing &base with h sized to this table and minor 2.
   The world is the same handle supplied to the rigid step and destroy callbacks.
   A soft-only world is created with zero rigid bodies and receives no rigid steps. */
typedef struct MmsPhysicsSolverV1_2 {
    MmsPhysicsSolverV1 base;
    MmsResult (MMS_CALL *stepSoftWorld)(void* user, MmsPhysicsWorld world, const MmsPhysicsSoftStepV1*);
} MmsPhysicsSolverV1_2;

/* Register via service 1.4 (h.minor == MMS_PHYSICS_BACKEND_SETTINGS_MINOR),
   passing &base with h sized to this table, and set
   MMS_PHYSICS_CAP_ENGINE_SETTINGS in base.capabilities. The host renders the
   engine's own settings in the physics settings panel and persists them per
   engine. This table is independent of the soft-body table: a solver may use
   either, both, or neither.
   settingsSchema returns a UTF-8 JSON document that stays valid for the
   solver's lifetime; NULL means the engine has no own settings. The document
   is an object with "items": a list of controls the host renders and sends
   back in applySettings. See physics-backend.md for the accepted keys.
   applySettings receives a JSON object with the persisted values before the
   first create and again whenever the user confirms the settings panel. NULL
   or an empty string resets the engine to its defaults; invalid JSON or an
   unsupported value returns MMS_E_ARGUMENT and leaves the previous settings
   in effect. */
typedef struct MmsPhysicsSolverWithSettingsV1 {
    MmsPhysicsSolverV1 base;
    const char* (MMS_CALL *settingsSchema)(void* user);
    MmsResult (MMS_CALL *applySettings)(void* user, const char* json);
} MmsPhysicsSolverWithSettingsV1;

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
static_assert(sizeof(MmsPhysicsSceneV1) == 40 && sizeof(MmsPhysicsStepV1) == 48);
static_assert(sizeof(MmsPhysicsBodyHullV1) == 16 &&
    offsetof(MmsPhysicsBodyHullV1, points) == 8);
static_assert(sizeof(MmsPhysicsSceneV1_1) == 56 &&
    offsetof(MmsPhysicsSceneV1_1, hullCount) == 40 &&
    offsetof(MmsPhysicsSceneV1_1, hulls) == 48);
static_assert(sizeof(MmsPhysicsStepV1_1) == 64 && offsetof(MmsPhysicsStepV1_1, timelineSpeed) == 48 &&
    offsetof(MmsPhysicsStepV1_1, stepRateHz) == 52 && offsetof(MmsPhysicsStepV1_1, referenceRateHz) == 56 &&
    offsetof(MmsPhysicsStepV1_1, frameBudgetSeconds) == 60);
static_assert(sizeof(MmsPhysicsSolverV1) == 48 && sizeof(MmsPhysicsSolverInfoV1) == 24);
static_assert(sizeof(MmsPhysicsSolverV1_1) == 56 && sizeof(MmsPhysicsSoftStepV1) == 104);
static_assert(sizeof(MmsPhysicsSolverV1_2) == 56 && offsetof(MmsPhysicsSolverV1_2, stepSoftWorld) == 48);
static_assert(sizeof(MmsPhysicsSolverWithSettingsV1) == 64 &&
    offsetof(MmsPhysicsSolverWithSettingsV1, settingsSchema) == 48 &&
    offsetof(MmsPhysicsSolverWithSettingsV1, applySettings) == 56);
static_assert(sizeof(MmsPhysicsBackendApiV1) == 48);
#endif
#endif
