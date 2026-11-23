#ifndef MMS_EVALUATION_H
#define MMS_EVALUATION_H
#include "plugin.h"
#include "scene.h"

/* mms.scene.evaluate 1.0. Frozen registered local bone channels only, before
 * hierarchy, IK, morphs, layers and physics. No MMS_STAGE_ANIMATED frame is
 * advertised. Future versions may append evaluated-frame/instance operations. */
#define MMS_EVALUATION_CAP_BONE_CHANNELS 1u
#define MMS_EVALUATION_CAP_MORPH_WEIGHTS 2u
#define MMS_EVALUATION_CAP_DISPLAY 4u
#define MMS_EVALUATION_SELECTOR_GLOBAL 1u
#define MMS_EVALUATION_PARENT_ACTIVE 1u
#define MMS_EVALUATION_BONE_LOCAL 1u
#define MMS_EVALUATION_BONE_EXTERNAL_PARENT 2u
#define MMS_EVALUATION_BONE_DERIVED 4u
#define MMS_EVALUATION_PHYSICS_DISABLED 1u
#pragma pack(push, 8)
typedef struct MmsEvaluationCapsV1 {
    MmsHeader h;
    uint32_t flags, maxSources; /* maxSources counts handles per client. */
    uint64_t maxSourceBytes, maxClientBytes, maxTotalBytes;
} MmsEvaluationCapsV1;
typedef struct MmsEvaluationSourceQueryV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t maxRetainedBytes; /* Zero selects the host's default. */
    uint32_t flags, reserved; /* Both zero. */
} MmsEvaluationSourceQueryV1;
/* SourceInfo counts describe channels captured in this source. A morph-only
 * capture reports zero bones even when its model has bones. */
typedef struct MmsEvaluationSourceInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    /* captureId is unique per successful capture, shared by retained handles.
     * hostRevision may be zero; it is metadata, never a motion content hash. */
    uint64_t captureId, hostRevision, retainedBytes;
    uint32_t boneCount, flags;
} MmsEvaluationSourceInfoV1;
/* IDs equal mms.scene bone IDs. Index is local to this immutable source. */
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
typedef struct MmsEvaluationApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    /* UI thread only, outside pending edits. The source survives model edits,
     * deletion and project switches. Capture never moves the playhead. */
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t index, MmsEvaluationBoneV1*);
    /* Time is seconds at the host's 30 fps base. Equivalent rational values
     * are normalized before conversion. Concurrent reads copy into caller storage.
     * Negative time and unimplemented bone semantics are explicitly refused. */
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId bone, MmsTime time, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
} MmsEvaluationApiV1;

/* 1.1: registered morph weights before group expansion or deformation.
 * The V1 table and createSource keep their bone-only semantics. */
typedef struct MmsEvaluationSourceInfoV1_1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, hostRevision, retainedBytes;
    uint32_t boneCount, flags;
    uint32_t morphCount, reserved;
} MmsEvaluationSourceInfoV1_1;
typedef struct MmsEvaluationMorphV1 {
    MmsHeader h;
    MmsId id; /* Same as mms.scene MMS_CHANNEL_MORPHS identity. */
    uint32_t kind, flags; /* MMS_MORPH_* kind, BASE and PANEL flags. */
} MmsEvaluationMorphV1;
typedef struct MmsMorphWeightV1 {
    MmsHeader h;
    float value; /* Registered direct weight, not clamped to [0,1]. */
    uint32_t reserved;
} MmsMorphWeightV1;
typedef struct MmsEvaluationApiV1_1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    /* UI thread. channels is a nonzero subset of advertised CAP bits.
     * Both channels are captured together or no source is published. */
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t channels, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
} MmsEvaluationApiV1_1;

/* 1.2: registered visibility, IK switches and external-parent selection.
 * Parent identities are frozen metadata, not evaluated target transforms. */
typedef struct MmsEvaluationSourceInfoV1_2 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, hostRevision, retainedBytes;
    uint32_t boneCount, flags;
    uint32_t morphCount, reserved;
    uint32_t ikCount, selectorCount;
} MmsEvaluationSourceInfoV1_2;
typedef struct MmsEvaluationIkV1 {
    MmsHeader h;
    MmsId bone; /* Chain index is local to this source; bone is a scene ID. */
} MmsEvaluationIkV1;
typedef struct MmsEvaluationSelectorV1 {
    MmsHeader h;
    MmsId bone; /* Empty only for GLOBAL, which applies to the source model. */
    uint32_t flags, reserved;
} MmsEvaluationSelectorV1;
typedef struct MmsDisplayStateV1 {
    MmsHeader h;
    uint32_t visible, reserved; /* Original byte widened to uint32, not bool. */
} MmsDisplayStateV1;
typedef struct MmsIkStateV1 {
    MmsHeader h;
    uint32_t enabled, reserved; /* Original byte widened to uint32, not bool. */
} MmsIkStateV1;
typedef struct MmsParentSelectionV1 {
    MmsHeader h;
    MmsObjectRef target;
    MmsId bone;
    uint32_t windowStart, windowEnd; /* Registered frame boundaries; end 0 is unbounded. */
    uint32_t flags, reserved; /* ACTIVE requires target and bone; otherwise both empty. */
} MmsParentSelectionV1;
typedef struct MmsEvaluationApiV1_2 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
    MmsResult (MMS_CALL *ikAt)(void*, MmsHandle, uint32_t, MmsEvaluationIkV1*);
    MmsResult (MMS_CALL *selectorAt)(void*, MmsHandle, uint32_t, MmsEvaluationSelectorV1*);
    MmsResult (MMS_CALL *sampleVisibility)(void*, MmsHandle, MmsTime, MmsDisplayStateV1*);
    MmsResult (MMS_CALL *sampleIk)(void*, MmsHandle, uint32_t, MmsTime, MmsIkStateV1*);
    MmsResult (MMS_CALL *sampleParent)(void*, MmsHandle, uint32_t, MmsTime, MmsParentSelectionV1*);
} MmsEvaluationApiV1_2;

/* 1.3: native inherited-parent, ground and model-target states stay distinct.
 * sampleParent (1.2) returns UNSUPPORTED for ground, leaving output unchanged. */
#define MMS_EVALUATION_PARENT_INHERIT 0u
#define MMS_EVALUATION_PARENT_MODEL 1u
#define MMS_EVALUATION_PARENT_GROUND 2u
typedef struct MmsParentStateV1 {
    MmsHeader h;
    MmsObjectRef target;
    MmsId bone;
    uint32_t windowStart, windowEnd;
    uint32_t kind, reserved; /* MODEL requires identities; INHERIT/GROUND empty. */
} MmsParentStateV1;
typedef struct MmsEvaluationApiV1_3 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
    MmsResult (MMS_CALL *ikAt)(void*, MmsHandle, uint32_t, MmsEvaluationIkV1*);
    MmsResult (MMS_CALL *selectorAt)(void*, MmsHandle, uint32_t, MmsEvaluationSelectorV1*);
    MmsResult (MMS_CALL *sampleVisibility)(void*, MmsHandle, MmsTime, MmsDisplayStateV1*);
    MmsResult (MMS_CALL *sampleIk)(void*, MmsHandle, uint32_t, MmsTime, MmsIkStateV1*);
    MmsResult (MMS_CALL *sampleParent)(void*, MmsHandle, uint32_t, MmsTime, MmsParentSelectionV1*);
    MmsResult (MMS_CALL *sampleParentState)(void*, MmsHandle, uint32_t, MmsTime, MmsParentStateV1*);
} MmsEvaluationApiV1_3;
/* 1.4 skeleton scene frames: registered data, CPU, no physics simulation. */
#define MMS_EVALUATION_SCENE_SKELETON 1u
#define MMS_EVALUATION_SCENE_VISIBILITY_VALID 1u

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
    MmsTime time; /* Rational seconds, 30 frames/second; signed with evaluateSignedFrame. */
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
typedef struct MmsEvaluationApiV1_4 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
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
} MmsEvaluationApiV1_4;

