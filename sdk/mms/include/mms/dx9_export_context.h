#ifndef MMS_DX9_EXPORT_CONTEXT_H
#define MMS_DX9_EXPORT_CONTEXT_H
#include "plugin.h"

#define MMS_DX9_EXPORT_CONTEXT_SERVICE "mms.render.dx9.export-context"
#define MMS_DX9_EXPORT_MODE_PREVIEW 0u
#define MMS_DX9_EXPORT_MODE_STILL 1u
#define MMS_DX9_EXPORT_MODE_IMAGE_SEQUENCE 2u
#define MMS_DX9_EXPORT_MODE_VIDEO 3u

#pragma pack(push, 8)
typedef struct MmsDx9ExportContextV1 {
    MmsHeader h;
    uint64_t deviceGeneration, frameSerial;
    uint64_t exportSessionId; /* Nonzero, monotonically increasing per export session in this process. */
    uint64_t outputFrame;     /* Zero-based output index within the session. */
    uint32_t sampleIndex;     /* Zero-based render sample within this output frame. */
    uint32_t exportMode;      /* One MMS_DX9_EXPORT_MODE_* value. */
    uint32_t isExport;        /* 1 for output, 0 for preview. */
    uint32_t reserved;
} MmsDx9ExportContextV1;

typedef struct MmsDx9ExportContextApiV1 {
    MmsHeader h;
    void* context;
    /* Initialize out->h to {sizeof(*out), 1, 0}. Available to the owning
       plugin on the UI thread during its DX9 scene recorder callback, in
       every accepted phase. Preview has zero session, frame index, sample
       index and export mode. A failed call leaves the output untouched. */
    MmsResult (MMS_CALL *readCurrent)(void* context, MmsDx9ExportContextV1* out);
} MmsDx9ExportContextApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsDx9ExportContextV1) == 56 && offsetof(MmsDx9ExportContextV1, deviceGeneration) == 8 &&
    offsetof(MmsDx9ExportContextV1, frameSerial) == 16 && offsetof(MmsDx9ExportContextV1, exportSessionId) == 24 &&
    offsetof(MmsDx9ExportContextV1, outputFrame) == 32 && offsetof(MmsDx9ExportContextV1, sampleIndex) == 40 &&
    offsetof(MmsDx9ExportContextV1, exportMode) == 44 && offsetof(MmsDx9ExportContextV1, isExport) == 48 &&
    offsetof(MmsDx9ExportContextV1, reserved) == 52, "DX9 export context layout");
static_assert(sizeof(MmsDx9ExportContextApiV1) == 24 && offsetof(MmsDx9ExportContextApiV1, readCurrent) == 16,
    "DX9 export context service layout");
#endif
#endif
