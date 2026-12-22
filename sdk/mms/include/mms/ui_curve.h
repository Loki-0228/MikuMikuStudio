#ifndef MMS_UI_CURVE_H
#define MMS_UI_CURVE_H
#include "ui_geometry.h"
#include "timeline.h"

#define MMS_UI_CURVE_SERVICE "mms.ui.curve"
#define MMS_UI_CURVE_RATE 1u
#define MMS_UI_CURVE_VALUE 2u
#define MMS_UI_CURVE_EDITABLE 1u
#define MMS_UI_CURVE_CONTROLS 2u
#define MMS_UI_CURVE_LINEAR 4u
#define MMS_UI_CURVE_STEP 8u
#define MMS_UI_CURVE_PREVIEW 16u
/* A blocked handle remains readable and hittable. Moving it with the
   current link setting would overwrite an incompatible adjacent curve.
   Applies to both curve views and parameter snapshots. */
#define MMS_UI_CURVE_FIRST_BLOCKED 64u
#define MMS_UI_CURVE_SECOND_BLOCKED 128u
#define MMS_UI_CURVE_NONE 0u
#define MMS_UI_CURVE_FIRST 1u
#define MMS_UI_CURVE_SECOND 2u
#define MMS_UI_RATE_UNIFORM 1u
#define MMS_UI_RATE_HAS_COPY 2u

#pragma pack(push, 8)
typedef struct MmsUiCurveControlV1 {
    MmsUiGeometryPointV1 localDip, value;
} MmsUiCurveControlV1;

/* Copyable snapshot of the native interpolation plot. RATE uses [0,127]
   on both axes with Y increasing upwards. VALUE uses frame and channel
   value, including fractional frames and the displayed range padding.
   kind is MMS_TIMELINE_CAMERA or MMS_TIMELINE_BONE. channel is the selector
   index (XYZ, rotation, then camera distance/FOV/all or bone scale/all).
   VALUE axis is the concrete component (XYZ, rotation XYZ, then distance
   and FOV or scale XYZ). RATE may span multiple bones and axes. Unspecified
   axis, ownerSlot or boneIndex is UINT32_MAX. controls are valid only with
   CONTROLS, ordered outgoing then incoming. Check FIRST_BLOCKED and
   SECOND_BLOCKED separately. EDITABLE grants no write access. */
typedef struct MmsUiCurveViewV1 {
    MmsHeader h;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision, curveRevision;
    uint32_t mode, flags, kind, ownerSlot, channel, axis, boneIndex, selectedCount;
    double xMin, xMax, yMin, yMax;
    MmsUiCurveControlV1 controls[2];
} MmsUiCurveViewV1;

/* handle is NONE, FIRST or SECOND. value is the pointer's position in
   curve space, not the unrounded data of the nearby handle. On the value
   plot the margins extrapolate beyond the displayed axis bounds. */
typedef struct MmsUiCurveHitV1 {
    MmsHeader h;
    uint32_t handle, reserved;
    MmsUiGeometryPointV1 value;
} MmsUiCurveHitV1;

/* One native rate curve in control order, with Y increasing upwards.
   This snapshot retains the last drawn controls when UNIFORM is clear.
   dragHandle describes a native rate drag only (NONE, FIRST or SECOND).
   The six copied lanes are independent of the current selection, including
   unused bytes. HAS_COPY indicates an initialized first lane. Retained bytes
   do not imply a current hit, a writable channel or a project edit. */
typedef struct MmsUiRateBytesV1 {
    uint8_t x1, y1, x2, y2;
} MmsUiRateBytesV1;
typedef struct MmsUiCurveRateStateV1 {
    MmsHeader h;
    uint32_t flags, dragHandle;
    MmsUiRateBytesV1 controls, clipboard[6];
    uint32_t reserved;
} MmsUiCurveRateStateV1;

/* mms.ui.curve 1.0. UI thread only. Initialize output headers and use the
   exact geometry revision. Reuse the unchanged view until STALE. Mixed
   curves or missing intervals are NOT_READY. Outside the component or the
   supported inverse domain returns NOT_FOUND. Failures preserve outputs.
   During DOWN, bindPointer guards one input gesture against curve changes.
   A second binding returns CONFLICT. Request capture via mms.ui.input.
   This service never authorizes or commits a scene edit. */
typedef struct MmsUiCurveApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readView)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision,
        MmsUiCurveViewV1* out);
    MmsResult (MMS_CALL *hitTest)(void*, const MmsUiCurveViewV1*,
        const MmsUiGeometryPointV1* localDip, MmsUiCurveHitV1* out);
    MmsResult (MMS_CALL *locate)(void*, const MmsUiCurveViewV1*,
        const MmsUiGeometryPointV1* value, MmsUiGeometryPointV1* localDip);
    MmsResult (MMS_CALL *bindPointer)(void*, const MmsUiCurveViewV1*, MmsHandle region);
    /* UI thread. No visible plot or input grant required. Output by value. */
    MmsResult (MMS_CALL *readRateState)(void*, MmsUiCurveRateStateV1* out);
} MmsUiCurveApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiCurveControlV1) == 32 && offsetof(MmsUiCurveControlV1, value) == 16);
static_assert(sizeof(MmsUiCurveViewV1) == 184 && offsetof(MmsUiCurveViewV1, controls) == 120);
static_assert(sizeof(MmsUiCurveHitV1) == 32 && offsetof(MmsUiCurveHitV1, value) == 16);
static_assert(sizeof(MmsUiRateBytesV1) == 4 && offsetof(MmsUiRateBytesV1, y2) == 3);
static_assert(sizeof(MmsUiCurveRateStateV1) == 48 && offsetof(MmsUiCurveRateStateV1, controls) == 16);
static_assert(offsetof(MmsUiCurveRateStateV1, clipboard) == 20 && offsetof(MmsUiCurveRateStateV1, reserved) == 44);
static_assert(sizeof(MmsUiCurveApiV1) == 56 && offsetof(MmsUiCurveApiV1, bindPointer) == 40);
static_assert(offsetof(MmsUiCurveApiV1, readRateState) == 48);
#endif
#endif
