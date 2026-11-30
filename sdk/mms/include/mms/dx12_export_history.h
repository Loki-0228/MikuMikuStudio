#ifndef MMS_DX12_EXPORT_HISTORY_H
#define MMS_DX12_EXPORT_HISTORY_H

#include "dx12_viewport.h"

#define MMS_DX12_EXPORT_HISTORY_SERVICE "mms.render.dx12.export-history"

#pragma pack(push, 8)
typedef struct MmsDx12ExportHistoryV1 {
    MmsHeader h;
    uint64_t previewGeneration;
} MmsDx12ExportHistoryV1;

typedef struct MmsDx12ExportHistoryApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readPreview)(void* context, const MmsDx12ViewportFrameV1* exportFrame,
        MmsDx12ExportHistoryV1* out);
} MmsDx12ExportHistoryApiV1;
#pragma pack(pop)

#endif
