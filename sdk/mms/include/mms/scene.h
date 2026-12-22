#ifndef MMS_SCENE_H
#define MMS_SCENE_H
#include "plugin.h"
#define MMS_STAGE_BIND 0u
#define MMS_STAGE_MORPH 1u
#define MMS_STAGE_ANIMATED 2u
#define MMS_STAGE_PHYSICS 3u
#define MMS_STAGE_LAYER 4u
#define MMS_SCENE_CURRENT_TIME 1u
#define MMS_CHANNEL_MESH 1u
#define MMS_CHANNEL_BONES 2u
#define MMS_CHANNEL_BINDING 4u
#define MMS_CHANNEL_RIGIDS 8u
#define MMS_CHANNEL_JOINTS 16u
#define MMS_CHANNEL_SHAPES 32u
#define MMS_CHANNEL_MORPHS 64u
#define MMS_CHANNEL_MATERIALS 128u
#define MMS_CHANNEL_TEXTURES 256u
#define MMS_CHANNEL_DRAW_ORDER 512u
#define MMS_OBJECT_MODEL 1u
#define MMS_OBJECT_ACCESSORY 2u
/* Live editor switches reported by mms.scene 1.2. */
#define MMS_SCENE_EDITOR_GROUND_SHADOW              (UINT64_C(1) << 0)
#define MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY     (UINT64_C(1) << 1)
#define MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING      (UINT64_C(1) << 2)
#define MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME    (UINT64_C(1) << 3)
#define MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY (UINT64_C(1) << 4)
#define MMS_SCENE_EDITOR_SELF_SHADOW                (UINT64_C(1) << 5)
#define MMS_SCENE_EDITOR_BLACK_BACKGROUND           (UINT64_C(1) << 6)
#define MMS_SCENE_EDITOR_CHARACTER_HIDDEN           (UINT64_C(1) << 7)
#define MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE          (UINT64_C(1) << 8)
#define MMS_SCENE_EDITOR_FLOOR_VISIBLE              (UINT64_C(1) << 9)
#define MMS_SCENE_EDITOR_WIREFRAME                  (UINT64_C(1) << 10)
/* Source model draw flags reported by MmsMaterialV1.flags.
   PMX preserves the material flag byte. PMD supplies the edge flag only. */
#define MMS_SCENE_MATERIAL_DOUBLE_SIDED       0x01u
#define MMS_SCENE_MATERIAL_GROUND_SHADOW      0x02u
#define MMS_SCENE_MATERIAL_CAST_SELF_SHADOW   0x04u
#define MMS_SCENE_MATERIAL_RECEIVE_SELF_SHADOW 0x08u
#define MMS_SCENE_MATERIAL_EDGE               0x10u
#define MMS_SCENE_MATERIAL_VERTEX_COLOR       0x20u
#define MMS_SCENE_MATERIAL_POINT              0x40u
#define MMS_SCENE_MATERIAL_LINE               0x80u
#define MMS_SCENE_EDIT_SERVICE "mms.scene.edit"
#define MMS_VERTEX_EDGE_DISABLED 1u
#define MMS_WEIGHT_BDEF1 0u
#define MMS_WEIGHT_BDEF2 1u
#define MMS_WEIGHT_BDEF4 2u
#define MMS_WEIGHT_SDEF 3u
#define MMS_WEIGHT_QDEF 4u
#define MMS_WEIGHT_NONE 0xffffffffu
#define MMS_MORPH_GROUP 0u
#define MMS_MORPH_VERTEX 1u
#define MMS_MORPH_BONE 2u
#define MMS_MORPH_UV 3u
#define MMS_MORPH_UV1 4u
#define MMS_MORPH_UV2 5u
#define MMS_MORPH_UV3 6u
#define MMS_MORPH_UV4 7u
#define MMS_MORPH_MATERIAL 8u
#define MMS_MORPH_FLIP 9u
#define MMS_MORPH_IMPULSE 10u
#define MMS_MORPH_BASE 1u
#define MMS_MORPH_PANEL_SHIFT 8u
#define MMS_MORPH_PANEL_MASK 0x700u
#define MMS_MORPH_MULTIPLY 0u
#define MMS_MORPH_ADD 1u
#define MMS_SHAPE_SPHERE 0u
#define MMS_SHAPE_BOX 1u
#define MMS_SHAPE_CAPSULE 2u
#define MMS_JOINT_SPRING6DOF 0u
#pragma pack(push, 8)
typedef struct MmsSceneQueryV1 {
	MmsHeader h;
	uint32_t stage, flags;
	uint64_t channels;
	MmsId layerId;
	MmsTime time;
	MmsSpan objects;
} MmsSceneQueryV1;
typedef struct MmsSnapshotV1 {
	MmsHeader h;
	MmsHandle handle;
	uint64_t sceneRevision, structureRevision, poseRevision;
} MmsSnapshotV1;
typedef struct MmsObjectV1 {
	MmsHeader h;
	MmsObjectRef object;
	uint32_t kind, visible;
	MmsString name, sourcePath;
	float world[16];
	uint64_t structureRevision, meshRevision, materialRevision, poseRevision;
} MmsObjectV1;
/* Bind stage only. One record per requested object. Equal ranks are ordered
   by the original snapshot order. Slots are local to each object kind. */
