#ifndef MMS_DX12_POSTPROCESS_H
#define MMS_DX12_POSTPROCESS_H

#include "plugin.h"
#include "dx12_export_modes.h"
#include <d3d12.h>

#define MMS_DX12_POSTPROCESS_SERVICE "mms.render.dx12.postprocess"
#define MMS_DX12_POSTPROCESS_EXPORT_MINOR 1u
#define MMS_DX12_POSTPROCESS_PREVIEW 1u

#pragma pack(push, 8)
/* Native DX12 editor preview, after scene rendering and before editor HUD.
   The color subresource starts and must end in RENDER_TARGET state. The host
   binds the color RTV and viewport, owns close and submission, and discards
   the whole pass on errors. Borrowed values are valid during record only.
   Retain native D3D12 objects used by submitted commands until the frame fence. */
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
} MmsDx12PostprocessFrameV1;

typedef MmsResult (MMS_CALL *MmsDx12PostprocessRecordV1)(void*, const MmsDx12PostprocessFrameV1*);
typedef void (MMS_CALL *MmsDx12PostprocessRetireV1)(void*, uint64_t deviceGeneration);

typedef struct MmsDx12PostprocessApiV1 {
    MmsHeader h;
    void* context;
    /* UI thread. One pass per plugin, in ascending order with host load
       order as the tie breaker. Both callbacks must be present or both null.
       Calls from a pass or retirement callback return MMS_E_BUSY. Retirement
       is reported once for each generation used by this registration. */
    MmsResult (MMS_CALL *setPass)(void*, int32_t order, MmsDx12PostprocessRecordV1,
        MmsDx12PostprocessRetireV1, void* user);
} MmsDx12PostprocessApiV1;

typedef struct MmsDx12PostprocessFrameV1_1 {
    MmsDx12PostprocessFrameV1 base;
    /* One MMS_DX12_VIDEO_EXPORT_* bit during export. All tail fields are
       zero in preview. sampleCount includes the final completed sample. */
    uint32_t exportMode, sampleCount;
    uint64_t outputFrame;
    int32_t timelineFrame;
    uint32_t reserved;
    double timelineSeconds;
} MmsDx12PostprocessFrameV1_1;

typedef struct MmsDx12PostprocessModesV1 {
    uint32_t supportedExportModes, enabledExportModes;
    uint32_t enabledFlags, reserved;
} MmsDx12PostprocessModesV1;

typedef struct MmsDx12PostprocessApiV1_1 {
    MmsDx12PostprocessApiV1 preview;
    /* Replaces the client's pass. Preview and export are independent opt-ins.
       A null pair removes the pass and requires zero flags and modes.
       The registered order and callbacks are frozen during native export. */
    MmsResult (MMS_CALL *setPassModes)(void*, int32_t order, uint32_t flags, uint32_t exportModes,
        MmsDx12PostprocessRecordV1, MmsDx12PostprocessRetireV1, void* user);
    MmsResult (MMS_CALL *getModes)(void*, MmsDx12PostprocessModesV1*);
} MmsDx12PostprocessApiV1_1;
#pragma pack(pop)

#endif
