#ifndef MMS_ANIMATION_LAYERS_H
#define MMS_ANIMATION_LAYERS_H
#include "plugin.h"

/* queryService("mms.animation.layers", 1, 0, ...).
   Animation layer and signed-frame clip registry service.
   All calls require the UI thread. Layers, clips, and leases are retired
   automatically when the owning plugin unloads. */
#define MMS_LAYER_BLEND_OVERRIDE 0u
#define MMS_LAYER_BLEND_ADDITIVE 1u

#pragma pack(push, 8)
typedef struct MmsAnimationLayerDescV1 {
	MmsHeader h;
	MmsString layerId;
	MmsObjectRef target;
	uint32_t blendMode;
	int32_t order;
	float weight;
	uint32_t muted, flags, reserved;
} MmsAnimationLayerDescV1;

typedef struct MmsAnimationLayerInfoV1 {
	MmsHeader h;
	MmsHandle layerHandle;
	MmsString layerId;
	MmsString ownerPlugin;
	MmsObjectRef target;
	uint32_t blendMode;
	int32_t order;
	float weight;
	uint32_t muted, clipCount, reserved;
	uint64_t revision;
} MmsAnimationLayerInfoV1;

typedef struct MmsAnimationClipDescV1 {
	MmsHeader h;
	MmsString clipId;
	MmsHandle layerHandle;
	int32_t startFrame, endFrame;
	int32_t sourceStartFrame;
	uint32_t reserved;
	float speed, weight;
} MmsAnimationClipDescV1;

typedef struct MmsAnimationLayerApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *createLayer)(void*, const MmsAnimationLayerDescV1*, MmsHandle* outLayer);
	MmsResult (MMS_CALL *updateLayer)(void*, MmsHandle layer, const MmsAnimationLayerDescV1*);
	MmsResult (MMS_CALL *removeLayer)(void*, MmsHandle layer);
	MmsResult (MMS_CALL *enumerateLayers)(void*, MmsObjectRef target, MmsSpan* outInfos, MmsHandle* outLease);
	MmsResult (MMS_CALL *addClip)(void*, const MmsAnimationClipDescV1*, MmsHandle* outClip);
	MmsResult (MMS_CALL *removeClip)(void*, MmsHandle clip);
	MmsResult (MMS_CALL *evaluateLayerWeight)(void*, MmsHandle layer, double frame, float* outWeight);
	MmsResult (MMS_CALL *releaseLease)(void*, MmsHandle lease);
} MmsAnimationLayerApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsAnimationLayerDescV1) == 72, "MMS animation layer desc");
static_assert(sizeof(MmsAnimationLayerInfoV1) == 104, "MMS animation layer info");
static_assert(sizeof(MmsAnimationClipDescV1) == 56, "MMS animation clip desc");
static_assert(sizeof(MmsAnimationLayerApiV1) == 80, "MMS animation layer API");
#endif
#endif