typedef struct MmsDrawOrderV1 {
	MmsHeader h;
	int32_t rank;
	uint32_t slot;
} MmsDrawOrderV1;
/* Bind-stage cache keys for one previously captured object. Compare only
   like fields of the same object generation. observedChannels covers data
   captured so far. Reacquire when required bits are absent or dirty, even
   if the published revision numbers still match. Unobserved detail
   revisions are zero. Pose is the fixed bind pose, not a playback clock. */
typedef struct MmsSceneRevisionsV1 {
	MmsHeader h;
	uint64_t observedChannels, dirtyChannels;
	uint64_t structureRevision, meshRevision, materialRevision, poseRevision;
	uint64_t topologyRevision, vertexRevision, bindingRevision, textureRevision;
} MmsSceneRevisionsV1;
typedef struct MmsVertexV1 {
	float position[3], normal[3], uv[2], additionalUv[16], edgeScale;
	MmsId sourceVertex;
	uint32_t flags, reserved;
} MmsVertexV1;
typedef struct MmsTriangleV1 { uint32_t vertex[3], reserved; MmsId material; } MmsTriangleV1;
typedef struct MmsMeshV1 { MmsHeader h; MmsSpan vertices, triangles; float boundsMin[3], boundsMax[3]; } MmsMeshV1;
typedef struct MmsWeightV1 {
	MmsId bones[4];
	float weights[4], sdefCenter[3], sdefR0[3], sdefR1[3];
	uint32_t type;
} MmsWeightV1;
typedef struct MmsBoneV1 {
	MmsHeader h;
	MmsId id, sourceId, parentId;
	MmsString name;
	float local[16], world[16], bindWorld[16], inverseBindWorld[16];
	uint32_t flags, reserved;
} MmsBoneV1;
typedef struct MmsBindingV1 { MmsHeader h; MmsSpan bindVertices, morphVertices, weights, vertexBindings; } MmsBindingV1;
/* vertexBindings contains uint32_t indices into bindVertices. At stage BIND,
   morphVertices equals bindVertices. SDEF R0/R1 are offsets from the weighted
   pivot, not the absolute R0/R1 stored in a PMX file. Unused fields are zero. */
typedef struct MmsMorphV1 {
	MmsHeader h;
	MmsId id, sourceId;
	MmsString name;
	uint32_t kind, flags;
	float value;
	uint32_t reserved;
	MmsSpan elements;
} MmsMorphV1;
typedef struct MmsMorphGroupElementV1 { MmsId morph; float weight; uint32_t reserved; } MmsMorphGroupElementV1;
/* Flip entries are ordered choices with replacement weights. Preserve duplicates. */
typedef MmsMorphGroupElementV1 MmsMorphFlipElementV1;
/* A zero rigid ID denotes the PMX -1 reference. Local is 0 (world) or 1 (body).
   Both vectors retain the authored values, including the all-zero reset. */
