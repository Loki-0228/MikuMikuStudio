#ifndef MMS_EVALUATION_H
#define MMS_EVALUATION_H
#include "plugin.h"
#include "scene.h"

/* mms.scene.evaluate 1.0 (unified flattened ABI). */
#define MMS_EVALUATION_CAP_BONE_CHANNELS 1u
#define MMS_EVALUATION_CAP_MORPH_WEIGHTS 2u
#define MMS_EVALUATION_CAP_DISPLAY 4u
#define MMS_EVALUATION_CAP_ACCESSORY_MOTION 128u
#define MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM 256u
#define MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE 512u
#define MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE 1024u
#define MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE 2048u
#define MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE 4096u
#define MMS_EVALUATION_CAP_IMPULSE_INPUTS 8192u
#define MMS_EVALUATION_CAP_BONE_MOTION_BATCH 16384u
#define MMS_EVALUATION_CAP_SIGNED_BONE_MOTION_BATCH 32768u
#define MMS_EVALUATION_CAP_ACCESSORY_MESH 65536u

#define MMS_EVALUATION_SELECTOR_GLOBAL 1u
#define MMS_EVALUATION_PARENT_ACTIVE 1u
#define MMS_EVALUATION_BONE_LOCAL 1u
#define MMS_EVALUATION_BONE_EXTERNAL_PARENT 2u
#define MMS_EVALUATION_BONE_DERIVED 4u
#define MMS_EVALUATION_PHYSICS_DISABLED 1u

#define MMS_EVALUATION_PARENT_INHERIT 0u
#define MMS_EVALUATION_PARENT_MODEL 1u
#define MMS_EVALUATION_PARENT_GROUND 2u

#define MMS_EVALUATION_SCENE_SKELETON 1u
#define MMS_EVALUATION_SCENE_VISIBILITY_VALID 1u

#define MMS_EVALUATION_MESH_TOPOLOGY 1u
#define MMS_EVALUATION_MESH_CPU_VERTICES 2u

#define MMS_EVALUATION_MATERIAL_CAP_CPU_VALUES 1u
#define MMS_EVALUATION_MATERIAL_CAP_PMD 2u
#define MMS_EVALUATION_MATERIAL_CAP_PMX 4u
#define MMS_EVALUATION_MATERIAL_FORMAT_PMD 1u
#define MMS_EVALUATION_MATERIAL_FORMAT_PMX 2u

#define MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS 1u

#define MMS_MOTION_ACTIVE_MODEL 1u
#define MMS_MOTION_BONE_SELECTED 1u
#define MMS_MOTION_KEY_SELECTED 1u
#define MMS_MOTION_KEY_NATIVE_CONTROLS 2u
#define MMS_MOTION_KEY_PHYSICS_KNOWN 4u
#define MMS_MOTION_KEY_PHYSICS_DISABLED 8u
#define MMS_MOTION_MAX_KEYS_PER_READ 4096u
#define MMS_MOTION_MAX_KEYS_PER_WRITE 65536u
#define MMS_MOTION_MORPH_SELECTED 1u
#define MMS_MOTION_MORPH_BASE 2u

#define MMS_CAMERA_MOTION_ACTIVE_CAMERA 1u
#define MMS_CAMERA_MOTION_CURVE_OVERRIDE 2u
#define MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE 16u
#define MMS_CAMERA_MOTION_PARENT_NONE 0u
#define MMS_CAMERA_MOTION_PARENT_BONE 1u
#define MMS_CAMERA_MOTION_PARENT_UNRESOLVED 2u
#define MMS_CAMERA_CURVE_X 0u
#define MMS_CAMERA_CURVE_Y 1u
#define MMS_CAMERA_CURVE_Z 2u
#define MMS_CAMERA_CURVE_RX 3u
#define MMS_CAMERA_CURVE_RY 4u
#define MMS_CAMERA_CURVE_RZ 5u
#define MMS_CAMERA_CURVE_DISTANCE 6u
#define MMS_CAMERA_CURVE_FOV 7u
#define MMS_CAMERA_CURVE_ORTHOGRAPHIC 8u
#define MMS_CAMERA_CURVE_LINEAR 0u
#define MMS_CAMERA_CURVE_STEP 1u
#define MMS_CAMERA_CURVE_BEZIER 2u
#define MMS_CAMERA_CURVE_REMOVE 1u
#define MMS_CAMERA_CURVE_MAX_EDITS 256u
#define MMS_CAMERA_CURVE_MAX_POINTS 65536u

#define MMS_EVALUATION_SIGNED_SCENE_SKELETON   0u
#define MMS_EVALUATION_SIGNED_SCENE_MESH       1u
#define MMS_EVALUATION_SIGNED_SCENE_MATERIALS  2u
#define MMS_EVALUATION_SIGNED_SCENE_REFERENCES 3u

