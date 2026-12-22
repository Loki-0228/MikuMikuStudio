#ifndef MMS_LAYOUT_SESSION_H
#define MMS_LAYOUT_SESSION_H
#include "layout.h"

/* mms.ui.layout.session 1.0. All calls require the UI thread. Mutations
   require a safe point outside callbacks. Handles share the existing UI
   registry identity; no HWND or second layout tree is exposed. */
#define MMS_LAYOUT_SESSION_VISIBLE 1u
#define MMS_LAYOUT_SESSION_SIZE 2u
#define MMS_LAYOUT_SESSION_ORDER 4u
#define MMS_LAYOUT_SESSION_PARENT 8u
#define MMS_LAYOUT_SESSION_TOOLBAR 1u
#define MMS_LAYOUT_SESSION_PROPERTIES 2u
#define MMS_LAYOUT_SESSION_LEFT 4u
#define MMS_LAYOUT_SESSION_RIGHT 8u
/* Own PANELs directly under mms.workspace.tabs.extensions support visibility,
   size and order according to their capabilities. They cannot change parent. */
#define MMS_LAYOUT_SESSION_WORKSPACE 16u
#define MMS_LAYOUT_SESSION_ACTIVE 0u
#define MMS_LAYOUT_SESSION_ROLLED_BACK 1u
#define MMS_LAYOUT_SESSION_COMMITTED 2u
#define MMS_LAYOUT_SESSION_REVOKED 3u
/* Cumulative reasons: a partial takeover leaves the session active. */
#define MMS_LAYOUT_SESSION_PERSISTENT_EDIT 1u
#define MMS_LAYOUT_SESSION_TARGET_CHANGED 2u
#define MMS_LAYOUT_SESSION_HOST_INTERACTION 4u
#define MMS_LAYOUT_SESSION_STOPPING 8u
#define MMS_LAYOUT_SESSION_REVISION_EXHAUSTED 16u
#pragma pack(push, 8)
typedef struct MmsUiLayoutSessionCapsV1 {
    MmsHeader h;
    uint32_t fields, mounts, maxTargets, maxSessionsPerPlugin, maxSessionsGlobal, reserved;
} MmsUiLayoutSessionCapsV1;
typedef struct MmsUiLayoutSessionTargetInfoV1 {
    MmsHeader h;
    MmsHandle element;
    uint32_t fields, mount;
} MmsUiLayoutSessionTargetInfoV1;
typedef struct MmsUiLayoutSessionTargetV1 {
    MmsHeader h;
    MmsHandle element;
    uint32_t fields, reserved;
    MmsHandle parent;
} MmsUiLayoutSessionTargetV1;
typedef struct MmsUiLayoutSessionValueV1 {
    MmsHeader h;
    MmsHandle element;
    uint32_t fields, visible;
    float width, height;
    int32_t order;
    uint32_t reserved;
    MmsHandle parent;
} MmsUiLayoutSessionValueV1;
typedef struct MmsUiLayoutSessionInfoV1 {
    MmsHeader h;
    uint64_t revision;
    uint32_t state, reasons, targetCount, activeTargetCount;
} MmsUiLayoutSessionInfoV1;
/* Unified 1.0 table. Ex entries are aliases using the same session, target
   and value records. Arrays specify recordVersion=1 and exact stride. */
typedef struct MmsUiLayoutSessionApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *queryCapabilities)(void*, MmsUiLayoutSessionCapsV1*);
    MmsResult (MMS_CALL *queryTarget)(void*, MmsHandle, MmsUiLayoutSessionTargetInfoV1*);
    MmsResult (MMS_CALL *begin)(void*, MmsSpan targets, MmsHandle*);
    MmsResult (MMS_CALL *apply)(void*, MmsHandle, uint64_t revision, MmsSpan values);
    MmsResult (MMS_CALL *query)(void*, MmsHandle, MmsUiLayoutSessionInfoV1*);
    MmsResult (MMS_CALL *queryClaim)(void*, MmsHandle, uint64_t revision, uint32_t index, MmsUiLayoutSessionTargetV1*);
    MmsResult (MMS_CALL *rollback)(void*, MmsHandle, uint64_t revision);
    MmsResult (MMS_CALL *commit)(void*, MmsHandle, uint64_t revision);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *queryCapabilitiesEx)(void*, MmsUiLayoutSessionCapsV1*);
    MmsResult (MMS_CALL *queryTargetEx)(void*, MmsHandle, MmsUiLayoutSessionTargetInfoV1*);
    MmsResult (MMS_CALL *beginEx)(void*, MmsSpan, MmsHandle*);
    MmsResult (MMS_CALL *applyEx)(void*, MmsHandle, uint64_t, MmsSpan);
    MmsResult (MMS_CALL *queryClaimEx)(void*, MmsHandle, uint64_t, uint32_t, MmsUiLayoutSessionTargetV1*);
} MmsUiLayoutSessionApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiLayoutSessionCapsV1)==32, "layout session caps");
static_assert(sizeof(MmsUiLayoutSessionTargetInfoV1)==24, "layout session target info");
static_assert(sizeof(MmsUiLayoutSessionTargetV1)==32, "layout session target");
static_assert(sizeof(MmsUiLayoutSessionValueV1)==48, "layout session value");
static_assert(sizeof(MmsUiLayoutSessionInfoV1)==32, "layout session info");
static_assert(sizeof(MmsUiLayoutSessionApiV1)==128, "layout session service");
#endif
#endif
