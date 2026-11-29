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
} MmsSceneApiV1;
/* Unified V1.0 scene edit service table. */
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
} MmsSceneEditApiV1;
#pragma pack(pop)
#endif
