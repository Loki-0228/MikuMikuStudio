#ifndef MMS_PHYSICS_SIMULATION_H
#define MMS_PHYSICS_SIMULATION_H

#include "physics_backend.h"

#define MMS_PHYSICS_SIMULATION_SERVICE "mms.physics.simulation"
#define MMS_PHYSICS_SIMULATION_PROJECT_MINOR 1u
#define MMS_PHYSICS_SIMULATION_POSE_MINOR 2u
#define MMS_PHYSICS_SIMULATION_BONE_MINOR 3u
#define MMS_PHYSICS_SIMULATION_EVALUATE_MINOR 4u
#define MMS_PHYSICS_SIMULATION_BAKE_KEYS_MINOR 5u
#define MMS_PHYSICS_SIMULATION_BAKE_JOBS_MINOR 6u
#define MMS_PHYSICS_SIMULATION_COMMITTED 0u
#define MMS_PHYSICS_SIMULATION_STAGED 1u
#define MMS_PHYSICS_SIMULATION_DRIVE_FORCE 1u
#define MMS_PHYSICS_SIMULATION_DRIVE_POSE 2u
#define MMS_PHYSICS_SIMULATION_IMPULSE_LOCAL 1u
#define MMS_PHYSICS_SIMULATION_IMPULSE_RESET 2u

#pragma pack(push, 8)
typedef struct MmsPhysicsSimulationCapsV1 {
    MmsHeader h;
    uint64_t capabilities; /* MMS_PHYSICS_CAP_* */
    uint32_t computeMode; /* MMS_COMPUTE_CPU */
    uint32_t maxWorlds, maxBodies, maxJoints, maxImpulses, reserved;
} MmsPhysicsSimulationCapsV1;

typedef struct MmsPhysicsSimulationConfigV1 {
    MmsHeader h;
    uint32_t ticksPerSecond, solverIterations;
    float gravity[3], erp, cfm;
    uint32_t reserved;
} MmsPhysicsSimulationConfigV1;

typedef struct MmsPhysicsSimulationDriveV1 {
    uint64_t bodyId;
    uint32_t flags, reserved; /* FORCE on dynamic bodies, POSE on kinematic bodies. */
    float force[3], torque[3], world[16];
} MmsPhysicsSimulationDriveV1;

typedef struct MmsPhysicsSimulationImpulseV1 {
    uint64_t bodyId;
    uint32_t flags;
    float weight, linearImpulse[3], angularImpulse[3];
} MmsPhysicsSimulationImpulseV1;

typedef struct MmsPhysicsSimulationTickV1 {
    MmsHeader h;
    uint32_t driveCount, impulseCount;
    const MmsPhysicsSimulationDriveV1* drives;
    const MmsPhysicsSimulationImpulseV1* impulses;
} MmsPhysicsSimulationTickV1;

typedef struct MmsPhysicsSimulationStateV1 {
    MmsHeader h;
    uint64_t tick;
    uint32_t bodyCount, reserved;
} MmsPhysicsSimulationStateV1;

typedef struct MmsPhysicsSimulationApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsPhysicsSimulationCapsV1*);
    /* Copies the supplied rigid scene. The handle belongs to the calling plugin. */
    MmsResult (MMS_CALL *create)(void*, const MmsPhysicsSceneV1*,
        const MmsPhysicsSimulationConfigV1*, MmsHandle*);
    /* Prepare one fixed step or restore the original scene at tick zero.
       There can be one pending result. Failed preparation publishes nothing. */
    MmsResult (MMS_CALL *tick)(void*, MmsHandle, const MmsPhysicsSimulationTickV1*);
    MmsResult (MMS_CALL *reset)(void*, MmsHandle);
    MmsResult (MMS_CALL *commit)(void*, MmsHandle);
    MmsResult (MMS_CALL *discard)(void*, MmsHandle);
    /* Read either state without advancing it. Records follow scene body order. */
    MmsResult (MMS_CALL *describe)(void*, MmsHandle, uint32_t state, MmsPhysicsSimulationStateV1*);
    MmsResult (MMS_CALL *readBodies)(void*, MmsHandle, uint32_t state, uint32_t first,
        uint32_t count, MmsPhysicsStateV1*);
    MmsResult (MMS_CALL *destroy)(void*, MmsHandle);
} MmsPhysicsSimulationApiV1;

