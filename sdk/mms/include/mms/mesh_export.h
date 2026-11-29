#ifndef MMS_MESH_EXPORT_H
#define MMS_MESH_EXPORT_H
#include <mms/plugin.h>

#define MMS_MESH_EXPORT_SERVICE "mms.mesh.export"
#define MMS_MESH_EXPORT_ALEMBIC 1u
#define MMS_MESH_EXPORT_FRAME_PROVIDER 2u
#define MMS_MESH_EXPORT_JOBS 4u
#define MMS_MESH_EXPORT_PHYSICS_JOBS 8u
#define MMS_MESH_EXPORT_PROJECT_CACHE 16u
#define MMS_MESH_EXPORT_ACCESSORY_CACHE 32u
#define MMS_MESH_EXPORT_PLAYBACK_CACHE 64u
#define MMS_MESH_PROJECT_CACHE_MAX_ACCESSORIES 32u
#define MMS_MESH_PROJECT_CACHE_MAX_BYTES (64u * 1024u * 1024u)
#define MMS_MESH_PROJECT_CACHE_MAX_CANDIDATES 8u
#define MMS_MESH_EXPORT_MAX_CLIENT_JOBS 8u
#define MMS_MESH_EXPORT_REPLACE 1u

#define MMS_MESH_EXPORT_QUEUED 0u
#define MMS_MESH_EXPORT_RUNNING 1u
#define MMS_MESH_EXPORT_PUBLISHING 2u
#define MMS_MESH_EXPORT_SUCCEEDED 3u
#define MMS_MESH_EXPORT_CANCELLED 4u
#define MMS_MESH_EXPORT_FAILED 5u
#define MMS_MESH_EXPORT_CANCEL_REQUESTED 1u

#pragma pack(push, 8)
typedef struct MmsMeshExportCapsV1 {
    MmsHeader h;
    uint32_t flags, maxSamples;
    uint64_t maxWorkspaceBytes;
} MmsMeshExportCapsV1;

typedef struct MmsAlembicExportV1 {
    MmsHeader h;
    MmsHandle source;            /* Owned frozen mesh scene source. */
    MmsString destination;       /* Absolute UTF-8 path with .abc extension. */
    MmsSpan modelIndices;        /* uint32_t, recordVersion 1. Empty selects all. */
    int32_t firstFrame;          /* On the native 30 fps timeline. */
    uint32_t sampleCount, samplesPerSecond, flags;
    uint64_t maxWorkspaceBytes;  /* Zero selects the service limit. */
} MmsAlembicExportV1;

typedef struct MmsMeshExportCallbacksV1 {
    MmsHeader h;
    void* user;
    MmsResult (MMS_CALL *progress)(void* user, uint32_t completed, uint32_t total);
    MmsResult (MMS_CALL *frame)(void* user, MmsTime time, MmsHandle* frame);
} MmsMeshExportCallbacksV1;

typedef struct MmsMeshExportResultV1 {
    MmsHeader h;
    uint32_t samples, meshes;
} MmsMeshExportResultV1;

typedef struct MmsMeshExportJobInfoV1 {
    MmsHeader h;
    uint32_t state, completed, total, meshes;
    MmsResult result; /* MMS_E_BUSY until terminal. */
    uint32_t flags;
} MmsMeshExportJobInfoV1;

typedef struct MmsSimulatedAlembicExportV1 {
    MmsHeader h;
    MmsHandle domain; /* Owned project domain from mms.physics.simulation. */
    uint32_t initialState; /* MMS_PHYSICS_SIMULATION_COMMITTED or _STAGED. */
    uint32_t preRollFrames; /* Starting state is at firstFrame minus preRollFrames. */
    MmsAlembicExportV1 exportRequest;
} MmsSimulatedAlembicExportV1;

typedef struct MmsProjectMeshCacheRequestV1 {
    MmsHeader h;
    MmsHandle source, domain; /* Zero domain uses the frozen mesh without simulation. */
    MmsSpan modelIndices; /* uint32_t, recordVersion 1. Empty selects all mesh models. */
    int32_t firstFrame, lastFrame; /* Inclusive nonnegative range on the 30 fps timeline. */
    uint32_t samplesPerSecond, preRollFrames, initialState, reserved;
    uint64_t maxWorkspaceBytes;
} MmsProjectMeshCacheRequestV1;

typedef struct MmsAccessoryProjectMeshCacheRequestV1 {
    MmsHeader h;
    MmsHandle scene; /* Frozen scene source for attachment evaluation. */
    MmsSpan accessorySources; /* Owned accessory mesh source handles, recordVersion 1. */
    int32_t firstFrame, lastFrame;
    uint32_t samplesPerSecond, reserved;
    uint64_t maxWorkspaceBytes;
} MmsAccessoryProjectMeshCacheRequestV1;

typedef struct MmsPlaybackProjectMeshCacheRequestV1 {
    MmsHeader h;
    MmsHandle source; /* Mesh scene source from the current project revision. */
    MmsSpan modelIndices; /* uint32_t, recordVersion 1. Empty selects all mesh models. */
    int32_t firstFrame, lastFrame;
    uint32_t samplesPerSecond, maxSimulationTicks;
    uint64_t maxWorkspaceBytes;
} MmsPlaybackProjectMeshCacheRequestV1;

/* Unified V1.0 mesh export & project cache service table. */
typedef struct MmsMeshExportApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsMeshExportCapsV1*);
    MmsResult (MMS_CALL *writeAlembic)(void*, const MmsAlembicExportV1*,
        const MmsMeshExportCallbacksV1*, MmsMeshExportResultV1*);
    MmsResult (MMS_CALL *submitAlembic)(void*, const MmsAlembicExportV1*, MmsHandle* job);
    MmsResult (MMS_CALL *queryJob)(void*, MmsHandle job, MmsMeshExportJobInfoV1*);
    MmsResult (MMS_CALL *cancelJob)(void*, MmsHandle job);
    MmsResult (MMS_CALL *releaseJob)(void*, MmsHandle job);
    MmsResult (MMS_CALL *submitPhysicsAlembic)(void*, const MmsSimulatedAlembicExportV1*, MmsHandle* job);
    MmsResult (MMS_CALL *submitProjectCache)(void*, const MmsProjectMeshCacheRequestV1*, MmsHandle* job);
    MmsResult (MMS_CALL *publishProjectCache)(void*, MmsHandle job);
    MmsResult (MMS_CALL *submitAccessoryProjectCache)(void*, const MmsAccessoryProjectMeshCacheRequestV1*, MmsHandle* job);
    MmsResult (MMS_CALL *preparePlaybackProjectCache)(void*, const MmsPlaybackProjectMeshCacheRequestV1*, MmsHandle* job);
} MmsMeshExportApiV1;
#pragma pack(pop)
#endif
