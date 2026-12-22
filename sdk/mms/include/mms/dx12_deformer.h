#ifndef MMS_DX12_DEFORMER_H
#define MMS_DX12_DEFORMER_H
#include "compute_deformer.h"
#include <d3d12.h>

#define MMS_DX12_DEFORMER_DISCONTINUITY     (1u << 0)
#define MMS_DX12_DEFORMER_DATA_MATERIALS "mms.dx12.deformer.materials"
#define MMS_DX12_DEFORMER_DATA_SKINNING "mms.dx12.deformer.skinning"
#define MMS_DX12_DEFORMER_DATA_CONSTANTS "mms.dx12.deformer.constants"
#define MMS_DX12_DEFORMER_CONSTANT_BYTES 65536u
#define MMS_DX12_SKIN_BIND_VERTICES (1u << 0)
#define MMS_DX12_SKIN_POSITION_OVERRIDE (1u << 8)
#define MMS_DX12_SKIN_SIMULATED 5u
#define MMS_DX12_SKIN_BONE_AFFINE (1u << 0)

#pragma pack(push, 8)
typedef struct MmsDx12DeformerRangeV1 {
	MmsObjectRef object;
	uint32_t vertexOffset, vertexCount;
	uint32_t indexOffset, indexCount;
	uint32_t modelSlot, flags;
} MmsDx12DeformerRangeV1;

/* POST_SKIN queryData(MMS_DX12_DEFORMER_DATA_MATERIALS). Set h and
   rangeIndex (an index into frame.ranges, not a model slot). A null output
   with size zero probes support. Failures leave the entire output intact.
   Both arrays are borrowed only for the callback. materials follows source
   material order including empty entries. Its absolute index offsets address
   the frame's original, unsorted uint32 indices. Read only the requested
   range. Values already include vertexOffset. Cache topologyRevision only
   with deviceGeneration, object ID, generation and range bounds. It can
   also change when another object's packed indices change. */
typedef struct MmsDx12DeformerMaterialRangeV1 {
	uint32_t indexOffset, indexCount;
} MmsDx12DeformerMaterialRangeV1;

typedef struct MmsDx12DeformerMaterialsV1 {
	MmsHeader h;
	uint32_t rangeIndex, materialCount;
	const MmsDx12DeformerMaterialRangeV1* materials;
	const uint32_t* indices;
	uint64_t topologyRevision;
} MmsDx12DeformerMaterialsV1;

/* POST_SKIN queryData(MMS_DX12_DEFORMER_DATA_CONSTANTS). Set h, bytes
   (1..MMS_DX12_DEFORMER_CONSTANT_BYTES) and reserved=0. A null output
   with size zero probes support without allocating. On success write the
   requested bytes once through cpu before recording any use of gpu as a
   root CBV on frame.commands. Both addresses are 256-byte aligned. Do not
   read, release or cache them. Each call reserves a distinct slice through
   GPU completion, owned by the host without retainResource. Only the
   current callback may write or record it. Failure leaves output intact. */
typedef struct MmsDx12DeformerConstantsV1 {
	MmsHeader h;
	uint32_t bytes, reserved;
	void* cpu;
	uint64_t gpu;
} MmsDx12DeformerConstantsV1;

/* POST_SKIN only. The two structured records below describe GPU bytes.
   type & 255 is 0 BDEF1, 1 BDEF2, 2 BDEF4, 3 SDEF, 4 QDEF or 5 simulated
   (position and normal replaced). Bit 8 replaces position with center.w,
   r0.w, r1.w. Ignore inactive lanes. BDEF2/SDEF use weights.x and 1-x.
   Invalid bone indices are -1. PMD material is the model's material base,
   not a face assignment. Query MATERIALS for triangle ownership. */
typedef struct MmsDx12SkinVertexV1 {
	float position[3], edgeScale;
	float normal[3];
	uint32_t type;
	float uv[2];
	uint32_t edgeEnabled, material;
	int32_t bones[4];
	float weights[4], center[4], r0[4], r1[4], additionalUv[4][4];
} MmsDx12SkinVertexV1;

/* Current skinning transform, row-vector convention, translation in row 3.
   flags bit 0 enables stretch and inverse transpose rows (xyz).
   SDEF uses quaternion, QDEF uses qdefRotation. */
typedef struct MmsDx12SkinBoneV1 {
	float matrix[16], quaternion[4], stretch[3][4], normalMatrix[3][4];
	uint32_t flags, reserved[3];
	float qdefRotation[4];
} MmsDx12SkinBoneV1;

