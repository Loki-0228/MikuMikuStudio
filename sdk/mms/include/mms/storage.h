#ifndef MMS_STORAGE_H
#define MMS_STORAGE_H
#include "plugin.h"
#pragma pack(push, 8)
#define MMS_PROJECT_SAVE_MANUAL         1u
#define MMS_PROJECT_SAVE_AS             2u
#define MMS_PROJECT_SAVE_NUMBERED       3u
#define MMS_PROJECT_SAVE_COPY           4u
#define MMS_PROJECT_SAVE_AUTOSAVE       5u
#define MMS_PROJECT_SAVE_CRASH_BACKUP   6u

typedef struct MmsProjectSaveRequestV1 {
    MmsHeader h;
    uint64_t requestId;
    uint64_t sceneGeneration;
    const wchar_t* projectPath; /* Final absolute PMM path, borrowed during callback. */
    uint32_t kind;
    uint32_t reserved;
} MmsProjectSaveRequestV1;

/* Unified V1.0 serializer registration table.
   Register with host.registerProvider("mms.serializer", own pluginId, ...).
   captureProject and finished are optional: either both NULL or both non-NULL. */
typedef struct MmsSerializerV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *prepareLoad)(void*, MmsBytes, uint32_t, MmsHandle*);
    void (MMS_CALL *commitLoad)(void*, MmsHandle);
    void (MMS_CALL *cancelLoad)(void*, MmsHandle);
    MmsResult (MMS_CALL *save)(void*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *releaseBytes)(void*, MmsHandle);
    MmsResult (MMS_CALL *captureProject)(void*, const MmsProjectSaveRequestV1*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *finished)(void*, const MmsProjectSaveRequestV1*, MmsResult);
} MmsSerializerV1;

typedef struct MmsStorageApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readSaved)(void*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *releaseSaved)(void*, MmsHandle);
} MmsStorageApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsSerializerV1) == 72 && sizeof(MmsProjectSaveRequestV1) == 40, "MMS serializer layout");
static_assert(sizeof(MmsStorageApiV1) == 32, "MMS storage layout");
#endif
#endif
