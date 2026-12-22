#ifndef MMS_BONE_MOTION_CURVE_H
#define MMS_BONE_MOTION_CURVE_H
#include "evaluation.h"

/* mms.scene.evaluate 1.0, queryData on a createBoneMotionSource lease.
   objectIndex is the flat index passed to readBoneMotionKeys. A negative
   destination without a Value override succeeds with both masks clear.
   Nonnegative keys and complete independent tracks return MMS_E_UNSUPPORTED.
   Out-of-range indices return MMS_E_NOT_FOUND. Probe with NULL, 0 or pass
   exactly sizeof(MmsSignedBoneValuesV1) with a matching 1.0 header. */
#define MMS_EVALUATION_DATA_SIGNED_BONE_VALUES "mms.bone.motion.signed.values"
#define MMS_SIGNED_BONE_VALUE_X 1u
#define MMS_SIGNED_BONE_VALUE_Y 2u
#define MMS_SIGNED_BONE_VALUE_Z 4u

/* Nonnegative free curves: query the SAME createSource or
   createSourceChannels (BONE_CHANNELS) lease used by sampleBone.
   objectIndex is a boneAt index, never a registration or frame number.
   A native-only bone has zero flags/counts and no key pages. */
#define MMS_EVALUATION_DATA_BONE_CURVES "mms.bone.curves"
#define MMS_EVALUATION_DATA_BONE_CURVE_KEYS "mms.bone.curves.keys"
#define MMS_BONE_CURVE_AUTHORED 1u
#define MMS_BONE_CURVE_QUATERNION 2u
/* A discrete axis holds its preceding value regardless of the stored
   per-key interpolation. Extract its XYZ bitset from info.flags. */
#define MMS_BONE_CURVE_DISCRETE_SHIFT 8u
#define MMS_BONE_CURVE_DISCRETE_MASK (0x1ffu << MMS_BONE_CURVE_DISCRETE_SHIFT)
#define MMS_BONE_CURVE_AXIS_COUNT 9u
#define MMS_BONE_CURVE_PAGE_SIZE 32u
#define MMS_BONE_CURVE_LINEAR 0u
#define MMS_BONE_CURVE_STEP 1u
#define MMS_BONE_CURVE_BEZIER 2u
#define MMS_BONE_TANGENT_FREE 0u
#define MMS_BONE_TANGENT_ALIGNED 1u
#define MMS_BONE_TANGENT_FLAT 2u
#define MMS_BONE_TANGENT_LINEAR 3u
#define MMS_BONE_TANGENT_AUTOMATIC 4u

#pragma pack(push, 8)
typedef struct MmsBoneCurveInfoV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t flags;
    /* Translation XYZ, Euler XYZ (degrees), scale row lengths XYZ. */
    uint32_t keyCounts[MMS_BONE_CURVE_AXIS_COUNT];
} MmsBoneCurveInfoV1;

typedef struct MmsBoneCurveKeyV1 {
    int32_t frame;
    uint32_t interpolation; /* Incoming interval. */
    uint32_t tangent, reserved;
    double value, inSlope, outSlope, inWeight, outWeight;
} MmsBoneCurveKeyV1;

/* Initialize h, bone (from boneAt or the info query), axis and firstKey.
   The index is relative to this axis only. Returns up to PAGE_SIZE rows.
   firstKey == totalKeys is an empty success. Unused rows are zero.
   Both queries support NULL, 0 probes. Failures leave output intact. */
typedef struct MmsBoneCurvePageV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t axis, firstKey, keyCount, totalKeys;
    MmsBoneCurveKeyV1 keys[MMS_BONE_CURVE_PAGE_SIZE];
} MmsBoneCurvePageV1;

/* Exact stored incoming Bezier segment. Weights are fractions of duration,
   slopes are translation units per frame. Dormant endpoints are preserved. */
typedef struct MmsSignedBoneValueAxisV1 {
    int32_t firstFrame, lastFrame;
    double startValue, endValue;
    double outWeight, outSlope, inWeight, inSlope;
} MmsSignedBoneValueAxisV1;

typedef struct MmsSignedBoneValuesV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t keyIndex;
    int32_t frame;
    uint32_t storedAxes;
    uint32_t activeAxes; /* Subset matching adjacent frames and both values. */
    MmsSignedBoneValueAxisV1 axes[3]; /* X, Y, Z. Absent lanes are zero. */
} MmsSignedBoneValuesV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsBoneCurveInfoV1) == 64 && sizeof(MmsBoneCurveKeyV1) == 56 &&
    sizeof(MmsBoneCurvePageV1) == 1832 && offsetof(MmsBoneCurvePageV1, keys) == 40,
    "MMS bone sampling curves 1.0");
static_assert(sizeof(MmsSignedBoneValueAxisV1) == 56 && sizeof(MmsSignedBoneValuesV1) == 208 &&
    offsetof(MmsSignedBoneValuesV1, axes) == 40, "MMS signed bone Value query 1.0");
#endif
#endif
