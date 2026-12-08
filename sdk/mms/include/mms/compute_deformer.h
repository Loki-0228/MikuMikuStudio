#ifndef MMS_COMPUTE_DEFORMER_H
#define MMS_COMPUTE_DEFORMER_H
#include "plugin.h"

/* queryService("mms.compute.deformer", 1, 0, ...).
   Common compute capability query and ordered CPU vertex/normal deformer
   pipeline. All calls require the UI thread. Deformers are evaluated into
   host-staged buffers and validated for finite output before publishing to
   caller buffers. Deformers are retired automatically on plugin unload. */
#define MMS_DEFORMER_STAGE_PRE_SKIN 1u
#define MMS_DEFORMER_STAGE_POST_SKIN 2u
#define MMS_DEFORMER_STAGE_POST_PHYSICS 3u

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
} MmsDeformerEvalInputV1;

typedef struct MmsDeformerEvalOutputV1 {
	MmsHeader h;
	uint32_t vertexCount, changedCount;
	float* outPositions;
	float* outNormals;
} MmsDeformerEvalOutputV1;

typedef struct MmsDeformerDescV1 {
	MmsHeader h;
	MmsString deformerId;
	uint32_t stage;
	int32_t order;
	uint32_t flags, reserved;
	void* context;
	MmsResult (MMS_CALL *evaluate)(void*, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1*);
} MmsDeformerDescV1;

typedef struct MmsComputeDeformerApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getCapabilities)(void*, MmsComputeCapsV1* outCaps);
	MmsResult (MMS_CALL *registerDeformer)(void*, const MmsDeformerDescV1*, MmsHandle* outHandle);
	MmsResult (MMS_CALL *unregisterDeformer)(void*, MmsHandle handle);
	MmsResult (MMS_CALL *evaluateStage)(void*, uint32_t stage, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1*);
} MmsComputeDeformerApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsComputeCapsV1) == 24, "MMS compute caps");
static_assert(sizeof(MmsDeformerEvalInputV1) == 80, "MMS deformer eval input");
static_assert(sizeof(MmsDeformerEvalOutputV1) == 32, "MMS deformer eval output");
static_assert(sizeof(MmsDeformerDescV1) == 56, "MMS deformer desc");
static_assert(sizeof(MmsComputeDeformerApiV1) == 48, "MMS compute deformer API");
#endif
#endif