/* 1.5: CPU-only frozen mesh geometry. A mesh source captures registered scene
 * state at one UI safe point; it can also be passed to the 1.4 scene and frame
 * functions. QDEF uses dual-quaternion skinning on captured bone transforms.
 * 1.4 createSceneSource remains skeleton-only. Unsupported source
 * or frame kinds return MMS_E_UNSUPPORTED. No physics, material evaluation,
 * graphics device or final renderer output is implied by these flags. */
#define MMS_EVALUATION_MESH_TOPOLOGY 1u
#define MMS_EVALUATION_MESH_CPU_VERTICES 2u
typedef struct MmsEvaluationMeshCapsV1 {
    MmsHeader h;
    uint32_t flags, maxItemsPerRead; /* Nonzero read limit, in records. */
    uint32_t reserved[2];
} MmsEvaluationMeshCapsV1;
typedef struct MmsEvaluationMeshInfoV1 {
    MmsHeader h;
    MmsObjectRef object; /* Same identity and generation as sceneModelAt. */
    uint32_t vertexCount, indexCount, materialCount, additionalUvCount;
    uint32_t flags, reserved;
} MmsEvaluationMeshInfoV1;
/* A material segment selects [firstIndex, firstIndex + indexCount) in the
 * same source's index stream. Each three adjacent indices form a triangle. */
typedef struct MmsEvaluationMeshMaterialV1 {
    MmsHeader h;
    uint32_t firstIndex, indexCount, reserved[2];
} MmsEvaluationMeshMaterialV1;
typedef struct MmsEvaluationMeshVertexV1 {
    MmsHeader h;
    float position[3], normal[3], uv[2], additionalUv[16];
    uint32_t reserved[2];
} MmsEvaluationMeshVertexV1;

typedef struct MmsEvaluationApiV1_5 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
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
    /* UI thread only, outside pending edits. Query flags and reserved are zero.
     * The source has the same ownership and release rules as scene sources. */
    MmsResult (MMS_CALL *createMeshSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMesh)(void*, MmsHandle source, uint32_t model, MmsEvaluationMeshInfoV1*);
    /* Every read copies exactly count records from [first, first + count).
     * count must not exceed maxItemsPerRead or the remaining extent. For zero
     * count, first may equal the extent and out may be NULL. Outputs are left
     * unchanged on any failure; records are host-initialized including h and
     * reserved, so callers need not initialize the output array. An invalid
     * handle, model or range is never silently truncated. The caller owns an
     * adequately sized, writable output array for the duration of the call.
     * Model indices match sceneModelAt/frameModelAt; indices are local to that
     * model and captureId. Additional UV groups above additionalUvCount are
     * zero. Calls borrow the handle and do not return internal pointers. */
    MmsResult (MMS_CALL *readMeshIndices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, uint32_t* out);
    MmsResult (MMS_CALL *readMeshMaterials)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out);
    MmsResult (MMS_CALL *readMeshBindVertices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    MmsResult (MMS_CALL *readMeshVertices)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
} MmsEvaluationApiV1_5;

/* 1.6: immutable material values evaluated at the same time as the mesh.
 * Format flags describe the loaded model format, not a physics simulation.
 * PMX material morph contributions follow the native one-level group rules;
 * PMD values are static, with texture/sphere/toon add=0 and multiply=1.
 * Values do not include sampled textures, lighting, resolved toon colors,
 * edge rendering, physics, or a final rendered color. Unsupported source and
 * frame kinds return MMS_E_UNSUPPORTED; unsupported inputs are not approximated. */
#define MMS_EVALUATION_MATERIAL_CAP_CPU_VALUES 1u
#define MMS_EVALUATION_MATERIAL_CAP_PMD 2u
#define MMS_EVALUATION_MATERIAL_CAP_PMX 4u
#define MMS_EVALUATION_MATERIAL_FORMAT_PMD 1u
#define MMS_EVALUATION_MATERIAL_FORMAT_PMX 2u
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
    uint32_t index, flags; /* exactly one MATERIAL_FORMAT_* value */
    /* The native record's original diffuse RGB remains distinct from the
     * morphed diffuseMirror RGB; the latter's fourth lane is diffuse alpha. */
    float nativeDiffuse[3], diffuseMirrorAndAlpha[4];
    float specular[3], ambient[3], specularPower, edgeColor[4], edgeSize;
    /* Preserve additive and multiplicative texture inputs separately. */
    float textureAdd[4], textureMultiply[4], sphereAdd[4], sphereMultiply[4];
    float toonAdd[4], toonMultiply[4];
    uint32_t reserved[2];
} MmsEvaluationMaterialV1;

typedef struct MmsEvaluationApiV1_6 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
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
    /* UI thread only, outside pending edits. Query flags and reserved are zero.
     * The source has the same ownership and release rules as scene sources. */
    MmsResult (MMS_CALL *createMeshSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMesh)(void*, MmsHandle source, uint32_t model, MmsEvaluationMeshInfoV1*);
    /* Every read copies exactly count records from [first, first + count).
     * count must not exceed maxItemsPerRead or the remaining extent. For zero
     * count, first may equal the extent and out may be NULL. Outputs are left
     * unchanged on any failure; records are host-initialized including h and
     * reserved, so callers need not initialize the output array. An invalid
     * handle, model or range is never silently truncated. The caller owns an
     * adequately sized, writable output array for the duration of the call.
     * Model indices match sceneModelAt/frameModelAt; indices are local to that
     * model and captureId. Additional UV groups above additionalUvCount are
     * zero. Calls borrow the handle and do not return internal pointers. */
    MmsResult (MMS_CALL *readMeshIndices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, uint32_t* out);
    MmsResult (MMS_CALL *readMeshMaterials)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out);
    MmsResult (MMS_CALL *readMeshBindVertices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    MmsResult (MMS_CALL *readMeshVertices)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    /* A separate opt-in source includes the 1.5 mesh data and frozen material
     * values from the same registered scene. UI thread only; flags/reserved in
     * the scene query must be zero. Existing 1.5 creation remains unchanged. */
    MmsResult (MMS_CALL *getMaterialCapabilities)(void*, MmsEvaluationMaterialCapsV1*);
    MmsResult (MMS_CALL *createMaterialSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    /* Stable ID of one source material, matching BIND's MATERIALS identity.
     * Model and material indices are scoped to this source capture. */
    MmsResult (MMS_CALL *materialAt)(void*, MmsHandle source, uint32_t model, uint32_t index, MmsEvaluationMaterialIdV1*);
    /* Copies count frame records atomically. count must not exceed the
     * capability limit or the remaining model material extent. With count=0,
     * first may equal the extent and out may be NULL. Handle, model and range
     * are validated even for an empty read. On failure no output is changed.
     * Each returned material ID is the identity frozen with this frame. Frame
     * data remains valid after the source handle and live model are released.
     * Caller owns an adequately sized writable array. No host pointer escapes. */
    MmsResult (MMS_CALL *readFrameMaterials)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMaterialV1* out);
} MmsEvaluationApiV1_6;
/* 1.7 source-only runtime references. Paths are UTF-16 code units, terminated
 * within each fixed array. Toon table bytes are verbatim, possibly non-NUL
 * terminated and not necessarily valid CP932. These are not frozen pixels,
 * resource identities, or guaranteed original file fields. */
