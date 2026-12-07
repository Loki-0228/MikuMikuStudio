#ifndef MMS_ANIMATION_TIME_H
#define MMS_ANIMATION_TIME_H
#include "plugin.h"

/* queryService("mms.animation.time", 1, 0, ...).
   Timeline rate, signed frame bounds, rational MmsTime <-> frame conversion,
   and frame quantization service. All calls are thread-safe read-only queries. */
#define MMS_TIME_QUANTIZE_NEAREST 0u
#define MMS_TIME_QUANTIZE_FLOOR 1u
#define MMS_TIME_QUANTIZE_CEIL 2u

#pragma pack(push, 8)
typedef struct MmsAnimationTimingV1 {
	MmsHeader h;
	uint32_t timelineFpsNumerator, timelineFpsDenominator;
	uint32_t playbackFps, flags;
	int32_t minFrame, maxFrame;
} MmsAnimationTimingV1;

typedef struct MmsAnimationTimeApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getTiming)(void*, MmsAnimationTimingV1*);
	MmsResult (MMS_CALL *frameToTime)(void*, double frame, MmsTime* out);
	MmsResult (MMS_CALL *timeToFrame)(void*, MmsTime time, double* outFrame);
	MmsResult (MMS_CALL *clampFrame)(void*, int32_t frame, int32_t* outFrame);
	MmsResult (MMS_CALL *quantizeTime)(void*, MmsTime time, uint32_t mode, MmsTime* out);
} MmsAnimationTimeApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsAnimationTimingV1) == 32, "MMS animation timing");
static_assert(sizeof(MmsAnimationTimeApiV1) == 56, "MMS animation time API");
#endif
#endif