#define MMS_ENVIRONMENT_LIGHT 0u
#define MMS_ENVIRONMENT_SHADOW 1u
#define MMS_ENVIRONMENT_GRAVITY 2u
#define MMS_ENVIRONMENT_KEY_AUTHORED 16u
#define MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW 1u
#define MMS_ENVIRONMENT_CURVE_LEGACY 0u
#define MMS_ENVIRONMENT_CURVE_NATIVE 1u
#define MMS_ENVIRONMENT_CURVE_AUTHORED 2u
#define MMS_ENVIRONMENT_CURVE_LINEAR 0u
#define MMS_ENVIRONMENT_CURVE_STEP 1u
#define MMS_ENVIRONMENT_CURVE_BEZIER 2u
#define MMS_ENVIRONMENT_CURVE_MAX_EDITS 256u
#define MMS_ENVIRONMENT_CURVE_MAX_POINTS 65536u
#define MMS_ENVIRONMENT_CURVE_REMOVE 1u

#define MMS_ACCESSORY_MOTION_PARENT_NONE 0u
#define MMS_ACCESSORY_MOTION_PARENT_BONE 1u
#define MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED 2u
#define MMS_ACCESSORY_CURVE_LEGACY 0u
#define MMS_ACCESSORY_CURVE_NATIVE 1u
#define MMS_ACCESSORY_CURVE_AUTHORED 2u
#define MMS_ACCESSORY_CURVE_MAX_EDITS 256u
#define MMS_ACCESSORY_CURVE_MAX_POINTS 65536u
#define MMS_ACCESSORY_POSITIVE_CURVE_REMOVE 1u

#define MMS_EVALUATION_IMPULSE_LOCAL 1u
#define MMS_EVALUATION_IMPULSE_RESET 2u
#define MMS_BONE_MOTION_BATCH_MAX_MODELS 128u
#define MMS_ACCESSORY_MESH_VISIBLE 1u

#pragma pack(push, 8)
typedef struct MmsEvaluationCapsV1 {
    MmsHeader h;
    uint32_t flags, maxSources;
    uint64_t maxSourceBytes, maxClientBytes, maxTotalBytes;
} MmsEvaluationCapsV1;

typedef struct MmsEvaluationSourceQueryV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t maxRetainedBytes;
    uint32_t flags, reserved;
} MmsEvaluationSourceQueryV1;

/* Unified V1.0 source info (bones, morphs, IK chains, external-parent selectors). */
typedef struct MmsEvaluationSourceInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, hostRevision, retainedBytes;
    uint32_t boneCount, flags;
    uint32_t morphCount, reserved;
    uint32_t ikCount, selectorCount;
} MmsEvaluationSourceInfoV1;

typedef struct MmsEvaluationBoneV1 {
    MmsHeader h;
    MmsId id;
    uint32_t flags, reserved;
} MmsEvaluationBoneV1;

typedef struct MmsBoneChannelsV1 {
    MmsHeader h;
    float position[3], rotation[4], scale[9];
    uint32_t flags, reserved;
} MmsBoneChannelsV1;

typedef struct MmsEvaluationMorphV1 {
    MmsHeader h;
    MmsId id;
    uint32_t kind, flags;
} MmsEvaluationMorphV1;

typedef struct MmsMorphWeightV1 {
    MmsHeader h;
    float value;
    uint32_t reserved;
} MmsMorphWeightV1;

typedef struct MmsEvaluationIkV1 {
    MmsHeader h;
    MmsId bone;
} MmsEvaluationIkV1;

typedef struct MmsEvaluationSelectorV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t flags, reserved;
} MmsEvaluationSelectorV1;

typedef struct MmsDisplayStateV1 {
    MmsHeader h;
    uint32_t visible, reserved;
} MmsDisplayStateV1;

typedef struct MmsIkStateV1 {
    MmsHeader h;
    uint32_t enabled, reserved;
} MmsIkStateV1;

typedef struct MmsParentSelectionV1 {
    MmsHeader h;
    MmsObjectRef target;
    MmsId bone;
    uint32_t windowStart, windowEnd;
    uint32_t flags, reserved;
} MmsParentSelectionV1;

typedef struct MmsParentStateV1 {
    MmsHeader h;
    MmsObjectRef target;
    MmsId bone;
    uint32_t windowStart, windowEnd;
    uint32_t kind, reserved;
} MmsParentStateV1;

typedef struct MmsEvaluationSceneCapsV1 {
    MmsHeader h;
    uint64_t maxSourceBytes, maxFrameBytes, maxClientBytes, maxTotalBytes;
    uint64_t maxWorkspaceBytes, maxClientWorkspaceBytes, maxTotalWorkspaceBytes;
    uint32_t flags, reserved;
} MmsEvaluationSceneCapsV1;

