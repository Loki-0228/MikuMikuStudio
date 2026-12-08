#ifndef MMS_TOPOLOGY_H
#define MMS_TOPOLOGY_H
#include "plugin.h"

/* queryService("mms.scene.topology", 1, 0, ...).
   Deterministic generated-topology identity derivation and bidirectional
   provenance mapping between source and generated scene elements.
   registerMap/unregisterMap require the UI thread; deriveId/query/resolve
   are safe on the UI thread. Maps and leases are retired on plugin unload. */
#define MMS_TOPOLOGY_VERTEX 1u
#define MMS_TOPOLOGY_BONE 2u
#define MMS_TOPOLOGY_MATERIAL 3u
#define MMS_TOPOLOGY_MORPH 4u
#define MMS_TOPOLOGY_RIGID 5u
#define MMS_TOPOLOGY_JOINT 6u

#pragma pack(push, 8)
typedef struct MmsTopologyEntryV1 {
	MmsHeader h;
	MmsId generatedId;
	MmsId sourceId;
	uint32_t domain, subIndex, flags, reserved;
} MmsTopologyEntryV1;

typedef struct MmsTopologyMapInfoV1 {
	MmsHeader h;
	MmsHandle map;
	MmsObjectRef object;
	uint64_t revision;
	uint32_t entryCount, domainMask;
} MmsTopologyMapInfoV1;

typedef struct MmsTopologyApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *deriveId)(void*, MmsObjectRef object, uint32_t domain, MmsId sourceId, uint64_t salt, MmsId* outId);
	MmsResult (MMS_CALL *registerMap)(void*, MmsObjectRef object, MmsSpan entries, MmsHandle* outMap);
	MmsResult (MMS_CALL *unregisterMap)(void*, MmsHandle map);
	MmsResult (MMS_CALL *queryMapInfo)(void*, MmsHandle map, MmsTopologyMapInfoV1* outInfo);
	MmsResult (MMS_CALL *resolveSource)(void*, MmsHandle map, MmsId generatedId, MmsTopologyEntryV1* outEntry);
	MmsResult (MMS_CALL *resolveGenerated)(void*, MmsHandle map, MmsId sourceId, uint32_t domain, MmsSpan* outEntries, MmsHandle* outLease);
	MmsResult (MMS_CALL *releaseLease)(void*, MmsHandle lease);
} MmsTopologyApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsTopologyEntryV1) == 56, "MMS topology entry");
static_assert(sizeof(MmsTopologyMapInfoV1) == 56, "MMS topology map info");
static_assert(sizeof(MmsTopologyApiV1) == 72, "MMS topology API");
#endif
#endif
