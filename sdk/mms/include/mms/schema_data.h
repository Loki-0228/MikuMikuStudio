#ifndef MMS_SCHEMA_DATA_H
#define MMS_SCHEMA_DATA_H
#include "plugin.h"

/* queryService("mms.data.schema", 1, 0, ...).
   Common schema registry and versioned data-block container with lossless
   round-trip preservation of unknown/unregistered proprietary blocks.
   All calls require the UI thread. Schemas and leases are retired on plugin
   unload; preserved blocks remain attached to their target for export. */
#define MMS_DATA_BLOCK_UNKNOWN 1u

#pragma pack(push, 8)
typedef struct MmsSchemaDescV1 {
	MmsHeader h;
	MmsString schemaId;
	uint32_t version, flags;
	uint64_t maxBytes;
} MmsSchemaDescV1;

typedef struct MmsDataBlockMetaV1 {
	MmsHeader h;
	MmsString schemaId;
	MmsString ownerPlugin;
	MmsObjectRef target;
	uint32_t version, flags;
	uint64_t byteSize, revision;
} MmsDataBlockMetaV1;

typedef struct MmsSchemaDataApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *registerSchema)(void*, const MmsSchemaDescV1*, MmsHandle* outSchema);
	MmsResult (MMS_CALL *unregisterSchema)(void*, MmsHandle schema);
	MmsResult (MMS_CALL *putBlock)(void*, MmsObjectRef target, MmsString schemaId, uint32_t version, MmsBytes payload);
	MmsResult (MMS_CALL *getBlock)(void*, MmsObjectRef target, MmsString schemaId, MmsDataBlockMetaV1* outMeta, MmsBytes* outPayload, MmsHandle* outLease);
	MmsResult (MMS_CALL *removeBlock)(void*, MmsObjectRef target, MmsString schemaId);
	MmsResult (MMS_CALL *exportBlocks)(void*, MmsObjectRef target, MmsBytes* outBlob, MmsHandle* outLease);
	MmsResult (MMS_CALL *importBlocks)(void*, MmsObjectRef target, MmsBytes blob);
	MmsResult (MMS_CALL *releaseLease)(void*, MmsHandle lease);
} MmsSchemaDataApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsSchemaDescV1) == 40, "MMS schema desc");
static_assert(sizeof(MmsDataBlockMetaV1) == 88, "MMS data block meta");
static_assert(sizeof(MmsSchemaDataApiV1) == 80, "MMS schema data API");
#endif
#endif
