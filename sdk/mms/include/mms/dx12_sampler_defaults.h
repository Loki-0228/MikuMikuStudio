#ifndef MMS_DX12_SAMPLER_DEFAULTS_H
#define MMS_DX12_SAMPLER_DEFAULTS_H

#include "dx12_viewport.h"

#define MMS_DX12_SAMPLER_DEFAULTS_SERVICE "mms.render.dx12.sampler-defaults"
#define MMS_DX12_SAMPLER_SNAPSHOT_SERVICE "mms.render.dx12.sampler-snapshot"
#define MMS_DX12_SAMPLER_STAGE_PIXEL 0u
#define MMS_DX12_SAMPLER_STAGE_VERTEX 1u
#define MMS_DX12_SAMPLER_FILTER_NONE 0u
#define MMS_DX12_SAMPLER_FILTER_POINT 1u
#define MMS_DX12_SAMPLER_FILTER_LINEAR 2u
#define MMS_DX12_SAMPLER_FILTER_ANISOTROPIC 3u

#pragma pack(push, 8)
typedef struct MmsDx12SamplerDefaultsV1 {
    MmsHeader h;
    uint32_t minFilter, magFilter, mipFilter, maxAnisotropy;
} MmsDx12SamplerDefaultsV1;

typedef struct MmsDx12SamplerDefaultsApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readDefaults)(void* context, const MmsDx12ViewportFrameV1* frame,
        uint32_t stage, uint32_t slot, MmsDx12SamplerDefaultsV1* out);
} MmsDx12SamplerDefaultsApiV1;

typedef struct MmsDx12SamplerSnapshotApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readCurrent)(void* context, uint32_t stage, uint32_t slot, MmsDx12SamplerDefaultsV1* out);
} MmsDx12SamplerSnapshotApiV1;
#pragma pack(pop)

#endif
