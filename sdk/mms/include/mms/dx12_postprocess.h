#ifndef MMS_DX12_POSTPROCESS_H
#define MMS_DX12_POSTPROCESS_H

#include "plugin.h"
#include "dx12_export_modes.h"
#include <d3d12.h>

#define MMS_DX12_POSTPROCESS_SERVICE "mms.render.dx12.postprocess"
#define MMS_DX12_POSTPROCESS_PREVIEW 1u

#pragma pack(push, 8)
/* Unified V1.0 native DX12 ordered postprocess frame (preview & export).
   The color subresource starts and must end in RENDER_TARGET state.
   depth is the borrowed single-sample R32_TYPELESS scene depth resource
   (may be NULL if unavailable); view and projection are row-major camera matrices
   matching the native DX12 viewport so 3D simulation overlays (e.g. hair/fluid/
   particles) can depth-composite cleanly alongside MME-DX12/ray-tracing passes. */
typedef struct MmsDx12PostprocessFrameV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    uint64_t frameSerial; /* Increases within a device generation. */
    uint32_t width, height;
    DXGI_FORMAT colorFormat;
    uint32_t reserved;
    ID3D12Device* device;
    ID3D12GraphicsCommandList* commands;
    ID3D12Resource* color;
    D3D12_CPU_DESCRIPTOR_HANDLE colorRtv;
    void* lifetime;
    MmsResult (MMS_CALL *retain)(void* lifetime, IUnknown* object);
    /* One MMS_DX12_VIDEO_EXPORT_* bit during export; all zero in preview. */
    uint32_t exportMode, sampleCount;
    uint64_t outputFrame;
    int32_t timelineFrame;
    uint32_t reserved2;
    double timelineSeconds;
    /* Read-only single-sample R32_TYPELESS depth and row-major camera matrices. */
    ID3D12Resource* depth;
    float view[16];
    float projection[16];
    /* Extensible on-demand frame data query (shares MMS_DX12_FRAME_DATA_* namespace). */
    void* frameDataContext;
    MmsResult (MMS_CALL *queryData)(void* frameDataContext, MmsString dataId,
        void* outStruct, uint32_t outSize);
} MmsDx12PostprocessFrameV1;

typedef MmsResult (MMS_CALL *MmsDx12PostprocessRecordV1)(void*, const MmsDx12PostprocessFrameV1*);
typedef void (MMS_CALL *MmsDx12PostprocessRetireV1)(void*, uint64_t deviceGeneration);

typedef struct MmsDx12PostprocessModesV1 {
    uint32_t supportedExportModes, enabledExportModes;
    uint32_t enabledFlags, reserved;
} MmsDx12PostprocessModesV1;

/* Unified V1.0 DX12 ordered postprocess API. */
typedef struct MmsDx12PostprocessApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setPass)(void*, int32_t order, MmsDx12PostprocessRecordV1,
        MmsDx12PostprocessRetireV1, void* user);
    MmsResult (MMS_CALL *setPassModes)(void*, int32_t order, uint32_t flags, uint32_t exportModes,
        MmsDx12PostprocessRecordV1, MmsDx12PostprocessRetireV1, void* user);
    MmsResult (MMS_CALL *getModes)(void*, MmsDx12PostprocessModesV1*);
} MmsDx12PostprocessApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsDx12PostprocessFrameV1) == 272 &&
    offsetof(MmsDx12PostprocessFrameV1, commands) == 48 &&
    offsetof(MmsDx12PostprocessFrameV1, exportMode) == 88 &&
    offsetof(MmsDx12PostprocessFrameV1, depth) == 120 &&
    offsetof(MmsDx12PostprocessFrameV1, view) == 128 &&
    offsetof(MmsDx12PostprocessFrameV1, projection) == 192 &&
    offsetof(MmsDx12PostprocessFrameV1, frameDataContext) == 256 &&
    offsetof(MmsDx12PostprocessFrameV1, queryData) == 264);
static_assert(sizeof(MmsDx12PostprocessApiV1) == 40 &&
    offsetof(MmsDx12PostprocessApiV1, setPass) == 16 &&
    offsetof(MmsDx12PostprocessApiV1, setPassModes) == 24 &&
    offsetof(MmsDx12PostprocessApiV1, getModes) == 32);
static_assert(sizeof(MmsDx12PostprocessModesV1) == 16);
#endif
#endif
