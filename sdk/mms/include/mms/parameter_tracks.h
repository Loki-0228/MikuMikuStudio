#ifndef MMS_PARAMETER_TRACKS_H
#define MMS_PARAMETER_TRACKS_H
#include "plugin.h"

/* queryService("mms.compute.parameters", 1, 0, ...).
   1..4-component signed-frame parameter tracks and layer-result writeback.
   All calls require the UI thread. Tracks are retired automatically when the
   owning plugin unloads. */
#define MMS_PARAM_INTERP_STEP 0u
#define MMS_PARAM_INTERP_LINEAR 1u

#pragma pack(push, 8)
typedef struct MmsParamKeyV1 {
	MmsHeader h;
	int32_t frame;
	uint32_t interpolation, components, reserved;
	double values[4];
} MmsParamKeyV1;

typedef struct MmsParamTrackDescV1 {
	MmsHeader h;
	MmsString trackId;
	MmsObjectRef target;
	MmsHandle layerHandle;
	uint32_t components, flags;
	double defaultValues[4];
} MmsParamTrackDescV1;

typedef struct MmsParameterTrackApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *createTrack)(void*, const MmsParamTrackDescV1*, MmsHandle* outTrack);
	MmsResult (MMS_CALL *removeTrack)(void*, MmsHandle track);
	MmsResult (MMS_CALL *setKeys)(void*, MmsHandle track, MmsSpan keys);
	MmsResult (MMS_CALL *sample)(void*, MmsHandle track, double frame, double outValues[4]);
	MmsResult (MMS_CALL *writeLayerResult)(void*, MmsHandle track, int32_t frame, const double values[4]);
	MmsResult (MMS_CALL *queryRevision)(void*, MmsHandle track, uint64_t* outRevision);
} MmsParameterTrackApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsParamKeyV1) == 56, "MMS param key");
static_assert(sizeof(MmsParamTrackDescV1) == 96, "MMS param track desc");
static_assert(sizeof(MmsParameterTrackApiV1) == 64, "MMS parameter track API");
#endif
#endif
