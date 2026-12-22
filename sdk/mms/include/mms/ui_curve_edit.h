#ifndef MMS_UI_CURVE_EDIT_H
#define MMS_UI_CURVE_EDIT_H
#include "ui_curve.h"

#define MMS_UI_CURVE_EDIT_SERVICE "mms.ui.curve.edit"
#define MMS_UI_CURVE_LINKED 32u
#define MMS_UI_CURVE_AXIS_AUTO UINT32_MAX
#define MMS_UI_CURVE_CHANNEL_X 0u
#define MMS_UI_CURVE_CHANNEL_Y 1u
#define MMS_UI_CURVE_CHANNEL_Z 2u
#define MMS_UI_CURVE_CHANNEL_ROTATION 3u
#define MMS_UI_CURVE_CHANNEL_CAMERA_DISTANCE 4u
#define MMS_UI_CURVE_CHANNEL_CAMERA_FOV 5u
#define MMS_UI_CURVE_CHANNEL_CAMERA_ALL 6u
#define MMS_UI_CURVE_CHANNEL_BONE_SCALE 4u
#define MMS_UI_CURVE_CHANNEL_BONE_ALL 5u

#pragma pack(push, 8)
/* Semantic selection for parameter fields and independent curve controls.
   Copy the entire result unchanged. This snapshot has no pixel coordinates,
   geometry lease or host pointer. controls are absolute outgoing and incoming
   points. weights retain normalized distances in time from the endpoints
   before projection onto an absolute frame. startValue and endValue describe
   the interval, yMin/yMax its display range. Rate uses [0,127] on both axes.
   LINKED denotes adjacent Rate handles. FIRST_BLOCKED and SECOND_BLOCKED
   identify unavailable linked edits. A blocked edit returns UNSUPPORTED. */
typedef struct MmsUiCurveParametersV1 {
    MmsHeader h;
    uint64_t projectEpoch, sceneRevision, curveRevision;
    uint32_t mode, flags, kind, ownerSlot, channel, axis, boneIndex, selectedCount;
    double xMin, xMax, yMin, yMax, startValue, endValue;
    MmsUiGeometryPointV1 controls[2];
    double weights[2];
} MmsUiCurveParametersV1;

/* Options for the active interpolation editor. RATE requires AXIS_AUTO.
   VALUE accepts AXIS_AUTO (native default or group preview) or a concrete
   component in this channel. Axes 0..5 are XYZ, rotation XYZ. Camera axes
   6/7 are distance/FOV, bone axes 6..8 are scale XYZ. flags accepts only
   MMS_UI_CURVE_LINKED, the shared adjacent/automatic interpolation preference
   that also affects subsequent native registration and key operations. */
typedef struct MmsUiCurveOptionsV1 {
    uint32_t mode, channel, axis, flags;
} MmsUiCurveOptionsV1;

/* Readable without selected keys or a rendered plot. Copy unchanged as the
   expected state. kind is MMS_TIMELINE_CAMERA or MMS_TIMELINE_BONE. Missing
   ownerSlot and boneIndex are UINT32_MAX. axisMask describes the available
   VALUE axes of the current channel, including when the mode is RATE. */
typedef struct MmsUiCurveSettingsV1 {
    MmsHeader h;
    uint64_t projectEpoch, sceneRevision, settingsRevision;
    uint32_t kind, ownerSlot, boneIndex, axisMask;
    MmsUiCurveOptionsV1 options;
} MmsUiCurveSettingsV1;

/* mms.ui.curve.edit 1.0. UI thread. One gesture, one region, one handle.
   During a direct DOWN request capture and bind the source. On the native
   plot use mms.ui.curve.bindPointer and begin the actual hit handle. On a
   panel owned by this client, readParameters binds the selected interval
   for this DOWN only (requires ui.curve.parameters). Hit test the panel's
   own rendering and call beginDraft with that handle. Return HANDLED.
   PASS discards all requests, including the source binding. During MOVE
   supply absolute curve data, never pixels. Rate coordinates are integers
   in [0,127]. Value uses a frame within the interval and a channel value.
   The host applies the last request after each successful callback.

   During UP call updateDraft again with the final value and commitDraft.
   A successful commitDraft queues a request only. After leaving the callback
   and releasing capture the host revalidates the source and commits at most
   one history entry. Omitting the request, losing capture or failing a
   callback discards the draft. Explicit cancellation is allowed on MOVE/UP.
   readDraft returns the last applied value while live. readResult returns
   BUSY until terminal, then reports the outcome (OK includes an unchanged
   gesture, CANCELLED means discarded). Only the client's latest draft is
   retained. Errors leave outputs untouched. */