typedef struct MmsMorphImpulseElementV1 {
    MmsId rigid;
    uint32_t local, reserved;
    float velocity[3], torque[3];
} MmsMorphImpulseElementV1;
typedef struct MmsMorphVertexElementV1 { MmsId vertex; float offset[3]; uint32_t reserved; } MmsMorphVertexElementV1;
typedef struct MmsMorphBoneElementV1 { MmsId bone; float translation[3], rotation[4]; uint32_t reserved; } MmsMorphBoneElementV1;
typedef struct MmsMorphUvElementV1 { MmsId vertex; float offset[4]; } MmsMorphUvElementV1;
/* A zero material ID means all materials. rotation uses x,y,z,w. */
typedef struct MmsMorphMaterialElementV1 {
	MmsId material;
	uint32_t operation, reserved;
	float diffuse[4], specular[3], power, ambient[3], edgeColor[4], edgeSize;
	float texture[4], sphere[4], toon[4];
} MmsMorphMaterialElementV1;
typedef struct MmsRigidV1 {
	MmsHeader h;
	MmsId id, sourceId, boneId, shapeId;
	float world[16], bodyToBone[16], mass, inertia[9], linearVelocity[3], angularVelocity[3], damping[2], friction, restitution;
	uint32_t mode, group, collisionMask, flags;
} MmsRigidV1;
typedef struct MmsJointV1 {
	MmsHeader h;
	MmsId id, sourceId, objectA, bodyA, objectB, bodyB;
	float frameA[16], frameB[16], linearLower[3], linearUpper[3], angularLower[3], angularUpper[3], springs[6], damping[6];
	uint32_t kind, collideConnected;
} MmsJointV1;
typedef struct MmsShapeV1 {
	MmsHeader h;
	MmsId id, sourceId;
	uint32_t kind, flags;
	float size[3];
	uint32_t reserved;
	MmsSpan vertices, indices, children;
} MmsShapeV1;
typedef struct MmsMaterialV1 {
	MmsHeader h;
	MmsId id, sourceId;
	MmsString name;
	float diffuse[4], ambient[3], specular[3], power, edgeColor[4], edgeSize;
	uint32_t flags, sphereMode; /* flags uses MMS_SCENE_MATERIAL_* */
	MmsId texture, sphere, toon;
	float textureMul[4], textureAdd[4], sphereMul[4], sphereAdd[4], toonMul[4], toonAdd[4];
} MmsMaterialV1;
typedef struct MmsTextureV1 {
	MmsHeader h;
	MmsId id;
	MmsString path;
	/* Named cached texture, mip level zero. Format is the numeric D3DFORMAT.
	   Unknown dimensions, format or color space are zero. */
	uint32_t width, height, format, colorSpace;
	/* Opaque cache generation. Other entries may invalidate it as well. */
	uint64_t revision;
} MmsTextureV1;
typedef struct MmsSceneEditorFlagsV1 {
	MmsHeader h;
	/* An enabled bit is meaningful when its known bit is set. */
	uint64_t known, enabled;
} MmsSceneEditorFlagsV1;
/* Live object enumeration has its own content generation. revision does not
   describe scene pose, geometry, materials or individual channel revisions. */