/* Set h, rangeIndex and flags (zero or MMS_DX12_SKIN_BIND_VERTICES).
   vertices and bones are current GPU inputs, after vertex/UV morphs and
   any simulation/cache patches. Address vertices with frame.ranges[i].
   vertexOffset and bones with absolute indices in [boneOffset, boneOffset
   + boneCount). Optional bindVertices starts at local vertex zero, with
   authored positions/UVs, local bone/material indices and no overrides.
   All resources are read-only SRVs for this callback's command list only.
   Do not Map, transition, release or use on another queue. The host owns
   their lifetime through GPU completion. No output changes on failure. */
typedef struct MmsDx12DeformerSkinningV1 {
	MmsHeader h;
	uint32_t rangeIndex, flags;
	ID3D12Resource *vertices, *bones, *bindVertices;
	uint32_t vertexStride, boneStride, boneOffset, boneCount;
	uint32_t materialOffset, materialCount;
	uint32_t vertexState, boneState, bindVertexState, reserved;
} MmsDx12DeformerSkinningV1;

struct MmsDx12DeformerFrameV1 {
	MmsHeader h;
	ID3D12Device* device;
	ID3D12GraphicsCommandList* commands;
	ID3D12Resource* vertexBuffer;
	ID3D12Resource* indexBuffer;
	uint32_t vertexCount, vertexStride;
	uint32_t normalOffset, uvOffset;
	uint32_t indexCount, rangeCount;
	uint64_t frameSerial, deviceGeneration;
	int32_t timelineFrame;
	uint32_t flags;
	double timeSeconds, deltaSeconds;
	const MmsDx12DeformerRangeV1* ranges;
	void* retainContext;
	MmsResult (MMS_CALL *retainResource)(void* retainContext, IUnknown* resource);
	void* dataContext;
	MmsResult (MMS_CALL *queryData)(void* dataContext, MmsString dataId, void* outStruct, uint32_t outSize);
};
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsDx12DeformerRangeV1) == 48, "MMS DX12 deformer range");
static_assert(sizeof(MmsDx12DeformerConstantsV1) == 32 &&
	offsetof(MmsDx12DeformerConstantsV1, bytes) == 8 && offsetof(MmsDx12DeformerConstantsV1, reserved) == 12 &&
	offsetof(MmsDx12DeformerConstantsV1, cpu) == 16 && offsetof(MmsDx12DeformerConstantsV1, gpu) == 24,
	"MMS DX12 deformer constants");
static_assert(sizeof(MmsDx12DeformerMaterialRangeV1) == 8, "MMS DX12 deformer material range");
static_assert(sizeof(MmsDx12DeformerMaterialsV1) == 40 &&
	offsetof(MmsDx12DeformerMaterialsV1, rangeIndex) == 8 &&
	offsetof(MmsDx12DeformerMaterialsV1, materials) == 16 &&
	offsetof(MmsDx12DeformerMaterialsV1, indices) == 24 &&
	offsetof(MmsDx12DeformerMaterialsV1, topologyRevision) == 32, "MMS DX12 deformer materials");
static_assert(sizeof(MmsDx12SkinVertexV1) == 192 && offsetof(MmsDx12SkinVertexV1, bones) == 48 &&
	offsetof(MmsDx12SkinVertexV1, weights) == 64 && offsetof(MmsDx12SkinVertexV1, additionalUv) == 128,
	"MMS DX12 skin vertex");
static_assert(sizeof(MmsDx12SkinBoneV1) == 208 && offsetof(MmsDx12SkinBoneV1, quaternion) == 64 &&
	offsetof(MmsDx12SkinBoneV1, flags) == 176 && offsetof(MmsDx12SkinBoneV1, qdefRotation) == 192,
	"MMS DX12 skin bone");
static_assert(sizeof(MmsDx12DeformerSkinningV1) == 80 && offsetof(MmsDx12DeformerSkinningV1, vertices) == 16 &&
	offsetof(MmsDx12DeformerSkinningV1, bindVertices) == 32 && offsetof(MmsDx12DeformerSkinningV1, vertexStride) == 40 &&
	offsetof(MmsDx12DeformerSkinningV1, vertexState) == 64, "MMS DX12 skin input");
static_assert(sizeof(MmsDx12DeformerFrameV1) == 144, "MMS DX12 deformer frame");
#endif
#endif