typedef struct MmsEvaluationSceneQueryV1 {
    MmsHeader h;
    uint64_t maxRetainedBytes;
    uint32_t flags, reserved;
} MmsEvaluationSceneQueryV1;

typedef struct MmsEvaluationSceneInfoV1 {
    MmsHeader h;
    uint64_t captureId, hostRevision, retainedBytes;
    uint32_t modelCount, flags;
} MmsEvaluationSceneInfoV1;

typedef struct MmsEvaluationSceneModelV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint32_t boneCount, flags, visibility, reserved;
} MmsEvaluationSceneModelV1;

typedef struct MmsEvaluationSceneBoneV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t index, reserved;
} MmsEvaluationSceneBoneV1;

typedef struct MmsEvaluationFrameQueryV1 {
    MmsHeader h;
    MmsHandle source;
    MmsTime time;
    uint64_t maxRetainedBytes, maxWorkspaceBytes;
    uint32_t flags, reserved;
} MmsEvaluationFrameQueryV1;

typedef struct MmsEvaluationFrameInfoV1 {
    MmsHeader h;
    uint64_t captureId, frameId, hostRevision, retainedBytes;
    MmsTime time;
    uint32_t modelCount, flags;
} MmsEvaluationFrameInfoV1;

typedef struct MmsEvaluationScenePoseV1 {
    MmsHeader h;
    MmsId bone;
    float rigid[16], scaled[16], attachmentBefore[16], attachmentAfter[16];
    float jointPosition[3];
    uint32_t reserved;
} MmsEvaluationScenePoseV1;

typedef struct MmsEvaluationMeshCapsV1 {
    MmsHeader h;
    uint32_t flags, maxItemsPerRead;
    uint32_t reserved[2];
} MmsEvaluationMeshCapsV1;

typedef struct MmsEvaluationMeshInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint32_t vertexCount, indexCount, materialCount, additionalUvCount;
    uint32_t flags, reserved;
} MmsEvaluationMeshInfoV1;

typedef struct MmsEvaluationMeshMaterialV1 {
    MmsHeader h;
    uint32_t firstIndex, indexCount, reserved[2];
} MmsEvaluationMeshMaterialV1;

typedef struct MmsEvaluationMeshVertexV1 {
    MmsHeader h;
    float position[3], normal[3], uv[2], additionalUv[16];
    uint32_t reserved[2];
} MmsEvaluationMeshVertexV1;

typedef struct MmsEvaluationMaterialCapsV1 {
    MmsHeader h;
    uint32_t flags, maxItemsPerRead;
    uint32_t reserved[2];
} MmsEvaluationMaterialCapsV1;

typedef struct MmsEvaluationMaterialIdV1 {
    MmsHeader h;
    MmsId material;
    uint32_t index, reserved;
} MmsEvaluationMaterialIdV1;

typedef struct MmsEvaluationMaterialV1 {
    MmsHeader h;
    MmsId material;
    uint32_t index, flags;
    float nativeDiffuse[3], diffuseMirrorAndAlpha[4];
    float specular[3], ambient[3], specularPower, edgeColor[4], edgeSize;
    float textureAdd[4], textureMultiply[4], sphereAdd[4], sphereMultiply[4];
    float toonAdd[4], toonMultiply[4];
    uint32_t reserved[2];
} MmsEvaluationMaterialV1;

typedef struct MmsEvaluationReferenceCapsV1 { MmsHeader h; uint32_t flags; uint32_t reserved; } MmsEvaluationReferenceCapsV1;

typedef struct MmsEvaluationMaterialReferencesV1 {
    MmsHeader h; MmsId material; uint32_t index; uint32_t flags;
    uint16_t texturePath[280], spherePath[280], toonPath[512];
    uint8_t toonReference, sphereMode, materialFlags, reserved;
} MmsEvaluationMaterialReferencesV1;

typedef struct MmsEvaluationToonTableV1 {
    MmsHeader h; uint16_t modelDirectory[256]; uint8_t fileNames[10][100];
} MmsEvaluationToonTableV1;

typedef struct MmsBoneMotionInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, sceneRevision, retainedBytes;
    MmsId activeBone;
    int32_t playheadFrame;
    uint32_t flags, trackCount, keyCount, ikCount, reserved;
    uint8_t registeredKeyDigest[32];
} MmsBoneMotionInfoV1;

typedef struct MmsBoneMotionTrackV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t firstKey, keyCount, flags, reserved;
} MmsBoneMotionTrackV1;

typedef struct MmsBoneMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    double position[3], rotation[4], scale[9];
    uint8_t interpolation[16], scaleInterpolation[4];
    uint32_t reserved;
} MmsBoneMotionKeyV1;

typedef struct MmsBoneMotionIkV1 {
    MmsHeader h;
    MmsId bone;
    uint32_t enabled, reserved;
} MmsBoneMotionIkV1;