typedef struct MmsSceneObjectListV1 {
	MmsHeader h;
	uint64_t revision;
	uint32_t models, accessories;
} MmsSceneObjectListV1;
typedef struct MmsSceneLiveObjectV1 {
	MmsHeader h;
	MmsObjectRef object;
	uint32_t kind, boneCount;
} MmsSceneLiveObjectV1;
typedef struct MmsSceneAttachmentV1 {
	MmsHeader h;
	MmsObjectRef parentObject;
	MmsId parentBone;
	/* Current BONES channel order, meaningful only with the stable identities.
	   Unparented: both identities and generation are zero, index is UINT32_MAX. */
	uint32_t parentBoneIndex, reserved;
} MmsSceneAttachmentV1;
#define MMS_SCENE_NAME_OBJECT 0u
#define MMS_SCENE_NAME_BONE 1u
#define MMS_SCENE_NAME_MORPH 2u
#define MMS_SCENE_NAME_MATERIAL 3u
#define MMS_SCENE_NAME_RENDER_MATERIAL 4u
#define MMS_SCENE_NAME_PRIMARY 0u
#define MMS_SCENE_NAME_ALTERNATE 1u
#define MMS_SCENE_NAME_UI 2u
#define MMS_SCENE_NAME_RAW 0u
#define MMS_SCENE_NAME_DISPLAY 1u
#define MMS_SCENE_NAME_MAX_UTF8_BYTES (UINT64_C(1024) * 1024)
#define MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES (UINT64_C(1024) * 1024)
typedef struct MmsSceneNameQueryV1 {
	MmsHeader h;
	MmsObjectRef object;
	MmsId expectedElement;
	uint32_t kind, index, language, form;
} MmsSceneNameQueryV1;
typedef struct MmsSceneNameInfoV1 {
	MmsHeader h;
	MmsId element;
	uint64_t utf8Bytes;
} MmsSceneNameInfoV1;
typedef struct MmsSceneSourcePathInfoV1 {
	MmsHeader h;
	uint64_t utf8Bytes;
} MmsSceneSourcePathInfoV1;
/* Unified V1.0 scene service table. */
typedef struct MmsSceneApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *acquire)(void*, const MmsSceneQueryV1*, MmsSnapshotV1*);
	void (MMS_CALL *release)(void*, MmsHandle);
	MmsResult (MMS_CALL *objects)(void*, MmsHandle, MmsSpan*);
	MmsResult (MMS_CALL *readChannel)(void*, MmsHandle, MmsObjectRef, uint32_t, MmsSpan*);
	/* UI thread. Copy the resident level-zero pixels identified by a bind
	   snapshot's TEXTURES channel. A cache revision mismatch returns STALE.
	   On success the caller owns an immutable mms.render.image handle. It can
	   be mapped on a worker and released independently of the scene snapshot.
	   Missing resources return NOT_FOUND, unsupported sources return
	   UNSUPPORTED and a failed pixel read returns FAILED. On failure out is unchanged. */
	MmsResult (MMS_CALL *acquireTextureImage)(void*, MmsHandle snapshot, MmsObjectRef object,
	                                         MmsId texture, MmsHandle* out);
	/* UI thread. Initialize out->h to {sizeof(*out), 1, 0}. Reads current
	   editor switches without acquiring a snapshot. Failure leaves out unchanged. */
	MmsResult (MMS_CALL *readEditorFlags)(void*, MmsSceneEditorFlagsV1* out);
	/* UI thread. Initialize out->h to {sizeof(*out), 1, 0}. May prepare object
	   identities and enumeration metadata; never captures geometry, text or a
	   scene snapshot. The revision identifies this live list's content only.
	   These three live methods are available together or are all null. */
	MmsResult (MMS_CALL *describeLiveObjects)(void*, MmsSceneObjectListV1* out);
	/* UI thread. Reads the prepared list at revision; kind is MODEL or ACCESSORY.
	   Same-kind order matches mms.scene object enumeration. first/count refer to
	   that dense order, not host slots; positions need not survive a revision.
	   The fixed-layout output records need no initialized headers. A zero count
	   permits null out but still validates revision and range. No snapshot is
	   acquired. All output records are copied together; failures change none. */
	MmsResult (MMS_CALL *readLiveObjects)(void*, uint64_t revision, uint32_t kind,
	                                   uint32_t first, uint32_t count, MmsSceneLiveObjectV1* out);
	/* UI thread. Initialize out->h to {sizeof(*out), 1, 0}. Reads the current
	   accessory attachment, including unregistered drafts and playback state;
	   this is not motion-track sampling. It neither allocates nor scans the
	   scene. A valid unparented object succeeds with the empty relation above.
	   An unknown object returns NOT_FOUND. An unprepared relation mapping or
	   an invalidated object returns NOT_READY or STALE;
	   invalid parent bindings are rejected, never reported as unparented.
	   Failure leaves out unchanged. */
	MmsResult (MMS_CALL *readAccessoryAttachment)(void*, MmsObjectRef object,
	                                          MmsSceneAttachmentV1* out);
	/* UI thread, independently optional. Query and info headers must have the
	   exact current sizes and version 1.0. Names are copied UTF-8 without embedded
	   NULs, at most MMS_SCENE_NAME_MAX_UTF8_BYTES payload bytes. utf8Bytes excludes
	   the terminating NUL. null utf8/capacity zero describes only; a text buffer
	   needs at least utf8Bytes+1 bytes. Insufficient space returns MEMORY without
	   changing either output. Nonnull text with zero capacity returns MEMORY;
	   null text with nonzero capacity returns ARGUMENT. Metadata and the actual
	   text output range must not overlap. The query is copied before publication
	   and may overlap an output. Other failures also leave all output unchanged.
	   OBJECT requires index zero and returns the object's stable ID. Source
	   BONE/MORPH/MATERIAL return a nonzero stable element ID; a nonzero expected
	   ID that no longer matches returns STALE. RENDER_MATERIAL describes current
	   render-order names without claiming a canonical source element: its ID is
	   zero and a nonzero expectedElement returns UNSUPPORTED. RAW preserves name
	   identity, while DISPLAY applies host label/fallback rules. No snapshot,
	   motion sampling, geometry capture or implicit scene edit is performed. */
	MmsResult (MMS_CALL *readName)(void*, const MmsSceneNameQueryV1*,
	                            MmsSceneNameInfoV1*, char* utf8, uint64_t capacity);
	/* UI thread, independently optional. Reads the original source path for a
	   native stable object reference without a snapshot, geometry capture, edit
	   or filesystem access. No legacy slot, alias or host pointer is involved.
	   Initialize info->h to {sizeof(*info),1,0}. The exact current header is
	   required. The caller owns the copied strict UTF-8 text, which contains no
	   embedded NUL and is not normalized, transcoded to a legacy code page or
	   truncated. utf8Bytes excludes the terminating NUL; the payload limit is
	   MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES. null utf8/capacity zero describes
	   only. A text buffer needs utf8Bytes+1 bytes; insufficient capacity, including
	   nonnull utf8 with zero capacity, returns MEMORY. null utf8 with positive
	   capacity, overlapping metadata/text output ranges or address overflow
	   returns ARGUMENT. All failures leave both outputs unchanged. Shares the
	   readName reentry guard: recursive name/path reads return BUSY. */
	MmsResult (MMS_CALL *readSourcePath)(void*, MmsObjectRef object,
	                                  MmsSceneSourcePathInfoV1* info, char* utf8, uint64_t capacity);
	/* UI thread. Constant-time, allocation-free probe of a published bind
	   baseline plus host invalidations. Pass the object kind and DRAW_ORDER
	   slot together with its full reference. Initialize out->h to the exact
	   1.0 header. No capture, identity registration or channel scan. A missing
	   baseline returns NOT_READY. A replaced reference or empty slot returns
	   STALE. Failure preserves the entire output. Unannounced external memory
	   writes are detected only at the next successful channel capture. */
	MmsResult (MMS_CALL *queryRevisions)(void*, MmsObjectRef object, uint32_t kind,
	                                   uint32_t slot, MmsSceneRevisionsV1* out);
} MmsSceneApiV1;
/* One complete live accessory-parent edit. All references use native stable
   identities, never host slots, addresses or legacy object aliases. */
