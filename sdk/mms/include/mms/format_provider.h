#ifndef MMS_FORMAT_PROVIDER_H
#define MMS_FORMAT_PROVIDER_H
#include "plugin.h"

/* queryService("mms.formats", 1, 0, ...).
   Format read/preview/convert/export provider registry and probe service.
   All calls require the UI thread. Providers and leases are retired
   automatically when the owning plugin unloads. */
#define MMS_FORMAT_CAP_READ 1u
#define MMS_FORMAT_CAP_PREVIEW 2u
#define MMS_FORMAT_CAP_CONVERT 4u
#define MMS_FORMAT_CAP_EXPORT 8u
#define MMS_FORMAT_LOSS_NONE 0u
#define MMS_FORMAT_LOSS_PARTIAL 1u
#define MMS_FORMAT_LOSS_UNSUPPORTED_FEATURE 2u

#pragma pack(push, 8)
typedef struct MmsFormatProbeResultV1 {
	MmsHeader h;
	uint32_t supported, confidence, lossFlags, reserved;
} MmsFormatProbeResultV1;

typedef struct MmsFormatProviderDescV1 {
	MmsHeader h;
	MmsString formatId;
	MmsString displayName;
	MmsString extensions;
	uint32_t capabilities;
	int32_t priority;
	void* context;
	MmsResult (MMS_CALL *probe)(void*, MmsString path, MmsFormatProbeResultV1* outResult);
	MmsResult (MMS_CALL *prepare)(void*, MmsString path, uint32_t mode, MmsHandle* outCandidate);
	MmsResult (MMS_CALL *commit)(void*, MmsHandle candidate);
	void (MMS_CALL *cancel)(void*, MmsHandle candidate);
} MmsFormatProviderDescV1;

typedef struct MmsFormatInfoV1 {
	MmsHeader h;
	MmsString formatId;
	MmsString ownerPlugin;
	MmsString displayName;
	MmsString extensions;
	uint32_t capabilities;
	int32_t priority;
} MmsFormatInfoV1;

typedef struct MmsFormatRegistryApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *registerProvider)(void*, const MmsFormatProviderDescV1*, MmsHandle* outHandle);
	MmsResult (MMS_CALL *unregisterProvider)(void*, MmsHandle handle);
	MmsResult (MMS_CALL *enumerate)(void*, MmsSpan* outInfos, MmsHandle* outLease);
	MmsResult (MMS_CALL *probePath)(void*, MmsString formatId, MmsString path, MmsFormatProbeResultV1* outResult);
	MmsResult (MMS_CALL *releaseLease)(void*, MmsHandle lease);
	/* Extensible on-demand metadata query for a prepared format candidate (V1.0 flattened). */
	MmsResult (MMS_CALL *queryCandidateData)(void*, MmsHandle candidate, MmsString dataId,
		void* outStruct, uint32_t outSize);
} MmsFormatRegistryApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsFormatProbeResultV1) == 24, "MMS format probe result");
static_assert(sizeof(MmsFormatProviderDescV1) == 104, "MMS format provider desc");
static_assert(sizeof(MmsFormatInfoV1) == 80, "MMS format info");
static_assert(sizeof(MmsFormatRegistryApiV1) == 64, "MMS format registry API");
#endif
#endif
