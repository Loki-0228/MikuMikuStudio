#ifndef MMS_DX12_DEPTH_TRANSFER_H
#define MMS_DX12_DEPTH_TRANSFER_H

#include "dx12_viewport.h"

#define MMS_DX12_DEPTH_TRANSFER_SERVICE "mms.render.dx12.depth-transfer"
#define MMS_DX12_DEPTH_TRANSFER_UNKNOWN 0u
#define MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE 1u
#define MMS_DX12_DEPTH_TRANSFER_KEEP 2u
#define MMS_DX12_DEPTH_TRANSFER_UNSUPPORTED 3u
#define MMS_DX12_DEPTH_TRANSFER_AVERAGE 4u
#define MMS_DX12_DEPTH_TRANSFER_MIN 5u
#define MMS_DX12_DEPTH_TRANSFER_MAX 6u

#pragma pack(push, 8)
typedef struct MmsDx12DepthTransferV1 {
    MmsHeader h;
    uint32_t depthExpand, stencilExpand;
    uint32_t depthResolve, depthSample;
    uint32_t stencilResolve, stencilSample;
} MmsDx12DepthTransferV1;

typedef struct MmsDx12DepthTransferApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readPolicy)(void* context, const MmsDx12ViewportFrameV1* frame,
        DXGI_FORMAT depthFormat, DXGI_SAMPLE_DESC multisample, MmsDx12DepthTransferV1* out);
} MmsDx12DepthTransferApiV1;
#pragma pack(pop)

#endif
