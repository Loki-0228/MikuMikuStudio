#pragma once

#include <d3d9.h>
#include <mms/dx12_viewport.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <tuple>
#include <vector>

namespace mikumikustudio {
template<class Writer>
void WriteModelToonSamplerAddress(Writer&& write) {
    write(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    write(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}

template<class Writer>
void WriteModelTailSamplerAddress(Writer&& write) {
    write(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    write(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
}

using NativeSamplerWrite = std::tuple<DWORD, D3DSAMPLERSTATETYPE, DWORD>;

inline void WriteNativeSamplerState(MmsDx12SamplerStateSnapshotV1& snapshot, DWORD sampler,
                                    D3DSAMPLERSTATETYPE type, DWORD value) {
    const bool vertex = sampler >= D3DVERTEXTEXTURESAMPLER0 && sampler <= D3DVERTEXTEXTURESAMPLER3;
    const auto index = vertex ? sampler - D3DVERTEXTEXTURESAMPLER0 : sampler;
    if (index >= (vertex ? 4u : 16u)) return;
    auto& target = vertex ? snapshot.vertex[index] : snapshot.pixel[index];
    switch (type) {
    case D3DSAMP_MINFILTER: target.minFilter = value; break;
    case D3DSAMP_MAGFILTER: target.magFilter = value; break;
    case D3DSAMP_MIPFILTER: target.mipFilter = value; break;
    case D3DSAMP_MAXANISOTROPY: target.maxAnisotropy = value; break;
    case D3DSAMP_ADDRESSU: target.addressU = value; break;
    case D3DSAMP_ADDRESSV: target.addressV = value; break;
    case D3DSAMP_ADDRESSW: target.addressW = value; break;
    case D3DSAMP_BORDERCOLOR: target.borderColor = value; break;
    case D3DSAMP_MIPMAPLODBIAS: std::memcpy(&target.mipMapLodBias, &value, sizeof(value)); break;
    case D3DSAMP_MAXMIPLEVEL: target.maxMipLevel = value; break;
    case D3DSAMP_SRGBTEXTURE: target.srgbTexture = value; break;
    default: break;
    }
}

inline MmsDx12SamplerStateSnapshotV1 CaptureNativeSamplerState(IDirect3DDevice9* device) {
    MmsDx12SamplerStateSnapshotV1 result{};
    result.base.h = {sizeof(result), 1, 0};
    if (!device) return result;
    constexpr D3DSAMPLERSTATETYPE types[]{
        D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_MAXANISOTROPY,
        D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_ADDRESSW, D3DSAMP_BORDERCOLOR,
        D3DSAMP_MIPMAPLODBIAS, D3DSAMP_MAXMIPLEVEL, D3DSAMP_SRGBTEXTURE
    };
    for (unsigned stage = 0; stage != 2; ++stage) {
        const auto count = stage ? 4u : 16u;
        auto& mask = stage ? result.vertexMask : result.pixelMask;
        for (DWORD i = 0; i < count; ++i) {
            const auto sampler = stage ? D3DVERTEXTEXTURESAMPLER0 + i : i;
            bool valid = true;
            for (const auto type : types) {
                DWORD value = 0;
                if (FAILED(device->GetSamplerState(sampler, type, &value))) {
                    valid = false;
                    break;
                }
                WriteNativeSamplerState(result, sampler, type, value);
            }
            if (valid) mask |= 1u << i;
        }
    }
    return result;
}

std::vector<NativeSamplerWrite> CaptureStockSamplerWrites(void* opaque, const char* technique);
}