typedef struct MmsBoneMotionTrackEditV1 {
    MmsId bone;
    MmsSpan keys;
} MmsBoneMotionTrackEditV1;

typedef struct MmsBoneMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan tracks;
} MmsBoneMotionReplaceV1;

typedef struct MmsMorphMotionInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, retainedBytes;
    int32_t playheadFrame;
    uint32_t flags;
    uint32_t trackCount, keyCount;
    MmsId selectors[4];
} MmsMorphMotionInfoV1;

typedef struct MmsMorphMotionTrackV1 {
    MmsHeader h;
    MmsId morph;
    uint32_t firstKey, keyCount;
    uint32_t flags, reserved;
} MmsMorphMotionTrackV1;

typedef struct MmsMorphMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    float weight;
    uint32_t reserved;
} MmsMorphMotionKeyV1;

typedef struct MmsMorphMotionTrackEditV1 {
    MmsId morph;
    MmsSpan keys;
} MmsMorphMotionTrackEditV1;

typedef struct MmsMorphMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan tracks;
} MmsMorphMotionReplaceV1;

typedef struct MmsCameraMotionInfoV1 {
    MmsHeader h;
    uint64_t captureId, sceneGeneration, sceneRevision, retainedBytes;
    int32_t playheadFrame;
    uint32_t flags, keyCount, reserved;
} MmsCameraMotionInfoV1;

typedef struct MmsCameraMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    double position[3], rotation[3];
    double distance, fovDegrees;
    MmsObjectRef parentModel;
    MmsId parentBone;
    uint32_t orthographic, parentKind;
    uint8_t interpolation[4][6];
} MmsCameraMotionKeyV1;

typedef struct MmsCameraMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan keys;
} MmsCameraMotionReplaceV1;

typedef struct MmsCameraMotionSampleV1 {
    MmsHeader h;
    double position[3], rotationRadians[3];
    double distance, fovDegrees;
    uint32_t orthographic, parentKind;
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsCameraMotionSampleV1;

typedef struct MmsCameraCurvePointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t interpolation;
    double value, inSlope, outSlope, inWeight, outWeight;
} MmsCameraCurvePointV1;

typedef struct MmsCameraCurveLaneV1 {
    MmsHeader h;
    uint32_t lane, reserved;
    MmsSpan points;
} MmsCameraCurveLaneV1;

typedef struct MmsCameraCurveParentPointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t parentKind;
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsCameraCurveParentPointV1;

typedef struct MmsCameraCurveEditV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    MmsSpan lanes;
    MmsSpan parents;
} MmsCameraCurveEditV1;

typedef struct MmsCameraCurveReplaceV1 {
    MmsHeader h;
    MmsSpan edits;
} MmsCameraCurveReplaceV1;

typedef struct MmsPositiveCameraCurvesV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    MmsSpan lanes;
    MmsSpan parents;
} MmsPositiveCameraCurvesV1;

typedef struct MmsCameraTransformV1 {
    MmsHeader h;
    MmsCameraMotionSampleV1 local;
    double worldToView[16], viewToWorld[16];
} MmsCameraTransformV1;

typedef struct MmsEvaluationSignedSceneQueryV1 {
    MmsHeader h;
    uint64_t maxRetainedBytes;
    uint32_t kind, reserved;
} MmsEvaluationSignedSceneQueryV1;

typedef struct MmsEnvironmentLightV1 {
    float direction[3], color[3];
} MmsEnvironmentLightV1;

typedef struct MmsEnvironmentShadowV1 {
    float distance;
    uint32_t mode;
} MmsEnvironmentShadowV1;

typedef struct MmsEnvironmentGravityV1 {
    float direction[3], acceleration;
    int32_t noise;
    uint32_t noiseEnabled;
} MmsEnvironmentGravityV1;

typedef union MmsEnvironmentValuesV1 {
    MmsEnvironmentLightV1 light;
    MmsEnvironmentShadowV1 shadow;
    MmsEnvironmentGravityV1 gravity;
} MmsEnvironmentValuesV1;

typedef struct MmsEnvironmentMotionInfoV1 {
    MmsHeader h;
    uint64_t captureId, sceneGeneration, sceneRevision, retainedBytes;
    uint32_t keyCounts[3], authoredTracks;
} MmsEnvironmentMotionInfoV1;

typedef struct MmsEnvironmentMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    MmsEnvironmentValuesV1 value;
} MmsEnvironmentMotionKeyV1;

typedef struct MmsEnvironmentMotionSampleV1 {
    MmsHeader h;
    MmsEnvironmentLightV1 light;
    MmsEnvironmentShadowV1 shadow;
    MmsEnvironmentGravityV1 gravity;
} MmsEnvironmentMotionSampleV1;

