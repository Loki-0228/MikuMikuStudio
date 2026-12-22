#ifndef MMS_UI_GESTURE_H
#define MMS_UI_GESTURE_H
#include "ui_input.h"
#include "ui_pointer.h"

#define MMS_UI_GESTURE_SERVICE "mms.ui.gesture"

#define MMS_UI_GESTURE_SOURCE_TOUCH 1u
#define MMS_UI_GESTURE_SOURCE_PEN 2u
#define MMS_UI_GESTURE_SOURCE_TOUCHPAD 4u

#define MMS_UI_GESTURE_TAP 1u
#define MMS_UI_GESTURE_DOUBLE_TAP 2u
#define MMS_UI_GESTURE_LONG_PRESS 4u
#define MMS_UI_GESTURE_DRAG 8u
#define MMS_UI_GESTURE_PAN 16u
#define MMS_UI_GESTURE_PINCH 32u
#define MMS_UI_GESTURE_ROTATE 64u

#define MMS_UI_GESTURE_BEGIN 1u
#define MMS_UI_GESTURE_UPDATE 2u
#define MMS_UI_GESTURE_END 3u
#define MMS_UI_GESTURE_CANCEL 4u

#define MMS_UI_CONTACT_DOWN 1u
#define MMS_UI_CONTACT_MOVE 2u
#define MMS_UI_CONTACT_UP 3u
#define MMS_UI_CONTACT_CANCEL 4u
#define MMS_UI_CONTACT_STATIONARY 5u

#define MMS_UI_CONTACT_FIELD_PRESSURE 1u
#define MMS_UI_CONTACT_FIELD_TILT 2u
#define MMS_UI_CONTACT_FIELD_SIZE 4u
#define MMS_UI_CONTACT_PRIMARY 1u
#define MMS_UI_CONTACT_BARREL 2u
#define MMS_UI_CONTACT_ERASER 4u

#pragma pack(push, 8)
typedef struct MmsUiGestureCapsV1 {
    MmsHeader h;
    uint32_t sources, gestures, fields, maxContacts;
    uint32_t maxBindings, reserved;
} MmsUiGestureCapsV1;

/* contactId is unique within the sequence. Check fields before using pressure,
   tilt or size. A missing sample and a measured zero both have value zero. */
typedef struct MmsUiContactV1 {
    MmsHeader h;
    uint64_t contactId;
    uint32_t phase, fields;
    MmsUiGeometryPointV1 localDip, clientPx;
    float pressure, tiltXDeg, tiltYDeg, widthDip, heightDip;
    uint32_t flags;
} MmsUiContactV1;

/* contacts is a borrowed span of MmsUiContactV1 in contact order. gesture is
   zero while undecided. Pan, pinch and rotation can share a frame. Transforms
   use the current phase origin, unit scale and clockwise radians.
   TOUCHPAD offers PAN and PINCH. Contact positions and centerDip refer to
   the cursor anchor. Read cumulative motion from translationDip and scale. */
typedef struct MmsUiGestureEventV1 {
    MmsHeader h;
    MmsHandle region;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision, sequenceId, frameIndex, timeUs;
    uint32_t source, phase, gesture, cancelReason;
    MmsSpan contacts;
    MmsUiGeometryPointV1 centerDip, translationDip;
    double scale, rotationRad;
} MmsUiGestureEventV1;

/* UI thread only. The event and disposition expire on return. Return MMS_OK
   with MMS_UI_INPUT_HANDLED on BEGIN to accept, and on UPDATE to continue. */
typedef MmsResult (MMS_CALL *MmsUiGestureCallbackV1)(
    void* user, const MmsUiGestureEventV1* event, uint32_t* disposition);

typedef struct MmsUiGestureBindingV1 {
    MmsHeader h;
    MmsHandle region;
    uint32_t sources, gestures;
    void* user;
    MmsUiGestureCallbackV1 onGesture;
} MmsUiGestureBindingV1;

/* Requires ui.input and ui.gesture. Bind once per owned region. The host
   copies the descriptor. Keep user and onGesture alive until unbound.
   Updating or retiring the region also retires its binding. */
typedef struct MmsUiGestureApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *queryCaps)(void*, MmsHandle region, MmsUiGestureCapsV1* out);
    MmsResult (MMS_CALL *bind)(void*, const MmsUiGestureBindingV1*, MmsHandle* outBinding);
    MmsResult (MMS_CALL *unbind)(void*, MmsHandle binding);
    MmsResult (MMS_CALL *cancel)(void*, MmsHandle binding, uint64_t sequenceId);
} MmsUiGestureApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiGestureCapsV1) == 32 && offsetof(MmsUiGestureCapsV1, sources) == 8 &&
              offsetof(MmsUiGestureCapsV1, maxBindings) == 24);
static_assert(sizeof(MmsUiContactV1) == 80 && offsetof(MmsUiContactV1, localDip) == 24 &&
              offsetof(MmsUiContactV1, pressure) == 56);
static_assert(sizeof(MmsUiGestureEventV1) == 168 && offsetof(MmsUiGestureEventV1, geometryRevision) == 48 &&
              offsetof(MmsUiGestureEventV1, contacts) == 96 && offsetof(MmsUiGestureEventV1, scale) == 152);
static_assert(sizeof(MmsUiGestureBindingV1) == 40 && offsetof(MmsUiGestureBindingV1, onGesture) == 32);
static_assert(sizeof(MmsUiGestureApiV1) == 48 && offsetof(MmsUiGestureApiV1, queryCaps) == 16 &&
              offsetof(MmsUiGestureApiV1, bind) == 24 && offsetof(MmsUiGestureApiV1, unbind) == 32 &&
              offsetof(MmsUiGestureApiV1, cancel) == 40);
#endif
#endif