#define MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS 1u
typedef struct MmsEvaluationReferenceCapsV1 { MmsHeader h; uint32_t flags; uint32_t reserved; } MmsEvaluationReferenceCapsV1;
typedef struct MmsEvaluationMaterialReferencesV1 {
    MmsHeader h; MmsId material; uint32_t index; uint32_t flags;
    uint16_t texturePath[280], spherePath[280], toonPath[512];
    uint8_t toonReference, sphereMode, materialFlags, reserved;
} MmsEvaluationMaterialReferencesV1;
typedef struct MmsEvaluationToonTableV1 {
    MmsHeader h; uint16_t modelDirectory[256]; uint8_t fileNames[10][100];
} MmsEvaluationToonTableV1;

typedef struct MmsEvaluationApiV1_7 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *getCapabilities)(void*, MmsEvaluationCapsV1*);
    MmsResult (MMS_CALL *createSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeSource)(void*, MmsHandle, MmsEvaluationSourceInfoV1*);
    MmsResult (MMS_CALL *boneAt)(void*, MmsHandle, uint32_t, MmsEvaluationBoneV1*);
    MmsResult (MMS_CALL *sampleBone)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*);
    MmsResult (MMS_CALL *retain)(void*, MmsHandle, MmsHandle*);
    MmsResult (MMS_CALL *release)(void*, MmsHandle);
    MmsResult (MMS_CALL *createSourceChannels)(void*, const MmsEvaluationSourceQueryV1*, uint32_t, MmsHandle*);
    MmsResult (MMS_CALL *describeSourceChannels)(void*, MmsHandle, MmsEvaluationSourceInfoV1_1*);
    MmsResult (MMS_CALL *morphAt)(void*, MmsHandle, uint32_t, MmsEvaluationMorphV1*);
    MmsResult (MMS_CALL *sampleMorph)(void*, MmsHandle, MmsId, MmsTime, MmsMorphWeightV1*);
    MmsResult (MMS_CALL *describeSourceDisplay)(void*, MmsHandle, MmsEvaluationSourceInfoV1_2*);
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
    /* UI thread only, outside pending edits. Query flags and reserved are zero.
     * The source has the same ownership and release rules as scene sources. */
    MmsResult (MMS_CALL *createMeshSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMesh)(void*, MmsHandle source, uint32_t model, MmsEvaluationMeshInfoV1*);
    /* Every read copies exactly count records from [first, first + count).
     * count must not exceed maxItemsPerRead or the remaining extent. For zero
     * count, first may equal the extent and out may be NULL. Outputs are left
     * unchanged on any failure; records are host-initialized including h and
     * reserved, so callers need not initialize the output array. An invalid
     * handle, model or range is never silently truncated. The caller owns an
     * adequately sized, writable output array for the duration of the call.
     * Model indices match sceneModelAt/frameModelAt; indices are local to that
     * model and captureId. Additional UV groups above additionalUvCount are
     * zero. Calls borrow the handle and do not return internal pointers. */
    MmsResult (MMS_CALL *readMeshIndices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, uint32_t* out);
    MmsResult (MMS_CALL *readMeshMaterials)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1* out);
    MmsResult (MMS_CALL *readMeshBindVertices)(void*, MmsHandle source, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    MmsResult (MMS_CALL *readMeshVertices)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1* out);
    /* A separate opt-in source includes the 1.5 mesh data and frozen material
     * values from the same registered scene. UI thread only; flags/reserved in
     * the scene query must be zero. Existing 1.5 creation remains unchanged. */
    MmsResult (MMS_CALL *getMaterialCapabilities)(void*, MmsEvaluationMaterialCapsV1*);
    MmsResult (MMS_CALL *createMaterialSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    /* Stable ID of one source material, matching BIND's MATERIALS identity.
     * Model and material indices are scoped to this source capture. */
    MmsResult (MMS_CALL *materialAt)(void*, MmsHandle source, uint32_t model, uint32_t index, MmsEvaluationMaterialIdV1*);
    /* Copies count frame records atomically. count must not exceed the
     * capability limit or the remaining model material extent. With count=0,
     * first may equal the extent and out may be NULL. Handle, model and range
     * are validated even for an empty read. On failure no output is changed.
     * Each returned material ID is the identity frozen with this frame. Frame
     * data remains valid after the source handle and live model are released.
     * Caller owns an adequately sized writable array. No host pointer escapes. */
    MmsResult (MMS_CALL *readFrameMaterials)(void*, MmsHandle frame, uint32_t model, uint32_t first, uint32_t count, MmsEvaluationMaterialV1* out);
    MmsResult (MMS_CALL *getReferenceCapabilities)(void*, MmsEvaluationReferenceCapsV1*);
    MmsResult (MMS_CALL *createReferenceSceneSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *readMaterialReferences)(void*, MmsHandle, uint32_t model, uint32_t index, MmsEvaluationMaterialReferencesV1*);
    MmsResult (MMS_CALL *readToonTable)(void*, MmsHandle, uint32_t model, MmsEvaluationToonTableV1*);
} MmsEvaluationApiV1_7;

/* 1.8: authored bone tracks and editor context on an immutable source. */
#define MMS_MOTION_ACTIVE_MODEL 1u
#define MMS_MOTION_BONE_SELECTED 1u
#define MMS_MOTION_KEY_SELECTED 1u
#define MMS_MOTION_KEY_NATIVE_CONTROLS 2u
#define MMS_MOTION_KEY_PHYSICS_KNOWN 4u
#define MMS_MOTION_KEY_PHYSICS_DISABLED 8u
#define MMS_MOTION_MAX_KEYS_PER_READ 4096u
typedef struct MmsBoneMotionInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, sceneRevision, retainedBytes;
    MmsId activeBone; /* Zero for no current bone in the active model. */
    int32_t playheadFrame;
    uint32_t flags, trackCount, keyCount, ikCount, reserved;
    uint8_t registeredKeyDigest[32]; /* Excludes selections, playhead and live IK switches. */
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
typedef struct MmsEvaluationApiV1_8 {
    MmsEvaluationApiV1_7 base;
    /* UI thread. A zero object selects the current editable model. Uses the
     * existing per-source, per-client and global budgets. */
    MmsResult (MMS_CALL *createBoneMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeBoneMotion)(void*, MmsHandle, MmsBoneMotionInfoV1*);
    MmsResult (MMS_CALL *boneMotionTrackAt)(void*, MmsHandle, uint32_t index, MmsBoneMotionTrackV1*);
    /* Caller storage; copies exactly count keys or leaves output untouched. */
    MmsResult (MMS_CALL *readBoneMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsBoneMotionKeyV1*);
    MmsResult (MMS_CALL *boneMotionIkAt)(void*, MmsHandle, uint32_t index, MmsBoneMotionIkV1*);
} MmsEvaluationApiV1_8;