typedef struct MmsEnvironmentMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    uint32_t track, reserved;
    MmsSpan keys;
} MmsEnvironmentMotionReplaceV1;

typedef struct MmsEnvironmentCurvePointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t interpolation;
    double value, inSlope, outSlope, inWeight, outWeight;
} MmsEnvironmentCurvePointV1;

typedef struct MmsEnvironmentCurveLaneV1 {
    MmsHeader h;
    uint32_t lane, reserved;
    MmsSpan points;
} MmsEnvironmentCurveLaneV1;

typedef struct MmsEnvironmentCurveEditV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t mode;
    MmsSpan lanes;
} MmsEnvironmentCurveEditV1;

typedef struct MmsEnvironmentCurveReplaceV1 {
    MmsHeader h;
    uint32_t track, reserved;
    MmsSpan edits;
} MmsEnvironmentCurveReplaceV1;

typedef struct MmsPositiveEnvironmentCurvesV1 {
    MmsHeader h;
    uint32_t track, flags;
    MmsSpan lanes;
} MmsPositiveEnvironmentCurvesV1;

typedef struct MmsEnvironmentTailInfoV1 {
    MmsHeader h;
    uint32_t track, mode;
    int32_t firstFrame;
    uint32_t reserved;
} MmsEnvironmentTailInfoV1;

typedef struct MmsEnvironmentTailEditV1 {
    MmsHeader h;
    uint32_t track, mode;
    MmsSpan lanes;
} MmsEnvironmentTailEditV1;

typedef struct MmsAccessoryMotionPoseV1 {
    MmsHeader h;
    float position[3], rotation[3];
    float scale, opacity;
    uint32_t visible, shadowEnabled, parentKind, reserved;
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsAccessoryMotionPoseV1;

typedef struct MmsAccessoryMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags;
    MmsAccessoryMotionPoseV1 pose;
} MmsAccessoryMotionKeyV1;

typedef struct MmsAccessoryMotionSourceInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, sceneGeneration, sceneRevision, retainedBytes;
    uint32_t keyCount, flags;
} MmsAccessoryMotionSourceInfoV1;

typedef struct MmsAccessoryTransformV1 {
    MmsHeader h;
    MmsAccessoryMotionPoseV1 local;
    float localToWorld[16];
} MmsAccessoryTransformV1;

typedef struct MmsAccessoryMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan keys;
} MmsAccessoryMotionReplaceV1;

typedef struct MmsAccessoryCurveEditV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t mode;
    MmsSpan lanes;
    MmsSpan parents;
} MmsAccessoryCurveEditV1;

typedef struct MmsAccessoryCurveReplaceV1 {
    MmsHeader h;
    MmsSpan edits;
} MmsAccessoryCurveReplaceV1;

typedef struct MmsPositiveAccessoryCurvesV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    MmsSpan lanes;
    MmsSpan parents;
} MmsPositiveAccessoryCurvesV1;

typedef struct MmsAccessoryTailInfoV1 {
    MmsHeader h;
    int32_t firstFrame;
    uint32_t mode;
} MmsAccessoryTailInfoV1;

typedef struct MmsAccessoryTailEditV1 {
    MmsHeader h;
    uint32_t mode, reserved;
    MmsSpan lanes;
    MmsSpan parents;
} MmsAccessoryTailEditV1;

typedef struct MmsEvaluationImpulseV1 {
    MmsHeader h;
    uint32_t rigidIndex, flags;
    float weight;
    float linearImpulse[3], angularImpulse[3];
} MmsEvaluationImpulseV1;

typedef struct MmsBoneMotionBatchModelV1 {
    MmsHandle source;
    MmsBoneMotionReplaceV1 range;
} MmsBoneMotionBatchModelV1;

typedef struct MmsBoneMotionBatchV1 {
    MmsHeader h;
    MmsSpan models;
} MmsBoneMotionBatchV1;

typedef struct MmsAccessoryMeshSampleQueryV1 {
    MmsHeader h;
    MmsHandle source, sceneFrame;
    MmsTime time;
    uint64_t maxRetainedBytes;
} MmsAccessoryMeshSampleQueryV1;

typedef struct MmsAccessoryMeshFrameInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    MmsTime time;
    uint32_t vertexCount, indexCount, materialCount, flags;
    MmsAccessoryTransformV1 placement;
} MmsAccessoryMeshFrameInfoV1;

/* Frozen scene sampling. Each request selects one stage and one physics policy.
   Query capabilities before use. Unsupported policies never fall back to animation. */
#define MMS_SAMPLE_STAGE_ANIMATION 1u
#define MMS_SAMPLE_NO_PHYSICS 1u
#define MMS_SAMPLE_CACHED_STATE 2u
#define MMS_SAMPLE_BAKED_STATE 4u
#define MMS_SAMPLE_INDEPENDENT_SIMULATION 8u
#define MMS_SAMPLE_QUEUED 1u
#define MMS_SAMPLE_RUNNING 2u
#define MMS_SAMPLE_COMPLETE 3u
#define MMS_SAMPLE_CANCELLED 4u

