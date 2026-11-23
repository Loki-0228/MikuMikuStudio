#ifndef MMS_STORAGE_H
#define MMS_STORAGE_H
#include "plugin.h"
#pragma pack(push, 8)
/* Register with host.registerProvider("mms.serializer", own pluginId, ...).
   UI thread only. Schema 0 + empty bytes means a new/absent project state.
   prepareLoad must not publish changes. A successful candidate is consumed
   exactly once by commitLoad (no allocation/failure) or cancelLoad.
   save bytes remain valid until releaseBytes; the host copies before release. */
typedef struct MmsSerializerV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *prepareLoad)(void*, MmsBytes, uint32_t, MmsHandle*);
    void (MMS_CALL *commitLoad)(void*, MmsHandle);
    void (MMS_CALL *cancelLoad)(void*, MmsHandle);
    MmsResult (MMS_CALL *save)(void*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *releaseBytes)(void*, MmsHandle);
} MmsSerializerV1;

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

/* Register after querying mms.storage 1.1. Set base.h to {sizeof(table),1,1}.
   With minor 0 the host calls only the V1 callbacks even for a larger table.
   captureProject supplies this plugin's usual project record. base.save is
   still used for history. Both borrow bytes with the same releaseBytes ABI.
   finished runs on the UI thread for a successful capture while its original
   registration is live. MMS_OK confirms publication; MMS_E_FAILED means this
   save was not confirmed. Inside finished, readSaved reflects the active
   project's last adopted records, including this manual save when adopted.
   Copies and backups preserve that baseline. A late receipt retains its
   capture-time sceneGeneration. Exit or retirement can prevent delivery. */
typedef struct MmsSerializerV1_1 {
    MmsSerializerV1 base;
    MmsResult (MMS_CALL *captureProject)(void*, const MmsProjectSaveRequestV1*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *finished)(void*, const MmsProjectSaveRequestV1*, MmsResult);
} MmsSerializerV1_1;
typedef struct MmsStorageApiV1 {
    MmsHeader h;
    void* context;
    /* Last successfully loaded/published bytes for this plugin, not live state.
       Empty bytes are valid. No record returns NOT_FOUND without output writes.
       Reads/releases use the UI thread; leases survive project replacement. */
    MmsResult (MMS_CALL *readSaved)(void*, MmsBytes*, uint32_t*, MmsHandle*);
    void (MMS_CALL *releaseSaved)(void*, MmsHandle);
} MmsStorageApiV1;
typedef struct MmsStorageApiV1_1 {
    MmsStorageApiV1 base;
    uint32_t maxSerializerMinor;
    uint32_t reserved;
} MmsStorageApiV1_1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsSerializerV1) == 56, "MMS serializer layout");
static_assert(sizeof(MmsStorageApiV1) == 32, "MMS storage layout");
static_assert(sizeof(MmsSerializerV1_1) == 72 && sizeof(MmsProjectSaveRequestV1) == 40, "MMS project save layout");
static_assert(sizeof(MmsStorageApiV1_1) == 40, "MMS storage 1.1 layout");
#endif
#endif