/* 1.9: replace the registered nonnegative keys in an inclusive interval.
 * A track with zero keys removes its keys in the interval. Frame zero, when
 * included, must be supplied for every target track. Marks on retained
 * frame numbers survive, new keys are unselected. Input selection is ignored. */
#define MMS_MOTION_MAX_KEYS_PER_WRITE 65536u
typedef struct MmsBoneMotionTrackEditV1 {
    MmsId bone;
    MmsSpan keys; /* MmsBoneMotionKeyV1 with native controls and known physics. */
} MmsBoneMotionTrackEditV1;
typedef struct MmsBoneMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan tracks; /* MmsBoneMotionTrackEditV1, one row per target bone. */
} MmsBoneMotionReplaceV1;
typedef struct MmsEvaluationApiV1_9 {
    MmsEvaluationApiV1_8 base;
    /* UI thread. Atomically checks and replaces against the supplied owned
     * motion snapshot. The snapshot remains readable after success. */
    MmsResult (MMS_CALL *replaceBoneMotionRange)(void*, MmsHandle, const MmsBoneMotionReplaceV1*);
} MmsEvaluationApiV1_9;

/* 1.10: one transaction for a signed interval, including across zero.
 * Negative keys may carry legacy linear data with unknown controls and
 * physics, or native controls with an optional explicit physics flag. */
typedef struct MmsEvaluationApiV1_10 {
    MmsEvaluationApiV1_9 base;
    MmsResult (MMS_CALL *replaceSignedBoneMotionRange)(void*, MmsHandle, const MmsBoneMotionReplaceV1*);
} MmsEvaluationApiV1_10;

/* 1.11: immutable registered morph keys and editor selection. */
#define MMS_MOTION_MORPH_SELECTED 1u
#define MMS_MOTION_MORPH_BASE 2u
typedef struct MmsMorphMotionInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, retainedBytes;
    int32_t playheadFrame;
    uint32_t flags; /* MMS_MOTION_ACTIVE_MODEL */
    uint32_t trackCount, keyCount;
    MmsId selectors[4]; /* eyebrow, eyes, mouth, other; zero if unset */
} MmsMorphMotionInfoV1;
typedef struct MmsMorphMotionTrackV1 {
    MmsHeader h;
    MmsId morph;
    uint32_t firstKey, keyCount;
    uint32_t flags, reserved; /* MMS_MOTION_MORPH_* */
} MmsMorphMotionTrackV1;
typedef struct MmsMorphMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags; /* MMS_MOTION_KEY_SELECTED */
    float weight;
    uint32_t reserved;
} MmsMorphMotionKeyV1;
typedef struct MmsEvaluationApiV1_11 {
    MmsEvaluationApiV1_10 base;
    /* UI thread. An all-zero object selects the current editing model. */
    MmsResult (MMS_CALL *createMorphMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeMorphMotion)(void*, MmsHandle, MmsMorphMotionInfoV1*);
    MmsResult (MMS_CALL *morphMotionTrackAt)(void*, MmsHandle, uint32_t index, MmsMorphMotionTrackV1*);
    /* Caller storage; copies exactly count keys or leaves output untouched. */
    MmsResult (MMS_CALL *readMorphMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsMorphMotionKeyV1*);
} MmsEvaluationApiV1_11;

typedef struct MmsMorphMotionTrackEditV1 {
    MmsId morph;
    MmsSpan keys; /* MmsMorphMotionKeyV1, one sorted record per frame. */
} MmsMorphMotionTrackEditV1;
typedef struct MmsMorphMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan tracks; /* MmsMorphMotionTrackEditV1, one row per target. */
} MmsMorphMotionReplaceV1;
typedef struct MmsEvaluationApiV1_12 {
    MmsEvaluationApiV1_11 base;
    /* UI thread. Replaces the inclusive signed interval of each named track
     * in the captured editing model. Supply the zero key if in range.
     * Existing keys keep their marks; new keys start unselected. */
    MmsResult (MMS_CALL *replaceSignedMorphMotionRange)(void*, MmsHandle, const MmsMorphMotionReplaceV1*);
} MmsEvaluationApiV1_12;

/* 1.13: the scene's registered camera keys, in signed frame order. */
#define MMS_CAMERA_MOTION_ACTIVE_CAMERA 1u
#define MMS_CAMERA_MOTION_CURVE_OVERRIDE 2u
#define MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE 16u
#define MMS_CAMERA_MOTION_PARENT_NONE 0u
#define MMS_CAMERA_MOTION_PARENT_BONE 1u
#define MMS_CAMERA_MOTION_PARENT_UNRESOLVED 2u
typedef struct MmsCameraMotionInfoV1 {
    MmsHeader h;
    uint64_t captureId, sceneGeneration, sceneRevision, retainedBytes;
    int32_t playheadFrame;
    uint32_t flags, keyCount, reserved;
} MmsCameraMotionInfoV1;
typedef struct MmsCameraMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags; /* SELECTED, NATIVE_CONTROLS, CAMERA_MOTION_KEY_CURVE_OVERRIDE. */
    double position[3], rotation[3]; /* Euler radians. */
    double distance, fovDegrees;
    MmsObjectRef parentModel;
    MmsId parentBone;
    uint32_t orthographic, parentKind;
    /* Native controls, point-major: X, Y, Z, rotation, distance, FOV.
     * Zero-filled when MMS_MOTION_KEY_NATIVE_CONTROLS is clear. */
    uint8_t interpolation[4][6];
} MmsCameraMotionKeyV1;
typedef struct MmsEvaluationApiV1_13 {
    MmsEvaluationApiV1_12 base;
    /* UI thread. The scene query's flags and reserved fields must be zero. */
    MmsResult (MMS_CALL *createCameraMotionSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeCameraMotion)(void*, MmsHandle, MmsCameraMotionInfoV1*);
    /* Worker-safe; copies exactly count keys or preserves caller storage. */
    MmsResult (MMS_CALL *readCameraMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count, MmsCameraMotionKeyV1*);
} MmsEvaluationApiV1_13;

/* 1.14: replace registered camera keys as one undoable timeline edit. */
typedef struct MmsCameraMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame;
    MmsSpan keys; /* MmsCameraMotionKeyV1 in strictly increasing frame order. */
} MmsCameraMotionReplaceV1;
typedef struct MmsEvaluationApiV1_14 {
    MmsEvaluationApiV1_13 base;
    /* UI thread in camera mode. Supply the zero key when the inclusive range
     * covers zero. Existing frames keep their selection; new frames start
     * unselected. The source remains immutable. */
    MmsResult (MMS_CALL *replaceSignedCameraMotionRange)(void*, MmsHandle, const MmsCameraMotionReplaceV1*);
} MmsEvaluationApiV1_14;

