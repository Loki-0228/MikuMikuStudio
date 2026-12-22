#ifndef MMS_UI_POINTER_H
#define MMS_UI_POINTER_H
#include "plugin.h"

#define MMS_UI_POINTER_SERVICE "mms.ui.pointer"

#pragma pack(push, 8)
/* The editor's retained sample and drag delta baseline, in signed client
   pixels of the editor window processing input. Either pair can stay at a
   gesture anchor or be rebased on a window transition. They may be zero
   before the first sample. There is no implied target or geometry lease.
   Use mms.ui.input events for live, target-relative pointer positions. */
typedef struct MmsUiPointerStateV1 {
    MmsHeader h;
    int32_t xPx, yPx, previousXPx, previousYPx;
} MmsUiPointerStateV1;

/* mms.ui.pointer 1.0. UI thread only. A read copies both pairs together,
   without polling the OS or registering a listener. It grants no input,
   capture or editing rights. Initialize out->h. Errors leave out unchanged.
   acquireViewportLock/releaseViewportLock provide an explicit, lease-backed
   viewport interaction lock for plugins that require exclusive input; normal
   host dialogs leave the viewport interactive. */
typedef struct MmsUiPointerApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readState)(void*, MmsUiPointerStateV1* out);
    MmsResult (MMS_CALL *acquireViewportLock)(void*, MmsHandle* outLock);
    MmsResult (MMS_CALL *releaseViewportLock)(void*, MmsHandle lock);
} MmsUiPointerApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiPointerStateV1) == 24 && offsetof(MmsUiPointerStateV1, xPx) == 8 &&
              offsetof(MmsUiPointerStateV1, previousXPx) == 16);
static_assert(sizeof(MmsUiPointerApiV1) == 40 && offsetof(MmsUiPointerApiV1, readState) == 16 &&
              offsetof(MmsUiPointerApiV1, acquireViewportLock) == 24 &&
              offsetof(MmsUiPointerApiV1, releaseViewportLock) == 32);
#endif
#endif