typedef struct MmsAccessoryAttachmentEditV1 {
	MmsHeader h;
	MmsObjectRef child;
	MmsObjectRef parentObject;
	MmsId parentBone;
} MmsAccessoryAttachmentEditV1;
#define MMS_SCENE_EDIT_SOURCE_HOST_COMMAND 1u
#define MMS_SCENE_EDIT_SOURCE_READABLE 1u
#define MMS_SCENE_EDIT_SOURCE_WRITABLE 2u
/* A borrowed host-command source, available only to trusted host bridge
   clients. The handle is opaque, scoped and never an address or legacy slot.
   It does not authorize a callback or replace the normal UI edit gate. */
typedef struct MmsSceneEditSourceV1 {
	MmsHeader h;
	MmsHandle source;
	uint32_t kind, flags;
} MmsSceneEditSourceV1;
/* One atomic batch of complete parent pairs. Initialize h to the complete
   1.0 record and reserved to zero. count*sizeof(*edits) must not exceed 1 MiB.
   A zero count accepts null edits and is a no-op preserving dirty and redo.
   Every row has the same validation as the singleton; duplicate children
   reject the entire batch. The host copies this header and every row before
   any proof/provider callback. No input pointer survives this call.
   source=0 uses the caller's ordinary native UI command/task provenance.
   A nonzero source is a borrowed current host-command handle exposed only
   to a trusted host bridge; stale handles cannot be reused across scopes.
   It never grants a different UI origin. Publication, history and failure
   atomicity cover the entire batch, not one singleton commit per row. */