/* 1.15: sample frozen registered camera channels at signed rational seconds. */
typedef struct MmsCameraMotionSampleV1 {
    MmsHeader h;
    double position[3], rotationRadians[3];
    double distance, fovDegrees;
    uint32_t orthographic, parentKind; /* Exact discrete state at the input time. */
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsCameraMotionSampleV1;
typedef struct MmsEvaluationApiV1_15 {
    MmsEvaluationApiV1_14 base;
    /* Worker-safe. Local registered channels only: no external parent
     * transforms or viewport projection. Sources with active free-curve
     * overrides return MMS_E_UNSUPPORTED. */
    MmsResult (MMS_CALL *sampleCameraMotion)(void*, MmsHandle, MmsTime, MmsCameraMotionSampleV1*);
} MmsEvaluationApiV1_15;

/* 1.16: opt-in capture also freezes supported local camera curve overrides.
 * Sample with the inherited sampleCameraMotion. Older capture remains unchanged. */
typedef struct MmsEvaluationApiV1_16 {
    MmsEvaluationApiV1_15 base;
    /* UI thread. The scene query's flags and reserved fields must be zero. */
    MmsResult (MMS_CALL *createCameraSamplingSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
} MmsEvaluationApiV1_16;

/* 1.17: edit the authors of existing negative camera registrations.
 * Time is in absolute signed frames. Groups/opaque editor metadata and
 * playback/device state are not part of these input records. */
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
#define MMS_CAMERA_CURVE_MAX_POINTS 65536u /* Sum across all lanes and parent tracks. */
typedef struct MmsCameraCurvePointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t interpolation; /* Incoming. Rotation lanes use radians and radians/frame. */
    double value, inSlope, outSlope, inWeight, outWeight;
} MmsCameraCurvePointV1;
typedef struct MmsCameraCurveLaneV1 {
    MmsHeader h;
    uint32_t lane, reserved;
    MmsSpan points; /* MmsCameraCurvePointV1, version 1, strictly ordered by frame. */
} MmsCameraCurveLaneV1;
typedef struct MmsCameraCurveParentPointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t parentKind; /* NONE or BONE. */
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsCameraCurveParentPointV1;
typedef struct MmsCameraCurveEditV1 {
    MmsHeader h;
    int32_t frame; /* Existing negative registration and final frame of every input lane. */
    uint32_t flags; /* Zero = author or replace, REMOVE = restore original native/linear timing. */
    MmsSpan lanes; /* MmsCameraCurveLaneV1, version 1; exactly 9 in lane order, or empty for REMOVE. */
    MmsSpan parents; /* MmsCameraCurveParentPointV1, version 1; stepped, or empty for REMOVE. */
} MmsCameraCurveEditV1;
typedef struct MmsCameraCurveReplaceV1 {
    MmsHeader h;
    MmsSpan edits; /* MmsCameraCurveEditV1, version 1, strictly ordered by destination frame. */
} MmsCameraCurveReplaceV1;
typedef struct MmsEvaluationApiV1_17 {
    MmsEvaluationApiV1_16 base;
    /* UI thread in camera mode. One transaction; requires a current owned
     * source from createCameraSamplingSource. The source remains immutable. */
    MmsResult (MMS_CALL *replaceNegativeCameraMotionCurves)(void*, MmsHandle, const MmsCameraCurveReplaceV1*);
} MmsEvaluationApiV1_17;

/* 1.18: replace the authored nonnegative camera track as one edit.
 * Each lane (and parents) starts at frame zero and may end at a different
 * frame. REMOVE keeps the current registered keys and their native timing. */
typedef struct MmsPositiveCameraCurvesV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    MmsSpan lanes;   /* MmsCameraCurveLaneV1, all 9 in order, or empty for REMOVE. */
    MmsSpan parents; /* MmsCameraCurveParentPointV1, stepped, or empty for REMOVE. */
} MmsPositiveCameraCurvesV1;
typedef struct MmsEvaluationApiV1_18 {
    MmsEvaluationApiV1_17 base;
    /* UI thread in camera mode; use a current owned authored sampling source. */
    MmsResult (MMS_CALL *replacePositiveCameraMotionCurves)(void*, MmsHandle, const MmsPositiveCameraCurvesV1*);
} MmsEvaluationApiV1_18;

/* 1.19: the frozen timeline camera and its world/view transforms.
 * Matrices are row-major, multiply row vectors, and use left-handed axes. */
typedef struct MmsCameraTransformV1 {
    MmsHeader h;
    MmsCameraMotionSampleV1 local;
    double worldToView[16], viewToWorld[16];
} MmsCameraTransformV1;
typedef struct MmsEvaluationApiV1_19 {
    MmsEvaluationApiV1_18 base;
    /* Worker-safe. Supply an evaluated scene frame at the same rational time
     * and from the same scene revision for a bound camera. The frame may be
     * zero for an unbound camera. Bound negative time requires a signed
     * scene frame (available in 1.20).
     * Output is written only on success. */
    MmsResult (MMS_CALL *sampleCameraTransform)(void*, MmsHandle camera, MmsHandle evaluatedFrame,
        MmsTime time, MmsCameraTransformV1*);
} MmsEvaluationApiV1_19;

/* 1.20: opt in to freezing negative model motion together with the existing
 * nonnegative scene data. The frame and source use the inherited read APIs. */
#define MMS_EVALUATION_SIGNED_SCENE_SKELETON   0u
#define MMS_EVALUATION_SIGNED_SCENE_MESH       1u
#define MMS_EVALUATION_SIGNED_SCENE_MATERIALS  2u
#define MMS_EVALUATION_SIGNED_SCENE_REFERENCES 3u
typedef struct MmsEvaluationSignedSceneQueryV1 {
    MmsHeader h;
    uint64_t maxRetainedBytes;
    uint32_t kind, reserved;
} MmsEvaluationSignedSceneQueryV1;
typedef struct MmsEvaluationApiV1_20 {
    MmsEvaluationApiV1_19 base;
    /* UI thread. The kind selects the same data as its inherited capture. */
    MmsResult (MMS_CALL *createSignedSceneSource)(void*, const MmsEvaluationSignedSceneQueryV1*, MmsHandle*);
    /* Worker-safe. Owned signed scene source and signed rational seconds.
     * Reuse the inherited frame query layout; flags and reserved stay zero. */
    MmsResult (MMS_CALL *evaluateSignedFrame)(void*, const MmsEvaluationFrameQueryV1*, MmsHandle*);
} MmsEvaluationApiV1_20;

/* 1.21: frozen scene light, self-shadow and gravity tracks. */
#define MMS_ENVIRONMENT_LIGHT 0u
#define MMS_ENVIRONMENT_SHADOW 1u
#define MMS_ENVIRONMENT_GRAVITY 2u
#define MMS_ENVIRONMENT_KEY_AUTHORED 16u
#define MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW 1u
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
    uint32_t keyCounts[3], authoredTracks; /* Bit 1 << track means frozen curve authoring. */
} MmsEnvironmentMotionInfoV1;
typedef struct MmsEnvironmentMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags; /* MMS_MOTION_KEY_SELECTED, MMS_ENVIRONMENT_KEY_AUTHORED. */
    MmsEnvironmentValuesV1 value; /* Active member selected by the track argument. */
} MmsEnvironmentMotionKeyV1;
typedef struct MmsEnvironmentMotionSampleV1 {
    MmsHeader h;
    MmsEnvironmentLightV1 light;
    MmsEnvironmentShadowV1 shadow;
    MmsEnvironmentGravityV1 gravity;
} MmsEnvironmentMotionSampleV1;
typedef struct MmsEvaluationApiV1_21 {
    MmsEvaluationApiV1_20 base;
    /* UI thread. The scene query's flags and reserved fields must be zero. */
    MmsResult (MMS_CALL *createEnvironmentMotionSource)(void*, const MmsEvaluationSceneQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeEnvironmentMotion)(void*, MmsHandle, MmsEnvironmentMotionInfoV1*);
    /* Worker-safe. Signed frame order, caller storage, up to MMS_MOTION_MAX_KEYS_PER_READ. */
    MmsResult (MMS_CALL *readEnvironmentMotionKeys)(void*, MmsHandle, uint32_t track, uint32_t first,
        uint32_t count, MmsEnvironmentMotionKeyV1*);
    /* Worker-safe, at signed rational seconds and 30 frames/sec. Flags are
     * zero or MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW. No partial output. */
    MmsResult (MMS_CALL *sampleEnvironmentMotion)(void*, MmsHandle, MmsTime, uint32_t flags,
        MmsEnvironmentMotionSampleV1*);
} MmsEvaluationApiV1_21;