typedef struct MmsPhysicsSimulationProjectV1 {
    MmsHeader h;
    uint64_t sceneGeneration, sceneRevision;
    uint32_t bodyCount, jointCount;
} MmsPhysicsSimulationProjectV1;

typedef struct MmsPhysicsSimulationBindingV1 {
    MmsHeader h;
    MmsObjectRef model; /* Zero for a host body such as the ground. */
    uint64_t bodyId;
    uint32_t rigidIndex; /* Model-local index, UINT32_MAX for a host body. */
    int32_t boneIndex;   /* Model-local index, or -1 if unbound. */
} MmsPhysicsSimulationBindingV1;

typedef struct MmsPhysicsSimulationApiV1_1 {
    MmsPhysicsSimulationApiV1 base;
    /* Freezes the current project rigid world at a UI safe point. */
    MmsResult (MMS_CALL *createFromProject)(void*, const MmsPhysicsSimulationConfigV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeProject)(void*, MmsHandle, MmsPhysicsSimulationProjectV1*);
    /* Uses the same body order as readBodies. */
    MmsResult (MMS_CALL *readBinding)(void*, MmsHandle, uint32_t body, MmsPhysicsSimulationBindingV1*);
    /* The scene frame must belong to the caller and match the captured scene
       generation and revision. The input record carries drives only. */
    MmsResult (MMS_CALL *tickFromFrame)(void*, MmsHandle, MmsHandle frame,
        const MmsPhysicsSimulationTickV1*);
} MmsPhysicsSimulationApiV1_1;

typedef struct MmsPhysicsSimulationApiV1_2 {
    MmsPhysicsSimulationApiV1_1 base;
    /* Like tickFromFrame, with automatic drives for bone-bound kinematic
       bodies. An explicit pose drive takes precedence. Shape-changing
       bone scale is unsupported by the fixed rigid topology. */
    MmsResult (MMS_CALL *tickFromPoseFrame)(void*, MmsHandle, MmsHandle frame,
        const MmsPhysicsSimulationTickV1*);
} MmsPhysicsSimulationApiV1_2;

#define MMS_PHYSICS_SIMULATION_BONE_PHYSICS_DISABLED 1u
typedef struct MmsPhysicsSimulationBoneSeedV1 {
    MmsHeader h;
    MmsId bone;
    uint64_t bodyId;
    uint32_t rigidMode; /* PMX/PMD rigid mode 1 (dynamic) or 2 (dynamic + bone). */
    uint32_t flags; /* Physics-disabled key flag sampled from the supplied frame. */
    float world[16]; /* Inverse bind times simulated body, before bone recomposition. */
} MmsPhysicsSimulationBoneSeedV1;

typedef struct MmsPhysicsSimulationApiV1_3 {
    MmsPhysicsSimulationApiV1_2 base;
    /* Model and bone indices follow the supplied scene frame. The last
       bound dynamic body in model order supplies the direct readback seed. */
    MmsResult (MMS_CALL *readBoneSeed)(void*, MmsHandle domain, uint32_t state,
        MmsHandle frame, uint32_t model, uint32_t bone, MmsPhysicsSimulationBoneSeedV1*);
} MmsPhysicsSimulationApiV1_3;

struct MmsEvaluationFrameQueryV1;
typedef struct MmsPhysicsSimulationApiV1_4 {
    MmsPhysicsSimulationApiV1_3 base;
    /* Returns an ordinary evaluation frame with the selected simulation state
       applied before the after-physics bone pass and mesh skinning. The caller
       owns both the project domain and the matching frozen scene source. */
    MmsResult (MMS_CALL *evaluatePoseFrame)(void*, MmsHandle domain, uint32_t state,
        const struct MmsEvaluationFrameQueryV1*, MmsHandle* outFrame);
} MmsPhysicsSimulationApiV1_4;

