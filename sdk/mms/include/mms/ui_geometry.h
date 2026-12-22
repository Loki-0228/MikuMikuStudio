#ifndef MMS_UI_GEOMETRY_H
#define MMS_UI_GEOMETRY_H
#include "refresh.h"

#define MMS_UI_GEOMETRY_SERVICE "mms.ui.geometry"
#define MMS_UI_GEOMETRY_LOCAL_DIP 1u
#define MMS_UI_GEOMETRY_CLIENT_DIP 2u
#define MMS_UI_GEOMETRY_CLIENT_PX 3u
/* Physical virtual-screen pixels (may be negative on secondary monitors). */
#define MMS_UI_GEOMETRY_SCREEN_PX 4u
#define MMS_UI_GEOMETRY_MAX_POINTS 4096u

#pragma pack(push, 8)
typedef struct MmsUiGeometryPointV1 {
    double x, y;
} MmsUiGeometryPointV1;

/* Value snapshot. Local bounds are [0,widthDip) x [0,heightDip).
   originPx is in the main window's client pixel space, including negative
   positions. Local DIP uses targetDpi. Client DIP uses clientDpi. These are
   window coordinate DPIs, without a second application zoom multiplier. */
typedef struct MmsUiGeometrySnapshotV1 {
    MmsHeader h;
    MmsHandle handle;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision;
    MmsUiGeometryPointV1 originPx;
    double widthDip, heightDip;
    uint32_t targetDpi, clientDpi;
} MmsUiGeometrySnapshotV1;

/* mms.ui.geometry 1.0. UI thread only. Read access grants no edit, focus or
   layout permissions. resolve binds the stable catalog ID to a live instance.
   acquire accepts zero for the current geometry revision. Hidden, suspended
   or empty targets are NOT_READY. Menus and unbound coordinate spaces are
   UNSUPPORTED. An old instance, epoch or nonzero revision is STALE.
   mapPoints validates the lease against the current presentation. It accepts
   finite points outside the rectangle for pointer capture, including in-place
   batches. Partial overlap is invalid. Errors leave all outputs untouched.
   Release every lease on its owning client, including after invalidation. */
typedef struct MmsUiGeometryApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *resolve)(void*, MmsString id, MmsUiTargetRefV1* out);
    MmsResult (MMS_CALL *acquire)(void*, const MmsUiTargetRefV1* target,
        uint64_t expectedGeometryRevision, MmsUiGeometrySnapshotV1* out);
    MmsResult (MMS_CALL *mapPoints)(void*, MmsHandle snapshot, uint32_t from, uint32_t to,
        const MmsUiGeometryPointV1* points, uint32_t count, MmsUiGeometryPointV1* out);
    MmsResult (MMS_CALL *releaseSnapshot)(void*, MmsHandle snapshot);
} MmsUiGeometryApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiGeometryPointV1) == 16);
static_assert(sizeof(MmsUiGeometrySnapshotV1) == 96 && offsetof(MmsUiGeometrySnapshotV1, geometryRevision) == 48);
static_assert(sizeof(MmsUiGeometryApiV1) == 48 && offsetof(MmsUiGeometryApiV1, mapPoints) == 32);
#endif
#endif