/* 1.22: replace registrations in one signed environment track. Frozen
 * sources stay readable after submission. This write uses common history. */
typedef struct MmsEnvironmentMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame; /* Inclusive; an interval containing zero must supply a zero row. */
    uint32_t track, reserved; /* MMS_ENVIRONMENT_*; reserved is zero. */
    MmsSpan keys; /* MmsEnvironmentMotionKeyV1 v1, strictly increasing, at most MMS_MOTION_MAX_KEYS_PER_WRITE. */
} MmsEnvironmentMotionReplaceV1;
typedef struct MmsEvaluationApiV1_22 {
    MmsEvaluationApiV1_21 base;
    /* UI thread in idle camera mode. Checks the targeted track against
     * the supplied source. Input accepts MMS_MOTION_KEY_SELECTED as metadata.
     * In an interval that excludes zero an empty span deletes registrations. */
    MmsResult (MMS_CALL *replaceEnvironmentMotionRange)(void*, MmsHandle, const MmsEnvironmentMotionReplaceV1*);
} MmsEvaluationApiV1_22;

/* 1.23: author the interval entering an existing negative environment key. */
#define MMS_ENVIRONMENT_CURVE_LEGACY 0u
#define MMS_ENVIRONMENT_CURVE_NATIVE 1u
#define MMS_ENVIRONMENT_CURVE_AUTHORED 2u
#define MMS_ENVIRONMENT_CURVE_LINEAR 0u
#define MMS_ENVIRONMENT_CURVE_STEP 1u
#define MMS_ENVIRONMENT_CURVE_BEZIER 2u
#define MMS_ENVIRONMENT_CURVE_MAX_EDITS 256u
#define MMS_ENVIRONMENT_CURVE_MAX_POINTS 65536u /* Sum across the request. */
typedef struct MmsEnvironmentCurvePointV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t interpolation; /* Incoming MMS_ENVIRONMENT_CURVE_* interpolation. */
    double value, inSlope, outSlope, inWeight, outWeight;
} MmsEnvironmentCurvePointV1;
typedef struct MmsEnvironmentCurveLaneV1 {
    MmsHeader h;
    uint32_t lane, reserved; /* Lane ordinal; reserved is zero. */
    MmsSpan points; /* MmsEnvironmentCurvePointV1 v1 in strictly increasing order. */
} MmsEnvironmentCurveLaneV1;
typedef struct MmsEnvironmentCurveEditV1 {
    MmsHeader h;
    int32_t frame; /* Existing strictly negative destination. */
    uint32_t mode; /* MMS_ENVIRONMENT_CURVE_LEGACY, _NATIVE, or _AUTHORED. */
    MmsSpan lanes; /* MmsEnvironmentCurveLaneV1 v1; empty for native and legacy modes. */
} MmsEnvironmentCurveEditV1;
typedef struct MmsEnvironmentCurveReplaceV1 {
    MmsHeader h;
    uint32_t track, reserved; /* MMS_ENVIRONMENT_* track; reserved is zero. */
    MmsSpan edits; /* MmsEnvironmentCurveEditV1 v1 in strictly increasing frame order. */
} MmsEnvironmentCurveReplaceV1;
typedef struct MmsEvaluationApiV1_23 {
    MmsEvaluationApiV1_22 base;
    /* UI thread in idle camera mode. All rows commit together. For authored mode
     * use all lanes in order (light: direction XYZ, RGB; shadow: mode, distance;
     * gravity: acceleration, direction XYZ, noise, enable). Each lane spans the
     * previous key to the destination, or just the destination at the first key.
     * The authored endpoint updates the registration. Native and legacy preserve
     * the registered values. Previously captured sources stay immutable. */
    MmsResult (MMS_CALL *replaceNegativeEnvironmentCurves)(void*, MmsHandle, const MmsEnvironmentCurveReplaceV1*);
} MmsEvaluationApiV1_23;

/* 1.24: replace all nonnegative free curves of one environment track. */
#define MMS_ENVIRONMENT_CURVE_REMOVE 1u
typedef struct MmsPositiveEnvironmentCurvesV1 {
    MmsHeader h;
    uint32_t track, flags; /* MMS_ENVIRONMENT_* track; flags zero or MMS_ENVIRONMENT_CURVE_REMOVE. */
    MmsSpan lanes; /* MmsEnvironmentCurveLaneV1 v1, in the same lane order as 1.23. */
} MmsPositiveEnvironmentCurvesV1;
typedef struct MmsEvaluationApiV1_24 {
    MmsEvaluationApiV1_23 base;
    /* UI thread in idle camera mode. Each lane starts at zero and may use
     * different keyframes; their union becomes the native registration mirror.
     * Removal accepts an empty typed span and retains the existing native keys.
     * Negative registrations and their authors remain in the scene. */
    MmsResult (MMS_CALL *replacePositiveEnvironmentCurves)(void*, MmsHandle, const MmsPositiveEnvironmentCurvesV1*);
} MmsEvaluationApiV1_24;

/* 1.25: author the interval from the last negative environment key to zero. */
typedef struct MmsEnvironmentTailInfoV1 {
    MmsHeader h;
    uint32_t track, mode; /* MMS_ENVIRONMENT_* track and MMS_ENVIRONMENT_CURVE_* mode. */
    int32_t firstFrame; /* Last negative key, or zero when there are no negative keys. */
    uint32_t reserved;
} MmsEnvironmentTailInfoV1;
typedef struct MmsEnvironmentTailEditV1 {
    MmsHeader h;
    uint32_t track, mode; /* MMS_ENVIRONMENT_* track and MMS_ENVIRONMENT_CURVE_* mode. */
    MmsSpan lanes; /* MmsEnvironmentCurveLaneV1 v1; empty for native and legacy modes. */
} MmsEnvironmentTailEditV1;
typedef struct MmsEvaluationApiV1_25 {
    MmsEvaluationApiV1_24 base;
    /* Worker-safe. Describe the tail mode and its anchor on a frozen source. */
    MmsResult (MMS_CALL *describeEnvironmentTail)(void*, MmsHandle, uint32_t track, MmsEnvironmentTailInfoV1*);
    /* UI thread in idle camera mode. Authored lanes start at the current last
     * negative key and end at zero. The tail applies strictly between those
     * endpoints. Exact registered frames and nonnegative playback keep their
     * own samples. Native and authored modes require a negative registration.
     * Legacy clears the tail. Captured sources remain immutable. */
    MmsResult (MMS_CALL *replaceEnvironmentTailCurves)(void*, MmsHandle, const MmsEnvironmentTailEditV1*);
} MmsEvaluationApiV1_25;

