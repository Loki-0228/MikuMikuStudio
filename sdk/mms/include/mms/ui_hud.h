#ifndef MMS_UI_HUD_H
#define MMS_UI_HUD_H
#include "ui_gesture.h"

/* Opt-in interaction for graphics drawn by the renderer or an overlay owner.
   This service does not grant render, edit or global input privileges. */
#define MMS_UI_HUD_SERVICE "mms.ui.hud"
#define MMS_UI_HUD_LEFT   1u
#define MMS_UI_HUD_RIGHT  2u
#define MMS_UI_HUD_MIDDLE 4u
#define MMS_UI_HUD_WHEEL  8u
#define MMS_UI_HUD_HOVER 16u
#define MMS_UI_HUD_ALT    8u /* modifiers, alongside MMS_UI_POINTER_* */
#define MMS_UI_HUD_PICK_MODEL 1u /* flags: request nearest model on press */
#define MMS_UI_HUD_MOUSE_WHEEL 5u
#define MMS_UI_HUD_MOUSE_HOVER 6u

#pragma pack(push, 8)
/* Read-only nearest visible CPU mesh triangle. Scene-space position and
   normal. Indices, weights and client-space projections share corner order.
   Bit i of projectedMask means projectedPx[i] is valid. */
typedef struct MmsUiHudHitV1 {
    MmsHeader h;
    MmsObjectRef model;
    uint64_t revision;
    uint32_t triangle, projectedMask, vertex[3];
    float barycentric[3], position[3], normal[3], distance, reserved;
    MmsUiGeometryPointV1 projectedPx[3];
} MmsUiHudHitV1;

/* overlay=0 means the main viewport. Otherwise use an owned detached/pet
   handle. localDip is relative to the surface, clientPx to its containing
   window. model is zero for background. model and revision refer to DOWN.
   gesture is borrowed and non-null only for touch/pen (kind=button=0).
   Mouse kind uses MMS_UI_POINTER_* or MMS_UI_HUD_MOUSE_*. Wheel is signed
   in Windows wheel units. No native input handles cross this boundary. */
typedef struct MmsUiHudEventV1 {
    MmsHeader h;
    MmsHandle binding, overlay;
    uint64_t revision, sequenceId;
    MmsObjectRef model;
    MmsUiGeometryPointV1 localDip, clientPx;
    uint32_t kind, button, modifiers, cancelReason;
    int32_t wheelX, wheelY;
    const MmsUiGestureEventV1* gesture;
} MmsUiHudEventV1;

typedef MmsResult (MMS_CALL *MmsUiHudCallbackV1)(
    void* user, const MmsUiHudEventV1* event, uint32_t* disposition);

/* Return PASS for a hole in the plugin's drawing, HANDLED on DOWN or BEGIN
   to own the sequence. Hosts apply alpha rejection before this callback.
   Higher priority runs first, ties use binding order. */
typedef struct MmsUiHudBindingV1 {
    MmsHeader h;
    MmsHandle overlay;
    uint32_t mouse, sources, gestures, flags;
    int32_t priority;
    uint32_t reserved;
    void* user;
    MmsUiHudCallbackV1 onInput;
} MmsUiHudBindingV1;

/* ui.input + ui.hud, and ui.gesture for touch/pen. queryCaps returns zero
   gesture sources if mouse is the only available input. cancel is scoped
   to an owned binding and the current nonzero sequence. UI thread only. */
typedef struct MmsUiHudApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *queryCaps)(void*, MmsHandle overlay, MmsUiGestureCapsV1* out);
    MmsResult (MMS_CALL *bind)(void*, const MmsUiHudBindingV1*, MmsHandle* out);
    MmsResult (MMS_CALL *unbind)(void*, MmsHandle binding);
    MmsResult (MMS_CALL *cancel)(void*, MmsHandle binding, uint64_t sequenceId);
    /* Main client pixels only. NOT_FOUND on background. Reads the same
       triangle as an opted-in press at this point during its callback. */
    MmsResult (MMS_CALL *pick)(void*, int32_t x, int32_t y, MmsUiHudHitV1* out);
} MmsUiHudApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiHudHitV1) == 152 && offsetof(MmsUiHudHitV1, vertex) == 48 &&
              offsetof(MmsUiHudHitV1, projectedPx) == 104);
static_assert(sizeof(MmsUiHudEventV1) == 128 && offsetof(MmsUiHudEventV1, model) == 40 &&
              offsetof(MmsUiHudEventV1, localDip) == 64 && offsetof(MmsUiHudEventV1, gesture) == 120);
static_assert(sizeof(MmsUiHudBindingV1) == 56 && offsetof(MmsUiHudBindingV1, onInput) == 48);
static_assert(sizeof(MmsUiHudApiV1) == 56 && offsetof(MmsUiHudApiV1, bind) == 24 &&
              offsetof(MmsUiHudApiV1, cancel) == 40 && offsetof(MmsUiHudApiV1, pick) == 48);
#endif
#endif