typedef struct MmsSampleCapsV1 {
    MmsHeader h;
    uint64_t maximumBytes, maxWorkspaceBytes;
    uint32_t maxSamples, maxJobsPerClient, channels, stage, physicsPolicies, flags;
} MmsSampleCapsV1;

typedef struct MmsSampleTimeV1 {
    MmsHeader h;
    uint64_t sampleId;
    MmsTime time;
} MmsSampleTimeV1;

typedef struct MmsSampleRequestV1 {
    MmsHeader h;
    MmsHandle source;
    uint64_t expectedSourceRevision, requestId; /* describeSceneSource.hostRevision and caller generation */
    MmsSpan times; /* Copied at admission. MmsSampleTimeV1, recordVersion 1, unique nonzero IDs. */
    uint64_t maximumBytes, maxWorkspaceBytes; /* Total unique frames and per-evaluation scratch. Zero uses caps. */
    uint32_t channels, stage, physicsPolicy, flags;
} MmsSampleRequestV1;

typedef struct MmsSampleJobInfoV1 {
    MmsHeader h;
    uint64_t requestId, captureId, hostRevision, retainedBytes;
    uint32_t state, count, completed, succeeded;
} MmsSampleJobInfoV1;

typedef struct MmsSampleResultV1 {
    MmsHeader h;
    uint64_t sampleId;
    MmsTime time;
    MmsHandle frame; /* Nonzero only on success. Caller owns this lease and calls release. */
    MmsResult status;
    uint32_t physicsPolicy;
} MmsSampleResultV1;