/* 1.26: frozen accessory registrations and local playback channels. */
#define MMS_EVALUATION_SERVICE_VERSION_1_26 26u
#define MMS_EVALUATION_CAP_ACCESSORY_MOTION 128u
#define MMS_ACCESSORY_MOTION_PARENT_NONE 0u
#define MMS_ACCESSORY_MOTION_PARENT_BONE 1u
#define MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED 2u
typedef struct MmsAccessoryMotionPoseV1 {
    MmsHeader h;
    float position[3], rotation[3]; /* Host scene units and local XYZ Euler radians. */
    float scale, opacity; /* Scale multiplier and stored opacity. */
    uint32_t visible, shadowEnabled, parentKind, reserved;
    /* Only populated for MMS_ACCESSORY_MOTION_PARENT_BONE. */
    MmsObjectRef parentModel;
    MmsId parentBone;
} MmsAccessoryMotionPoseV1;
typedef struct MmsAccessoryMotionKeyV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t flags; /* MMS_MOTION_KEY_SELECTED. */
    MmsAccessoryMotionPoseV1 pose;
} MmsAccessoryMotionKeyV1;
typedef struct MmsAccessoryMotionSourceInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t captureId, sceneGeneration, sceneRevision, retainedBytes;
    uint32_t keyCount, flags; /* Flags are zero. */
} MmsAccessoryMotionSourceInfoV1;
typedef struct MmsEvaluationApiV1_26 {
    MmsEvaluationApiV1_25 base;
    /* UI-thread capture. query.object must be an MMS_OBJECT_ACCESSORY identity
     * from mms.scene. Retain and release are shared with the base service. */
    MmsResult (MMS_CALL *createAccessoryMotionSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeAccessoryMotion)(void*, MmsHandle, MmsAccessoryMotionSourceInfoV1*);
    /* Worker-safe. Reads the exact range in increasing order, including frame zero.
     * count is bounded by MMS_MOTION_MAX_KEYS_PER_READ. */
    MmsResult (MMS_CALL *readAccessoryMotionKeys)(void*, MmsHandle, uint32_t first, uint32_t count,
        MmsAccessoryMotionKeyV1*);
    /* Worker-safe signed rational seconds at 30 fps. Evaluates frozen local
     * playback channels and the chosen attachment identity. Sources survive
     * object removal and project replacement. */
    MmsResult (MMS_CALL *sampleAccessoryMotion)(void*, MmsHandle, MmsTime, MmsAccessoryMotionPoseV1*);
} MmsEvaluationApiV1_26;

/* 1.27: the frozen accessory local-to-world transform used for placement. */
#define MMS_EVALUATION_SERVICE_VERSION_1_27 27u
#define MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM 256u
typedef struct MmsAccessoryTransformV1 {
    MmsHeader h;
    MmsAccessoryMotionPoseV1 local;
    /* Row-major, row-vector, left-handed. Includes the native factor of ten
     * on the stored accessory scale. Zero and negative scale are valid. */
    float localToWorld[16];
} MmsAccessoryTransformV1;
typedef struct MmsEvaluationApiV1_27 {
    MmsEvaluationApiV1_26 base;
    /* Worker-safe. For a bound accessory provide a scene frame at the same
     * rational time, scene revision and host revision. Signed time with a
     * bone parent requires a signed scene frame. An unbound accessory accepts
     * a zero frame handle. An unresolved parent returns MMS_E_NOT_FOUND.
     * Output is written only on success. */
    MmsResult (MMS_CALL *sampleAccessoryTransform)(void*, MmsHandle accessory, MmsHandle evaluatedFrame,
        MmsTime time, MmsAccessoryTransformV1*);
} MmsEvaluationApiV1_27;

/* 1.28: replace registered accessory keys as one host history operation. */
#define MMS_EVALUATION_SERVICE_VERSION_1_28 28u
#define MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE 512u
typedef struct MmsAccessoryMotionReplaceV1 {
    MmsHeader h;
    int32_t firstFrame, lastFrame; /* Inclusive, signed timeline frames. */
    MmsSpan keys; /* MmsAccessoryMotionKeyV1 v1, in strictly increasing frame order. */
} MmsAccessoryMotionReplaceV1;
typedef struct MmsEvaluationApiV1_28 {
    MmsEvaluationApiV1_27 base;
    /* UI thread in idle camera mode. Uses a current owned accessory source.
     * An interval containing zero must supply a zero key. An empty typed span
     * deletes registrations from a range excluding zero. The selected flag
     * is accepted as metadata. Existing authoring is protected. */
    MmsResult (MMS_CALL *replaceAccessoryMotionRange)(void*, MmsHandle, const MmsAccessoryMotionReplaceV1*);
} MmsEvaluationApiV1_28;

/* 1.29: replace the curve entering an existing negative accessory key. */
#define MMS_EVALUATION_SERVICE_VERSION_1_29 29u
#define MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE 1024u
#define MMS_ACCESSORY_CURVE_LEGACY 0u
#define MMS_ACCESSORY_CURVE_NATIVE 1u
#define MMS_ACCESSORY_CURVE_AUTHORED 2u
#define MMS_ACCESSORY_CURVE_MAX_EDITS 256u
#define MMS_ACCESSORY_CURVE_MAX_POINTS 65536u /* Scalar points and parent points together. */
typedef struct MmsAccessoryCurveEditV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t mode; /* MMS_ACCESSORY_CURVE_*. */
    /* MmsEnvironmentCurveLaneV1 v1. XYZ, rotation XYZ (radians and
     * radians/frame), scale, opacity, visibility, then shadow. The final two
     * use only step interpolation. Empty for Native and Legacy. */
    MmsSpan lanes;
    /* Stepped MmsCameraCurveParentPointV1 v1, or empty for Native and Legacy. */
    MmsSpan parents;
} MmsAccessoryCurveEditV1;
typedef struct MmsAccessoryCurveReplaceV1 {
    MmsHeader h;
    MmsSpan edits; /* MmsAccessoryCurveEditV1 v1, sorted by destination. */
} MmsAccessoryCurveReplaceV1;
typedef struct MmsEvaluationApiV1_29 {
    MmsEvaluationApiV1_28 base;
    /* UI thread in idle camera mode. Authored lanes and parents span the
     * predecessor through the destination, or just the first registration.
     * Authored updates the endpoint; Native and Legacy preserve its values.
     * All edits share one history entry. Existing captures stay immutable. */
    MmsResult (MMS_CALL *replaceNegativeAccessoryMotionCurves)(void*, MmsHandle, const MmsAccessoryCurveReplaceV1*);
} MmsEvaluationApiV1_29;

/* 1.30: replace or remove an accessory's nonnegative free curves. */
#define MMS_EVALUATION_SERVICE_VERSION_1_30 30u
#define MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE 2048u
#define MMS_ACCESSORY_POSITIVE_CURVE_REMOVE 1u
typedef struct MmsPositiveAccessoryCurvesV1 {
    MmsHeader h;
    uint32_t flags, reserved; /* Zero flags or REMOVE; reserved is zero. */
    MmsSpan lanes;   /* MmsEnvironmentCurveLaneV1 v1, in the order and units used by 1.29. */
    MmsSpan parents; /* Stepped MmsCameraCurveParentPointV1 v1. */
} MmsPositiveAccessoryCurvesV1;
typedef struct MmsEvaluationApiV1_30 {
    MmsEvaluationApiV1_29 base;
    /* UI thread in idle camera mode. Each lane and the parent sequence
     * starts at zero and can end at a different frame. Their union becomes
     * the native registration mirror. REMOVE accepts two empty typed spans
     * and retains the mirror. Negative registrations and curves stay intact. */
    MmsResult (MMS_CALL *replacePositiveAccessoryMotionCurves)(void*, MmsHandle,
        const MmsPositiveAccessoryCurvesV1*);
} MmsEvaluationApiV1_30;

