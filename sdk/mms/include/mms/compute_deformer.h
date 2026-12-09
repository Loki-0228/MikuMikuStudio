#ifndef MMS_COMPUTE_DEFORMER_H
#define MMS_COMPUTE_DEFORMER_H
#include "plugin.h"
#include <d3d12.h>

/* queryService("mms.compute.deformer", 1, 0, ...).
   Common compute capability query and ordered CPU/GPU DX12 vertex/normal
   deformer pipeline. All calls require the UI thread. CPU deformers are
   evaluated into host-staged buffers and validated for finite output before
   publishing. GPU DX12 deformers record directly on the host's active
   ID3D12GraphicsCommandList against the skinned vertex buffer in UAV state
   with zero CPU/physics readback, feeding rasterization, DXFX12, and DXR
   BLAS/TLAS directly. Deformers are retired automatically on plugin unload. */
#define MMS_DEFORMER_STAGE_PRE_SKIN 1u
#define MMS_DEFORMER_STAGE_POST_SKIN 2u
#define MMS_DEFORMER_STAGE_POST_PHYSICS 3u
#define MMS_DEFORMER_FLAG_THREAD_SAFE_CHUNK (1u << 0)
#define MMS_DEFORMER_FLAG_IN_PLACE_SAFE     (1u << 1)
#define MMS_DEFORMER_FLAG_GPU_DX12          (1u << 2)
#define MMS_DEFORMER_CAP_GPU_DX12           (1u << 0)
#define MMS_DX12_DEFORMER_DISCONTINUITY     (1u << 0)

#pragma pack(push, 8)
typedef struct MmsComputeCapsV1 {
	MmsHeader h;
	uint32_t computePolicy, cpuThreads, maxDeformersPerPlugin, flags;
} MmsComputeCapsV1;

typedef struct MmsDeformerEvalInputV1 {
	MmsHeader h;
	MmsObjectRef object;
	MmsTime time;
	uint32_t vertexCount, flags;
	const float* positions;
	const float* normals;
	const float* weights;
	/* Chunk offset & total count for parallel dispatch, plus extensible queryData (V1.0 flattened). */
	uint32_t vertexOffset, totalVertexCount;
	void* dataContext;
	MmsResult (MMS_CALL *queryData)(void* dataContext, MmsString dataId, void* outStruct, uint32_t outSize);
} MmsDeformerEvalInputV1;

typedef struct MmsDeformerEvalOutputV1 {
	MmsHeader h;
	uint32_t vertexCount, changedCount;
	float* outPositions;
	float* outNormals;
} MmsDeformerEvalOutputV1;

typedef struct MmsDx12DeformerRangeV1 {
	MmsObjectRef object;
	uint32_t vertexOffset, vertexCount;
	uint32_t indexOffset, indexCount;
	uint32_t modelSlot, flags;
} MmsDx12DeformerRangeV1;

typedef struct MmsDx12DeformerFrameV1 {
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
} MmsDx12DeformerFrameV1;

typedef struct MmsDeformerDescV1 {
	MmsHeader h;
	MmsString deformerId;
	uint32_t stage;
	int32_t order;
	uint32_t flags, reserved;
	void* context;
	MmsResult (MMS_CALL *evaluate)(void*, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1*);
	MmsResult (MMS_CALL *evaluateGpuDx12)(void*, const MmsDx12DeformerFrameV1*);
} MmsDeformerDescV1;

typedef struct MmsComputeDeformerApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getCapabilities)(void*, MmsComputeCapsV1* outCaps);
	MmsResult (MMS_CALL *registerDeformer)(void*, const MmsDeformerDescV1*, MmsHandle* outHandle);
	MmsResult (MMS_CALL *unregisterDeformer)(void*, MmsHandle handle);
	MmsResult (MMS_CALL *evaluateStage)(void*, uint32_t stage, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1*);
	MmsResult (MMS_CALL *evaluateStageGpuDx12)(void*, uint32_t stage, const MmsDx12DeformerFrameV1*);
} MmsComputeDeformerApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsComputeCapsV1) == 24, "MMS compute caps");
static_assert(sizeof(MmsDeformerEvalInputV1) == 104, "MMS deformer eval input");
static_assert(sizeof(MmsDeformerEvalOutputV1) == 32, "MMS deformer eval output");
static_assert(sizeof(MmsDx12DeformerRangeV1) == 48, "MMS DX12 deformer range");
static_assert(sizeof(MmsDx12DeformerFrameV1) == 144, "MMS DX12 deformer frame");
static_assert(sizeof(MmsDeformerDescV1) == 64, "MMS deformer desc");
static_assert(sizeof(MmsComputeDeformerApiV1) == 56, "MMS compute deformer API");
#endif
#endif
