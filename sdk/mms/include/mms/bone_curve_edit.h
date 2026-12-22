#ifndef MMS_BONE_CURVE_EDIT_H
#define MMS_BONE_CURVE_EDIT_H
#include "bone_motion_curve.h"

/* mms.animation.bone_curve 1.0. Manifest capability animation.bone_curve.edit.
   UI thread. Borrow a createSource/createSourceChannels sampling lease with
   bone channels, never a registration handle. The target need not be selected. */
#define MMS_BONE_CURVE_EDIT_SERVICE "mms.animation.bone_curve"
#define MMS_BONE_CURVE_OUTGOING 1u
#define MMS_BONE_CURVE_INCOMING 2u

#pragma pack(push, 8)
typedef struct MmsBoneCurveHandleV1 {
    MmsHeader h;
    MmsObjectRef model;
    MmsId bone;
    uint32_t axis, handle;
    int32_t firstFrame, lastFrame; /* Adjacent keys on this specific axis. */
    double frame, value; /* Absolute handle position, not normalized or snapped. */
} MmsBoneCurveHandleV1;

typedef struct MmsBoneCurvePreviewV1 {
    MmsHeader h;
    double frame, value; /* Effective point after time fitting. */
    MmsBoneCurveKeyV1 first, last;
    uint32_t changed, reserved;
} MmsBoneCurvePreviewV1;

typedef struct MmsBoneCurveEditApiV1 {
    MmsHeader h;
    void* context;
    /* Initialize out->h. Pure preview, no transaction and no scene writes.
       Discard the result to cancel. A failure preserves the caller's output. */
    MmsResult (MMS_CALL *preview)(void*, MmsHandle source, const MmsBoneCurveHandleV1* request,
        MmsBoneCurvePreviewV1* out);
    /* Resubmit the original request, not the fitted point. Revalidated and
       copied on stage. Uses the one native change slot in mms.edit. Skip a
       changed == 0 request or cancel an otherwise empty transaction. */
    MmsResult (MMS_CALL *stage)(void*, MmsHandle transaction, MmsHandle source,
        const MmsBoneCurveHandleV1* request);
} MmsBoneCurveEditApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsBoneCurveHandleV1) == 80 && offsetof(MmsBoneCurveHandleV1, frame) == 64);
static_assert(sizeof(MmsBoneCurvePreviewV1) == 144 && offsetof(MmsBoneCurvePreviewV1, first) == 24);
static_assert(sizeof(MmsBoneCurveEditApiV1) == 32 && offsetof(MmsBoneCurveEditApiV1, stage) == 24);
#endif
#endif