/* 1.31: author the interval from an accessory's last negative key to zero. */
#define MMS_EVALUATION_SERVICE_VERSION_1_31 31u
#define MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE 4096u
typedef struct MmsAccessoryTailInfoV1 {
    MmsHeader h;
    int32_t firstFrame; /* Last negative key, or zero if there is none. */
    uint32_t mode; /* Active MMS_ACCESSORY_CURVE_* mode. */
} MmsAccessoryTailInfoV1;
typedef struct MmsAccessoryTailEditV1 {
    MmsHeader h;
    uint32_t mode, reserved; /* MMS_ACCESSORY_CURVE_* mode; reserved is zero. */
    MmsSpan lanes;   /* MmsEnvironmentCurveLaneV1 v1, in the order and units used by 1.29. */
    MmsSpan parents; /* Stepped MmsCameraCurveParentPointV1 v1. */
} MmsAccessoryTailEditV1;
typedef struct MmsEvaluationApiV1_31 {
    MmsEvaluationApiV1_30 base;
    /* Worker-safe read of the anchor and active mode on a frozen source. */
    MmsResult (MMS_CALL *describeAccessoryTail)(void*, MmsHandle, MmsAccessoryTailInfoV1*);
    /* UI thread in idle camera mode. Authored lanes and parents span the last
     * negative registration through zero and apply only to the open interval.
     * Native and Legacy accept two empty typed spans. Legacy clears the tail.
     * Native and Authored require a negative registration. */
    MmsResult (MMS_CALL *replaceAccessoryTailCurves)(void*, MmsHandle, const MmsAccessoryTailEditV1*);
} MmsEvaluationApiV1_31;

/* 1.32: ordered PMX 2.1 impulse inputs at a frozen scene-frame time. */
#define MMS_EVALUATION_SERVICE_VERSION_1_32 32u
#define MMS_EVALUATION_CAP_IMPULSE_INPUTS 8192u
#define MMS_EVALUATION_IMPULSE_LOCAL 1u
#define MMS_EVALUATION_IMPULSE_RESET 2u
typedef struct MmsEvaluationImpulseV1 {
    MmsHeader h;
    uint32_t rigidIndex, flags; /* Model-local PMX rigid-body index. */
    float weight; /* Effective direct or one-level group weight. */
    float linearImpulse[3], angularImpulse[3]; /* Unweighted PMX vectors. */
} MmsEvaluationImpulseV1;

typedef struct MmsEvaluationApiV1_32 {
    MmsEvaluationApiV1_31 base;
    /* Worker-safe reads of a caller-owned scene frame. An empty list is valid.
     * RESET clears velocity and force accumulators. LOCAL rotates non-reset
     * impulses by the body's orientation at application time. The caller's
     * solver determines body participation and applies each weight once. */
    MmsResult (MMS_CALL *frameImpulseCount)(void*, MmsHandle, uint32_t model, uint32_t* out);
    MmsResult (MMS_CALL *frameImpulseAt)(void*, MmsHandle, uint32_t model, uint32_t index,
        MmsEvaluationImpulseV1* out);
} MmsEvaluationApiV1_32;

#define MMS_EVALUATION_SERVICE_VERSION_1_33 33u
#define MMS_EVALUATION_CAP_BONE_MOTION_BATCH 16384u
#define MMS_BONE_MOTION_BATCH_MAX_MODELS 128u
typedef struct MmsBoneMotionBatchModelV1 {
    MmsHandle source;
    MmsBoneMotionReplaceV1 range;
} MmsBoneMotionBatchModelV1;
typedef struct MmsBoneMotionBatchV1 {
    MmsHeader h;
    MmsSpan models; /* MmsBoneMotionBatchModelV1, one row per live model. */
} MmsBoneMotionBatchV1;
typedef struct MmsEvaluationApiV1_33 {
    MmsEvaluationApiV1_32 base;
    /* UI thread. Atomically replace nonnegative registered ranges in one
       host history entry. All snapshots must be owned and current. */
    MmsResult (MMS_CALL *replaceBoneMotionBatch)(void*, const MmsBoneMotionBatchV1*);
} MmsEvaluationApiV1_33;

#define MMS_EVALUATION_SERVICE_VERSION_1_34 34u
#define MMS_EVALUATION_CAP_SIGNED_BONE_MOTION_BATCH 32768u
typedef struct MmsEvaluationApiV1_34 {
    MmsEvaluationApiV1_33 base;
    /* UI thread. A batch can replace signed intervals, including across zero.
       Key/control semantics match replaceSignedBoneMotionRange. */
    MmsResult (MMS_CALL *replaceSignedBoneMotionBatch)(void*, const MmsBoneMotionBatchV1*);
} MmsEvaluationApiV1_34;

#define MMS_EVALUATION_SERVICE_VERSION_1_35 35u
#define MMS_EVALUATION_CAP_ACCESSORY_MESH 65536u
#define MMS_ACCESSORY_MESH_VISIBLE 1u
typedef struct MmsAccessoryMeshSampleQueryV1 {
    MmsHeader h;
    MmsHandle source, sceneFrame; /* sceneFrame is required for a bone parent. */
    MmsTime time;
    uint64_t maxRetainedBytes; /* Zero selects the service limit. */
} MmsAccessoryMeshSampleQueryV1;
typedef struct MmsAccessoryMeshFrameInfoV1 {
    MmsHeader h;
    MmsObjectRef object;
    MmsTime time;
    uint32_t vertexCount, indexCount, materialCount, flags;
    MmsAccessoryTransformV1 placement;
} MmsAccessoryMeshFrameInfoV1;
typedef struct MmsEvaluationApiV1_35 {
    MmsEvaluationApiV1_34 base;
    /* UI-thread capture of one accessory's local geometry, animation and
       attachment. Source also supports accessory motion and transform reads. */
    MmsResult (MMS_CALL *createAccessoryMeshSource)(void*, const MmsEvaluationSourceQueryV1*, MmsHandle*);
    /* Worker-safe. Uses signed rational time and immutable input handles.
       sceneFrame, if supplied, must be from the exact time and capture
       revision. Retain and release the returned frame via the base API. */
    MmsResult (MMS_CALL *sampleAccessoryMesh)(void*, const MmsAccessoryMeshSampleQueryV1*, MmsHandle*);
    MmsResult (MMS_CALL *describeAccessoryMeshFrame)(void*, MmsHandle, MmsAccessoryMeshFrameInfoV1*);
    /* Local-space vertices with no additional UVs. Index and material segment
       reads use the sampled topology, which may change between frames. */
    MmsResult (MMS_CALL *readAccessoryMeshVertices)(void*, MmsHandle, uint32_t first, uint32_t count, MmsEvaluationMeshVertexV1*);
    MmsResult (MMS_CALL *readAccessoryMeshIndices)(void*, MmsHandle, uint32_t first, uint32_t count, uint32_t*);
    MmsResult (MMS_CALL *readAccessoryMeshMaterials)(void*, MmsHandle, uint32_t first, uint32_t count, MmsEvaluationMeshMaterialV1*);
} MmsEvaluationApiV1_35;

#pragma pack(pop)
#endif
