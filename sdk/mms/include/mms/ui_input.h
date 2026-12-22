#ifndef MMS_UI_INPUT_H
#define MMS_UI_INPUT_H
#include "ui_geometry.h"

#define MMS_UI_INPUT_SERVICE "mms.ui.input"
#define MMS_UI_INPUT_PASS 0u
#define MMS_UI_INPUT_HANDLED 1u
#define MMS_UI_POINTER_DOWN 1u
#define MMS_UI_POINTER_MOVE 2u
#define MMS_UI_POINTER_UP 3u
#define MMS_UI_POINTER_CANCEL 4u
#define MMS_UI_POINTER_SHIFT 1u
#define MMS_UI_POINTER_CONTROL 2u
#define MMS_UI_POINTER_DOUBLE 4u
#define MMS_UI_CANCEL_ESCAPE 1u
#define MMS_UI_CANCEL_CAPTURE 2u
#define MMS_UI_CANCEL_FOCUS 3u
#define MMS_UI_CANCEL_HIDDEN 4u
#define MMS_UI_CANCEL_STALE 5u
#define MMS_UI_CANCEL_STOPPING 6u
#define MMS_UI_CANCEL_RELEASE 7u
#define MMS_UI_CANCEL_HOST 8u
#define MMS_UI_CANCEL_ERROR 9u
#pragma pack(push, 8)
/* Primary pointer events are synchronous UI-thread notifications. The event
   and disposition pointer are borrowed for the duration of the call only.
   localDip is relative to the component, including outside it under capture.
   CANCEL reports the last point in the original geometry. */
typedef struct MmsUiPointerEventV1 {
    MmsHeader h;
    MmsHandle region;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision;
    MmsUiGeometryPointV1 localDip, clientPx;
    uint32_t kind, modifiers, cancelReason, reserved;
} MmsUiPointerEventV1;

typedef MmsResult (MMS_CALL *MmsUiPointerCallbackV1)(
    void* user, const MmsUiPointerEventV1* event, uint32_t* disposition);

/* Local DIP half-open rectangle entirely within an enabled host input target.
   A geometry read alone does not grant input access. A stale region is inert
   until updated with an exact current instance and geometry revision. */
typedef struct MmsUiInputRegionV1 {
    MmsHeader h;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision;
    double x, y, width, height;
    void* user;
    MmsUiPointerCallbackV1 onPointer;
} MmsUiInputRegionV1;

/* mms.ui.input 1.0. Regions are tried in registration order until HANDLED.
   Request capture or host focus during DOWN only. Both are staged and take
   effect only for a successful HANDLED response. Without a capture request,
   HANDLED consumes the click but sends no subsequent drag callbacks.
   With capture, UP completes the gesture. releasePointer cancels a live
   capture. Region mutations are forbidden inside callbacks. Unregistering
   or retiring an active region cancels it before the callback is forgotten.
   Scene edits require separate authorized commands outside the callback. */
typedef struct MmsUiInputApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *registerRegion)(void*, const MmsUiInputRegionV1*, MmsHandle*);
    MmsResult (MMS_CALL *updateRegion)(void*, MmsHandle, const MmsUiInputRegionV1*);
    MmsResult (MMS_CALL *unregisterRegion)(void*, MmsHandle);
    MmsResult (MMS_CALL *capturePointer)(void*, MmsHandle);
    MmsResult (MMS_CALL *releasePointer)(void*, MmsHandle);
    MmsResult (MMS_CALL *requestFocus)(void*, MmsHandle);
    /* Before changing local rows, scroll or scale without resizing an owned
       panel, retire its exact mapping. Invalidates all regions and geometry
       snapshots for this revision and cancels its active gesture. Reacquire
       geometry and update regions outside callbacks. Defer changes on BUSY. */
    MmsResult (MMS_CALL *invalidatePanelMapping)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision);
} MmsUiInputApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiPointerEventV1) == 104 && offsetof(MmsUiPointerEventV1, kind) == 88);
static_assert(sizeof(MmsUiInputRegionV1) == 96 && offsetof(MmsUiInputRegionV1, onPointer) == 88);
static_assert(sizeof(MmsUiInputApiV1) == 72 && offsetof(MmsUiInputApiV1, capturePointer) == 40);
static_assert(offsetof(MmsUiInputApiV1, invalidatePanelMapping) == 64);
#endif
#endif