typedef struct MmsAccessoryAttachmentBatchEditV1 {
	MmsHeader h;
	uint32_t count, reserved;
	const MmsAccessoryAttachmentEditV1* edits;
	MmsHandle source;
} MmsAccessoryAttachmentBatchEditV1;
/* Unified V1.0 scene edit service table. Query the complete table; historical
   prefixes are not supported. Each unavailable operation has a null pointer. */
typedef struct MmsSceneEditApiV1 {
	MmsHeader h;
	void* context;
	/* From this plugin's UI command or scheduled UI task. Removes one live
	   accessory by ID and generation and records one host undo step.
	   Does not display a confirmation dialog. Fetch a fresh reference after
	   Undo. Models are outside this method's domain. */
	MmsResult (MMS_CALL *removeAccessory)(void*, MmsObjectRef);
	/* Same UI dispatch rules as removeAccessory. The length-delimited UTF-8
	   absolute path is borrowed for this call. A successful import creates one
	   host undo step and writes the new live reference. Failure leaves it unchanged. */
	MmsResult (MMS_CALL *importAccessory)(void*, MmsString absolutePath, MmsObjectRef* imported);
	/* Same UI dispatch rules as removeAccessory. Removes one live model and
	   detaches its dependent scene bindings in one host undo step. */
	MmsResult (MMS_CALL *removeModel)(void*, MmsObjectRef);
	/* Same path and UI dispatch rules as importAccessory, for PMD and PMX.
	   Successful import writes the model's live reference. Failure leaves it unchanged. */
	MmsResult (MMS_CALL *importModel)(void*, MmsString absolutePath, MmsObjectRef* imported);
	/* From this plugin's UI command or scheduled UI task on the UI thread.
	   Initialize request->h to {sizeof(*request), 1, 0}. child must name a live
	   accessory with its current generation. A binding requires a live model
	   parentObject with its current generation and a stable parentBone ID from
	   that model. To detach, set parentObject.id, parentObject.generation and
	   parentBone all to zero. Partial parent pairs are rejected.
	   The host copies this borrowed request before invoking its provider, then
	   prepares and publishes both parent fields as one atomic operation. A
	   changed relation is one independent ExplicitCommit in the common undo
	   history, even when recordAdjustments is false; it cannot join an mms.edit
	   staged transaction. The same valid relation is a no-op that preserves redo.
	   Does not create or change keyframes, selection, the playhead or the child's
	   local pose values; no compensating transform is baked. Derived world
	   transforms follow the new parent. Failure leaves scene, history and redo
	   unchanged, with no partial parent update. Null when not implemented. */
	MmsResult (MMS_CALL *setAccessoryAttachment)(void*, const MmsAccessoryAttachmentEditV1* request);
	/* Same UI dispatch, stable identity, no-keyframe and ExplicitCommit rules
	   as the singleton, applied atomically to all copied rows. Null when the
	   host does not provide batch editing. Failure preserves scene and history. */
	MmsResult (MMS_CALL *setAccessoryAttachments)(void*, const MmsAccessoryAttachmentBatchEditV1* request);
	/* Owner-thread read for trusted host bridges only; other clients receive
	   UNSUPPORTED. Initialize out->h to {sizeof(*out),1,0}. A successful read
	   returns the current borrowed source, HOST_COMMAND kind and semantic
	   READABLE/WRITABLE flags. No active source returns NOT_READY. Ending the
	   host scope, retirement or shutdown invalidates the handle; no release
	   operation exists. This read never changes the caller's UI authorization.
	   Failure leaves the complete output unchanged. */
	MmsResult (MMS_CALL *readEditSource)(void*, MmsSceneEditSourceV1* out);
} MmsSceneEditApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsMorphFlipElementV1) == 24 && offsetof(MmsMorphFlipElementV1, weight) == 16 &&
    sizeof(MmsMorphImpulseElementV1) == 48 && offsetof(MmsMorphImpulseElementV1, local) == 16 &&
    offsetof(MmsMorphImpulseElementV1, velocity) == 24 && offsetof(MmsMorphImpulseElementV1, torque) == 36,
    "PMX 2.1 morph element layout");