typedef struct MmsUiCurveEditApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *beginDraft)(void*, MmsHandle region, uint32_t handle, MmsHandle* draft);
    MmsResult (MMS_CALL *updateDraft)(void*, MmsHandle draft, const MmsUiGeometryPointV1* value);
    MmsResult (MMS_CALL *commitDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *cancelDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *readDraft)(void*, MmsHandle draft, MmsUiGeometryPointV1* effective);
    MmsResult (MMS_CALL *readResult)(void*, MmsHandle draft, MmsResult* outcome);
    /* These operations additionally require ui.curve.parameters.
       Preview computes the effective control for local display without
       changing the host or opening a transaction. A captured panel draft
       may preview its bound source and handle in direct pointer callbacks.
       Use updateDraft and commitDraft for that gesture. Outside a gesture,
       discard the local preview to cancel. Only a direct command of this
       client may request one apply. The host copies the request and commits
       after successful callback exit and validation. The enclosing
       mms.ui.invoke returns the final result. */
    MmsResult (MMS_CALL *readParameters)(void*, MmsUiCurveParametersV1* out);
    MmsResult (MMS_CALL *previewParameter)(void*, const MmsUiCurveParametersV1*, uint32_t handle,
        const MmsUiGeometryPointV1* requested, MmsUiGeometryPointV1* effective);
    MmsResult (MMS_CALL *applyParameter)(void*, const MmsUiCurveParametersV1*, uint32_t handle,
        const MmsUiGeometryPointV1* requested);
    /* Independent capability ui.curve.settings. One complete settings
       request OR one parameter edit per direct client command. Publication
       follows successful callback exit and a second state check. Settings
       never edit keys or add undo entries. Re-read after mms.ui.invoke. */
    MmsResult (MMS_CALL *readSettings)(void*, MmsUiCurveSettingsV1* out);
    MmsResult (MMS_CALL *applySettings)(void*, const MmsUiCurveSettingsV1* expected,
        const MmsUiCurveOptionsV1* requested);
} MmsUiCurveEditApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiCurveParametersV1) == 160 && offsetof(MmsUiCurveParametersV1, projectEpoch) == 8);
static_assert(offsetof(MmsUiCurveParametersV1, sceneRevision) == 16 && offsetof(MmsUiCurveParametersV1, curveRevision) == 24);
static_assert(offsetof(MmsUiCurveParametersV1, mode) == 32 && offsetof(MmsUiCurveParametersV1, selectedCount) == 60);
static_assert(offsetof(MmsUiCurveParametersV1, xMin) == 64 && offsetof(MmsUiCurveParametersV1, startValue) == 96);
static_assert(offsetof(MmsUiCurveParametersV1, controls) == 112 && offsetof(MmsUiCurveParametersV1, weights) == 144);
static_assert(sizeof(MmsUiCurveOptionsV1) == 16 && offsetof(MmsUiCurveOptionsV1, flags) == 12);
static_assert(sizeof(MmsUiCurveSettingsV1) == 64 && offsetof(MmsUiCurveSettingsV1, projectEpoch) == 8);
static_assert(offsetof(MmsUiCurveSettingsV1, settingsRevision) == 24 && offsetof(MmsUiCurveSettingsV1, kind) == 32);
static_assert(offsetof(MmsUiCurveSettingsV1, axisMask) == 44 && offsetof(MmsUiCurveSettingsV1, options) == 48);
static_assert(sizeof(MmsUiCurveEditApiV1) == 104 && offsetof(MmsUiCurveEditApiV1, beginDraft) == 16);
static_assert(offsetof(MmsUiCurveEditApiV1, updateDraft) == 24 && offsetof(MmsUiCurveEditApiV1, commitDraft) == 32);
static_assert(offsetof(MmsUiCurveEditApiV1, cancelDraft) == 40 && offsetof(MmsUiCurveEditApiV1, readDraft) == 48);
static_assert(offsetof(MmsUiCurveEditApiV1, readResult) == 56);
static_assert(offsetof(MmsUiCurveEditApiV1, readParameters) == 64 && offsetof(MmsUiCurveEditApiV1, previewParameter) == 72);
static_assert(offsetof(MmsUiCurveEditApiV1, applyParameter) == 80);
static_assert(offsetof(MmsUiCurveEditApiV1, readSettings) == 88 && offsetof(MmsUiCurveEditApiV1, applySettings) == 96);
#endif
#endif