struct MmsBoneMotionKeyV1;
typedef struct MmsPhysicsSimulationApiV1_5 {
    MmsPhysicsSimulationApiV1_4 base;
    /* A native local key for a dynamic bone applied to an evaluatePoseFrame
       result at an exact timeline frame. Bone and model indices follow the
       frame. Use the scene evaluation motion edit API to register the key. */
    MmsResult (MMS_CALL *readBakedBoneKey)(void*, MmsHandle frame, uint32_t model,
        uint32_t bone, struct MmsBoneMotionKeyV1*);
} MmsPhysicsSimulationApiV1_5;

#define MMS_PHYSICS_BAKE_QUEUED 0u
#define MMS_PHYSICS_BAKE_RUNNING 1u
#define MMS_PHYSICS_BAKE_SUCCEEDED 2u
#define MMS_PHYSICS_BAKE_CANCELLED 3u
#define MMS_PHYSICS_BAKE_FAILED 4u
#define MMS_PHYSICS_BAKE_CANCEL_REQUESTED 1u

typedef struct MmsPhysicsBakeCapsV1 {
    MmsHeader h;
    uint32_t maxClientJobs, maxTotalJobs, maxTicks, maxKeys;
} MmsPhysicsBakeCapsV1;

typedef struct MmsPhysicsBakeTargetV1 {
    uint32_t modelIndex, boneIndex;
} MmsPhysicsBakeTargetV1;

typedef struct MmsPhysicsBakeRequestV1 {
    MmsHeader h;
    MmsHandle source;
    MmsSpan targets; /* MmsPhysicsBakeTargetV1, recordVersion 1. Empty selects all dynamic bones. */
    int32_t firstFrame;
    uint32_t frameCount, preRollFrames, initialState;
} MmsPhysicsBakeRequestV1;

typedef struct MmsPhysicsBakeJobInfoV1 {
    MmsHeader h;
    uint32_t state, flags, completedFrames, totalFrames, completedTicks, totalTicks;
    uint32_t trackCount, keyCount; /* Available only on success. */
    MmsResult result; /* MMS_E_BUSY until terminal. */
    uint32_t reserved;
} MmsPhysicsBakeJobInfoV1;

typedef struct MmsPhysicsBakeTrackV1 {
    MmsHeader h;
    MmsObjectRef model;
    MmsId bone;
    uint32_t firstKey, keyCount;
} MmsPhysicsBakeTrackV1;

typedef struct MmsPhysicsSimulationApiV1_6 {
    MmsPhysicsSimulationApiV1_5 base;
    MmsResult (MMS_CALL *getBakeCapabilities)(void*, MmsPhysicsBakeCapsV1*);
    /* Copies a project simulation state and retains the caller's frozen source.
       The copied state is at firstFrame minus preRollFrames. The domain's tick
       rate must be a multiple of 30. No live scene or plugin callback is used. */
    MmsResult (MMS_CALL *submitBake)(void*, MmsHandle domain, const MmsPhysicsBakeRequestV1*, MmsHandle* job);
    MmsResult (MMS_CALL *queryBake)(void*, MmsHandle job, MmsPhysicsBakeJobInfoV1*);
    MmsResult (MMS_CALL *cancelBake)(void*, MmsHandle job);
    /* Reads complete results. Physics-disabled samples have no output key. */
    MmsResult (MMS_CALL *readBakeTracks)(void*, MmsHandle job, uint32_t first, uint32_t count,
        MmsPhysicsBakeTrackV1*);
    MmsResult (MMS_CALL *readBakeKeys)(void*, MmsHandle job, uint32_t first, uint32_t count,
        struct MmsBoneMotionKeyV1*);
    MmsResult (MMS_CALL *releaseBake)(void*, MmsHandle job);
} MmsPhysicsSimulationApiV1_6;
#pragma pack(pop)

#endif
