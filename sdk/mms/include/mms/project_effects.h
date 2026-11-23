#ifndef MMS_PROJECT_EFFECTS_H
#define MMS_PROJECT_EFFECTS_H

#include "plugin.h"

#define MMS_PROJECT_EFFECTS_SERVICE "mms.project-effects"
#define MMS_PROJECT_EFFECTS_BACKUP 1u

#pragma pack(push, 8)
typedef struct MmsProjectEffectsStateV1 {
    MmsHeader h;
    uint64_t revision;
    uint32_t enabled, hasDocument;
} MmsProjectEffectsStateV1;

typedef struct MmsProjectEffectsRequestV1 {
    MmsHeader h;
    uint64_t requestId, effectRevision;
    const wchar_t* pmmPath;
    const wchar_t* emmPath;
    uint32_t flags, reserved;
} MmsProjectEffectsRequestV1;

typedef struct MmsProjectEffectsSinkV1 {
    void* context;
    MmsResult (MMS_CALL *copy)(void*, MmsBytes);
} MmsProjectEffectsSinkV1;

typedef struct MmsProjectEffectsReceiptV1 {
    MmsHeader h;
    MmsProjectEffectsRequestV1 request;
    MmsString pmmSha256;
    MmsBytes emmSha256;
} MmsProjectEffectsReceiptV1;

/* All calls are synchronous on the UI thread. The provider copies its current
 * working EMM through the sink exactly once, with paths based on the final
 * destination. It may not load a different document or trigger rendering.
 * The host owns a copy after capture and may finish writing it after the
 * provider becomes unavailable. committed acknowledges that payload after
 * durable publication. If the captured registration is gone or state fails,
 * the host keeps the disk result and cannot accept the live acknowledgement.
 * projectPathChanged is issued when the same live scene adopts a path. */
typedef struct MmsProjectEffectsProviderV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *state)(void*, MmsProjectEffectsStateV1*);
    MmsResult (MMS_CALL *freeze)(void*, const MmsProjectEffectsRequestV1*, const MmsProjectEffectsSinkV1*);
    MmsResult (MMS_CALL *committed)(void*, const MmsProjectEffectsReceiptV1*);
    MmsResult (MMS_CALL *projectPathChanged)(void*, const wchar_t*);
} MmsProjectEffectsProviderV1;

typedef struct MmsProjectEffectsApiV1 {
    MmsHeader h;
    void* context;
    /* Register during plugin startup. The host accepts one provider.
     * Pass nullptr on the UI thread to remove this instance's provider.
     * Removal is busy during a host callback unless the instance is stopping.
     * Removing a registration prevents pending saves from acknowledging through it. */
    MmsResult (MMS_CALL *setProvider)(void*, const MmsProjectEffectsProviderV1*);
} MmsProjectEffectsApiV1;
#pragma pack(pop)

#endif