static_assert(sizeof(MmsSceneRevisionsV1) == 88 && offsetof(MmsSceneRevisionsV1, observedChannels) == 8 &&
              offsetof(MmsSceneRevisionsV1, dirtyChannels) == 16 && offsetof(MmsSceneRevisionsV1, structureRevision) == 24 &&
              offsetof(MmsSceneRevisionsV1, topologyRevision) == 56 && offsetof(MmsSceneRevisionsV1, textureRevision) == 80,
              "MMS scene revisions layout");
static_assert(sizeof(MmsSceneObjectListV1) == 24 && offsetof(MmsSceneObjectListV1, revision) == 8,
              "MMS live object list layout");
static_assert(sizeof(MmsSceneLiveObjectV1) == 40 && offsetof(MmsSceneLiveObjectV1, object) == 8 &&
              offsetof(MmsSceneLiveObjectV1, kind) == 32, "MMS live object layout");
static_assert(sizeof(MmsSceneAttachmentV1) == 56 && offsetof(MmsSceneAttachmentV1, parentObject) == 8 &&
              offsetof(MmsSceneAttachmentV1, parentBone) == 32 &&
              offsetof(MmsSceneAttachmentV1, parentBoneIndex) == 48, "MMS live attachment layout");
static_assert(sizeof(MmsSceneNameQueryV1) == 64 && offsetof(MmsSceneNameQueryV1, object) == 8 &&
              offsetof(MmsSceneNameQueryV1, expectedElement) == 32 &&
              offsetof(MmsSceneNameQueryV1, kind) == 48 && offsetof(MmsSceneNameQueryV1, form) == 60,
              "MMS scene name query layout");
static_assert(sizeof(MmsSceneNameInfoV1) == 32 && offsetof(MmsSceneNameInfoV1, element) == 8 &&
              offsetof(MmsSceneNameInfoV1, utf8Bytes) == 24, "MMS scene name info layout");
static_assert(sizeof(MmsSceneSourcePathInfoV1) == 16 && offsetof(MmsSceneSourcePathInfoV1, utf8Bytes) == 8,
              "MMS scene source path info layout");
static_assert(sizeof(MmsSceneApiV1) == 112 && offsetof(MmsSceneApiV1, describeLiveObjects) == 64 &&
              offsetof(MmsSceneApiV1, readLiveObjects) == 72 &&
              offsetof(MmsSceneApiV1, readAccessoryAttachment) == 80 &&
              offsetof(MmsSceneApiV1, readName) == 88 &&
              offsetof(MmsSceneApiV1, readSourcePath) == 96 && offsetof(MmsSceneApiV1, queryRevisions) == 104, "MMS scene 1.0 layout");
static_assert(sizeof(MmsAccessoryAttachmentEditV1) == 72 && offsetof(MmsAccessoryAttachmentEditV1, child) == 8 &&
              offsetof(MmsAccessoryAttachmentEditV1, parentObject) == 32 &&
              offsetof(MmsAccessoryAttachmentEditV1, parentBone) == 56, "MMS accessory attachment edit layout");
static_assert(sizeof(MmsAccessoryAttachmentBatchEditV1) == 32 &&
              offsetof(MmsAccessoryAttachmentBatchEditV1, count) == 8 &&
              offsetof(MmsAccessoryAttachmentBatchEditV1, edits) == 16 &&
              offsetof(MmsAccessoryAttachmentBatchEditV1, source) == 24, "MMS attachment batch layout");
static_assert(sizeof(MmsSceneEditSourceV1) == 24 && offsetof(MmsSceneEditSourceV1, source) == 8 &&
              offsetof(MmsSceneEditSourceV1, kind) == 16 && offsetof(MmsSceneEditSourceV1, flags) == 20,
              "MMS scene edit source layout");
static_assert(sizeof(MmsSceneEditApiV1) == 72 && offsetof(MmsSceneEditApiV1, removeAccessory) == 16 &&
              offsetof(MmsSceneEditApiV1, importAccessory) == 24 && offsetof(MmsSceneEditApiV1, removeModel) == 32 &&
              offsetof(MmsSceneEditApiV1, importModel) == 40 &&
              offsetof(MmsSceneEditApiV1, setAccessoryAttachment) == 48 &&
              offsetof(MmsSceneEditApiV1, setAccessoryAttachments) == 56 &&
              offsetof(MmsSceneEditApiV1, readEditSource) == 64, "MMS scene edit 1.0 layout");
#endif
#endif