/* Unified V1.0 evaluation service table. */
typedef struct MmsEvaluationApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t index, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId bone, MmsTime time, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t channels, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *ikAt)(void*, MmsHandle, uint32_t, MmsEvaluationIkV1*);
    MmsResult (MMS_CALL *selectorAt)(void*, MmsHandle, uint32_t, MmsEvaluationSelectorV1*);
    MmsResult (MMS_CALL *sampleVisibility)(void*, MmsHandle, MmsTime, MmsDisplayStateV1*);
    MmsResult (MMS_CALL *sampleIk)(void*, MmsHandle, uint32_t, MmsTime, MmsIkStateV1*);
    MmsResult (MMS_CALL *sampleParent)(void*, MmsHandle, uint32_t, MmsTime, MmsParentSelectionV1*);
    MmsResult (MMS_CALL *sampleParentState)(void*, MmsHandle, uint32_t, MmsTime, MmsParentStateV1*);
    MmsResult (MMS_CALL *getSceneCapabilities)(void*, MmsEvaluationSceneCapsV1*);
    MmsResult (MMS_CALL *createSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSceneSource)(void*, MmsHandle, MmsEvaluationSceneInfoV1*);
    MmsResult (MMS_CALL *sceneModelAt)(void*, MmsHandle, uint32_t, MmsEvaluationSceneModelV1*);
    MmsResult (MMS_CALL *sceneBoneAt)(void*, MmsHandle, uint32_t, uint32_t, MmsEvaluationSceneBoneV1*);
    MmsResult (MMS_CALL *evaluateFrame)(void*, const MmsEvaluationFrameQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeFrame)(void*, MmsHandle, MmsEvaluationFrameInfoV1*);
    MmsResult (MMS_CALL *frameModelAt)(void*, MmsHandle, uint32_t, MmsEvaluationSceneModelV1*);
    MmsResult (MMS_CALL *readBonePose)(void*, MmsHandle, uint32_t, uint32_t, MmsEvaluationScenePoseV1*);
    MmsResult (MMS_CALL *getMeshCapabilities)(void*, MmsEvaluationMeshCapsV1*);
    MmsResult (MMS_CALL *createMeshSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMesh)(void*, MmsHandle source, uint32_t model, MmsEvaluationMeshInfoV1*);
    MmsResult (MMS_CALL *readMeshIndices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, uint32_t* out);
    MmsResult (MMS_CALL *readMeshMaterials)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out);
    MmsResult (MMS_CALL *readMeshBindVertices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    MmsResult (MMS_CALL *readMeshVertices)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    MmsResult (MMS_CALL *getMaterialCapabilities)(void*, MmsEvaluationMaterialCapsV1*);
    MmsResult (MMS_CALL *createMaterialSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *materialAt)(void*, MmsHandle source, uint32_t model, uint32_t index, MmsEvaluationMaterialIdV1*);
    MmsResult (MMS_CALL *readFrameMaterials)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMaterialV1* out);
    MmsResult (MMS_CALL *getReferenceCapabilities)(void*, MmsEvaluationReferenceCapsV1*);
    MmsResult (MMS_CALL *createReferenceSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *readMaterialReferences)(void*, MmsHandle, uint32_t model, uint32_t index, MmsEvaluationMaterialReferencesV1*);
    MmsResult (MMS_CALL *readToonTable)(void*, MmsHandle, uint32_t model, MmsEvaluationToonTableV1*);
    MmsResult (MMS_CALL *createBoneMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeBoneMotion)(void*, MmsHandle, MmsBoneMotionInfoV1*);
    MmsResult (MMS_CALL *boneMotionTrackAt)(void*, MmsHandle, uint32_t index, MmsBoneMotionTrackV1*);
    MmsResult (MMS_CALL *readBoneMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsBoneMotionKeyV1*);
    MmsResult (MMS_CALL *boneMotionIkAt)(void*, MmsHandle, uint32_t index, MmsBoneMotionIkV1*);
    MmsResult (MMS_CALL *replaceBoneMotionRange)(void*, MmsHandle, const MmsBoneMotionReplaceV1*);
    MmsResult (MMS_CALL *replaceSignedBoneMotionRange)(void*, MmsHandle, const MmsBoneMotionReplaceV1*);
    MmsResult (MMS_CALL *createMorphMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMorphMotion)(void*, MmsHandle, MmsMorphMotionInfoV1*);
    MmsResult (MMS_CALL *morphMotionTrackAt)(void*, MmsHandle, uint32_t index, MmsMorphMotionTrackV1*);
    MmsResult (MMS_CALL *readMorphMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsMorphMotionKeyV1*);
    MmsResult (MMS_CALL *replaceSignedMorphMotionRange)(void*, MmsHandle, const MmsMorphMotionReplaceV1*);
    MmsResult (MMS_CALL *createCameraMotionSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeCameraMotion)(void*, MmsHandle, MmsCameraMotionInfoV1*);
    MmsResult (MMS_CALL *readCameraMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsCameraMotionKeyV1*);
    MmsResult (MMS_CALL *replaceSignedCameraMotionRange)(void*, MmsHandle, const MmsCameraMotionReplaceV1*);
    MmsResult (MMS_CALL *sampleCameraMotion)(void*, MmsHandle, MmsTime, MmsCameraMotionSampleV1*);
    MmsResult (MMS_CALL *createCameraSamplingSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *replaceNegativeCameraMotionCurves)(void*, MmsHandle, const MmsCameraCurveReplaceV1*);
    MmsResult (MMS_CALL *replacePositiveCameraMotionCurves)(void*, MmsHandle, const MmsPositiveCameraCurvesV1*);
    MmsResult (MMS_CALL *sampleCameraTransform)(void*, MmsHandle camera, MmsHandle evaluatedFrame,
        MmsTime time, MmsCameraTransformV1*);
    MmsResult (MMS_CALL *createSignedSceneSource)(void*, const MmsEvaluationSignedSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *evaluateSignedFrame)(void*, const MmsEvaluationFrameQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *createEnvironmentMotionSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeEnvironmentMotion)(void*, MmsHandle, MmsEnvironmentMotionInfoV1*);
    MmsResult (MMS_CALL *readEnvironmentMotionKeys)(void*, MmsHandle, uint32_t track, uint32_t first,
        uint32_t count, MmsEnvironmentMotionKeyV1*);
    MmsResult (MMS_CALL *sampleEnvironmentMotion)(void*, MmsHandle, MmsTime, uint32_t flags,
        MmsEnvironmentMotionSampleV1*);
    MmsResult (MMS_CALL *replaceEnvironmentMotionRange)(void*, MmsHandle, const MmsEnvironmentMotionReplaceV1*);
    MmsResult (MMS_CALL *replaceNegativeEnvironmentCurves)(void*, MmsHandle, const MmsEnvironmentCurveReplaceV1*);
    MmsResult (MMS_CALL *replacePositiveEnvironmentCurves)(void*, MmsHandle, const MmsPositiveEnvironmentCurvesV1*);
    MmsResult (MMS_CALL *describeEnvironmentTail)(void*, MmsHandle, uint32_t track, MmsEnvironmentTailInfoV1*);
    MmsResult (MMS_CALL *replaceEnvironmentTailCurves)(void*, MmsHandle, const MmsEnvironmentTailEditV1*);
    MmsResult (MMS_CALL *createAccessoryMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeAccessoryMotion)(void*, MmsHandle, MmsAccessoryMotionSourceInfoV1*);
    MmsResult (MMS_CALL *readAccessoryMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count,
        MmsAccessoryMotionKeyV1*);
    MmsResult (MMS_CALL *sampleAccessoryMotion)(void*, MmsHandle, MmsTime, MmsAccessoryMotionPoseV1*);
    MmsResult (MMS_CALL *sampleAccessoryTransform)(void*, MmsHandle accessory, MmsHandle evaluatedFrame,
        MmsTime time, MmsAccessoryTransformV1*);
    MmsResult (MMS_CALL *replaceAccessoryMotionRange)(void*, MmsHandle, const MmsAccessoryMotionReplaceV1*);
    MmsResult (MMS_CALL *replaceNegativeAccessoryMotionCurves)(void*, MmsHandle, const MmsAccessoryCurveReplaceV1*);
    MmsResult (MMS_CALL *replacePositiveAccessoryMotionCurves)(void*, MmsHandle,
        const MmsPositiveAccessoryCurvesV1*);
    MmsResult (MMS_CALL *describeAccessoryTail)(void*, MmsHandle, MmsAccessoryTailInfoV1*);
    MmsResult (MMS_CALL *replaceAccessoryTailCurves)(void*, MmsHandle, const MmsAccessoryTailEditV1*);
    MmsResult (MMS_CALL *frameImpulseCount)(void*, MmsHandle, uint32_t model, uint32_t* out);
    MmsResult (MMS_CALL *frameImpulseAt)(void*, MmsHandle, uint32_t model, uint32_t index,
        MmsEvaluationImpulseV1* out);
    MmsResult (MMS_CALL *replaceBoneMotionBatch)(void*, const MmsBoneMotionBatchV1*);
    MmsResult (MMS_CALL *replaceSignedBoneMotionBatch)(void*, const MmsBoneMotionBatchV1*);
    MmsResult (MMS_CALL *createAccessoryMeshSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *sampleAccessoryMesh)(void*, const MmsAccessoryMeshSampleQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeAccessoryMeshFrame)(void*, MmsHandle, MmsAccessoryMeshFrameInfoV1*);
    MmsResult (MMS_CALL *readAccessoryMeshVertices)(void*, MmsHandle, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1*);
    MmsResult (MMS_CALL *readAccessoryMeshIndices)(void*, MmsHandle, uint32_t first, uint32_t count, uint32_t*);
    MmsResult (MMS_CALL *readAccessoryMeshMaterials)(void*, MmsHandle, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1*);
    /* Batch pose/channel reads and extensible on-demand data query (V1.0 flattened).
       Calling queryData with outStruct == NULL and outSize == 0 probes availability
       (MMS_OK if supported, MMS_E_UNSUPPORTED otherwise). */
    MmsResult (MMS_CALL *readBonePoses)(void*, MmsHandle frame, uint32_t model, uint32_t first,
        uint32_t count, MmsEvaluationScenePoseV1* outPoses);
    MmsResult (MMS_CALL *sampleBones)(void*, MmsHandle source, const MmsId* bones, uint32_t count,
        MmsTime time, MmsBoneChannelsV1* outChannels);
    MmsResult (MMS_CALL *sampleMorphs)(void*, MmsHandle source, const MmsId* morphs, uint32_t count,
        MmsTime time, MmsMorphWeightV1* outWeights);
    MmsResult (MMS_CALL *queryData)(void*, MmsHandle handle, uint32_t objectIndex,
        MmsString dataId, void* outStruct, uint32_t outSize);
    MmsResult (MMS_CALL *sampleCapabilities)(void*, MmsSampleCapsV1*);
    MmsResult (MMS_CALL *requestSamples)(void*, const MmsSampleRequestV1*, MmsHandle* job);
    MmsResult (MMS_CALL *querySamples)(void*, MmsHandle job, MmsSampleJobInfoV1*);
    /* Input order. NOT_READY before completion of that item. Check status even on MMS_OK. */
    MmsResult (MMS_CALL *readSample)(void*, MmsHandle job, uint32_t index, MmsSampleResultV1*);
    MmsResult (MMS_CALL *cancelSamples)(void*, MmsHandle job);
    /* Invalidates the job immediately, cancels outstanding work and preserves issued frame leases. */
    MmsResult (MMS_CALL *releaseSamples)(void*, MmsHandle job);
} MmsEvaluationApiV1;

#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsSampleCapsV1) == 48 && sizeof(MmsSampleTimeV1) == 32 &&
    sizeof(MmsSampleRequestV1) == 88 && offsetof(MmsSampleRequestV1, times) == 32 &&
    sizeof(MmsSampleJobInfoV1) == 56 && sizeof(MmsSampleResultV1) == 48 &&
    offsetof(MmsSampleResultV1, frame) == 32, "MMS sample records V1.0");
static_assert(offsetof(MmsEvaluationApiV1, queryData) == 792 &&
    offsetof(MmsEvaluationApiV1, sampleCapabilities) == 800 &&
    offsetof(MmsEvaluationApiV1, releaseSamples) == 840 && sizeof(MmsEvaluationApiV1) == 848,
    "MMS evaluation API V1.0 layout");
#endif
#endif
