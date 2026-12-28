#ifndef MMS_CACHE_H
#define MMS_CACHE_H
#include "plugin.h"
#pragma pack(push, 8)
#define MMS_CACHE_FLAG_ENABLED     1u
#define MMS_CACHE_FLAG_MEMORY_ONLY 2u

typedef struct MmsCachePolicyV1 {
    MmsHeader h;
    uint32_t flags;
    uint32_t reserved;
} MmsCachePolicyV1;

/* Unified V1.0 host-managed cache directory and policy service.
   Query with host.queryService("mms.cache", 1, 0, sizeof(MmsCacheApiV1), &api). */
typedef struct MmsCacheApiV1 {
    MmsHeader h;
    void* context;
    /* Reads the current host cache policy (disk enabled / memory-only mode). */
    MmsResult (MMS_CALL *queryPolicy)(void*, MmsCachePolicyV1* outPolicy);
    /* Writes a UTF-8 absolute cache directory under the host-managed cache root
       for the caller's namespace (e.g. "dxil_cache").
       Returns MMS_E_NOT_READY when disk cache is disabled or memory-only.
       When capacity is smaller than needed (including trailing NUL), writes the
       required byte count to *outBytes and returns MMS_E_MEMORY. */
    MmsResult (MMS_CALL *getDirectory)(void*, MmsString namespaceUtf8,
                                       char* buffer, uint64_t capacity, uint64_t* outBytes);
    /* Records an access on a cache file under the host-managed root. */
    MmsResult (MMS_CALL *touch)(void*, MmsString absolutePathUtf8);
} MmsCacheApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsCachePolicyV1) == 16, "MMS cache policy layout");
static_assert(sizeof(MmsCacheApiV1) == 40, "MMS cache API layout");
#endif
#endif
