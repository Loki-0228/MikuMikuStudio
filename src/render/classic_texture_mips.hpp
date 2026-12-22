#pragma once
#include "mikumikustudio/d3d9_resource_pool.hpp"
#include <d3d9.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>

namespace mikumikustudio::classic_mips {

inline bool NeedsProbe(UINT width, UINT height) {
    // A later level can be odd even when mip zero is even (e.g. 6 -> 3).
    // Once the height is one, both filters use the ordinary linear sample.
    while (height > 1 && !(height & 1) && (width == 1 || !(width & 1))) {
        width = std::max(1u, width / 2);
        height /= 2;
    }
    return height > 1;
}

// The hidden mip levels of a D3D9 autogen texture cannot be locked. Sample
// level 1 of a private texture at texel centers to distinguish the filters.
// An unavailable or unrecognized result keeps the ordinary linear sampler.
inline std::optional<bool> MeasureWideFilter(IDirect3DDevice9* device, UINT ordinal) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDirect3DDevice9On12> on12;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DCAPS9 caps{};
    D3DVIEWPORT9 viewport{};
    RECT clip{};
    if (!device || device->QueryInterface(IID_PPV_ARGS(&on12)) != E_NOINTERFACE ||
        FAILED(device->GetCreationParameters(&creation)) || creation.DeviceType != D3DDEVTYPE_HAL ||
        creation.AdapterOrdinal != ordinal || FAILED(device->GetDeviceCaps(&caps)) ||
        FAILED(device->GetViewport(&viewport)) || FAILED(device->GetScissorRect(&clip))) return std::nullopt;

    ComPtr<IDirect3DTexture9> stripes;
    constexpr auto format = D3DFMT_A8R8G8B8;
    if (FAILED(device->CreateTexture(7, 5, 0, LockableTextureUsage(device, D3DUSAGE_AUTOGENMIPMAP),
            format, SceneResourcePool(device), &stripes, nullptr)) ||
        stripes->GetLevelCount() != 1 || stripes->GetAutoGenFilterType() != D3DTEXF_LINEAR) return std::nullopt;
    D3DLOCKED_RECT bits{};
    if (FAILED(stripes->LockRect(0, &bits, nullptr, 0))) return std::nullopt;
    for (unsigned y = 0; y < 5; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(bits.pBits) + y * bits.Pitch);
        for (unsigned x = 0; x < 7; ++x)
            row[x] = D3DCOLOR_XRGB((x & 1) * 255, (y & 1) * 255, x == 3 ? 255 : 0);
    }
    if (FAILED(stripes->UnlockRect(0))) return std::nullopt;

    std::array<ComPtr<IDirect3DSurface9>, 4> targets;
    const auto count = std::min<UINT>(UINT(targets.size()), caps.NumSimultaneousRTs);
    for (UINT i = 0; i < count; ++i) {
        const auto hr = device->GetRenderTarget(i, &targets[i]);
        if (FAILED(hr) && (!i || hr != D3DERR_NOTFOUND)) return std::nullopt;
    }
    ComPtr<IDirect3DSurface9> depth, result;
    ComPtr<IDirect3DStateBlock9> state;
    ComPtr<IDirect3DVertexDeclaration9> declaration;
    DWORD fvf = 0;
    const auto depthHr = device->GetDepthStencilSurface(&depth);
    if ((FAILED(depthHr) && depthHr != D3DERR_NOTFOUND) ||
        FAILED(device->CreateRenderTarget(3, 2, format, D3DMULTISAMPLE_NONE, 0, TRUE, &result, nullptr)) ||
        FAILED(device->GetVertexDeclaration(&declaration)) || FAILED(device->GetFVF(&fvf)) ||
        FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) || FAILED(device->BeginScene())) return std::nullopt;

    // Only draw into our private target. Never end a caller-owned scene.
    bool ok = true;
    const auto check = [&](HRESULT hr) { if (FAILED(hr)) ok = false; };
    check(device->SetDepthStencilSurface(nullptr));
    for (UINT i = 1; i < count; ++i) check(device->SetRenderTarget(i, nullptr));
    check(device->SetRenderTarget(0, result.Get()));
    check(device->SetVertexShader(nullptr));
    check(device->SetPixelShader(nullptr));
    check(device->SetStreamSourceFreq(0, 1));
    check(device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1));
    for (auto rs : {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE, D3DRS_ALPHATESTENABLE,
                    D3DRS_ALPHABLENDENABLE, D3DRS_FOGENABLE, D3DRS_LIGHTING, D3DRS_SCISSORTESTENABLE,
                    D3DRS_SRGBWRITEENABLE, D3DRS_DITHERENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_WRAP0})
        check(device->SetRenderState(rs, 0));
    check(device->SetRenderState(D3DRS_COLORWRITEENABLE, 15));
    check(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID));
    check(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
    check(device->SetTexture(0, stripes.Get()));
    check(device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0));
    check(device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE));
    check(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    check(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE));
    check(device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1));
    check(device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE));
    check(device->SetTextureStageState(0, D3DTSS_RESULTARG, D3DTA_CURRENT));
    check(device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE));
    for (auto filter : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER})
        check(device->SetSamplerState(0, filter, D3DTEXF_POINT));
    for (auto option : {D3DSAMP_MIPMAPLODBIAS, D3DSAMP_MAXMIPLEVEL, D3DSAMP_SRGBTEXTURE})
        check(device->SetSamplerState(0, option, 0));
    struct Vertex { float x, y, z, rhw, u, v; };
    const Vertex quad[] = {{-.5f,-.5f,0,1,0,0}, {2.5f,-.5f,0,1,1,0},
                           {-.5f,1.5f,0,1,0,1}, {2.5f,1.5f,0,1,1,1}};
    if (ok) check(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)));
    check(device->EndScene());
    for (UINT i = 0; i < count; ++i) check(device->SetRenderTarget(i, targets[i].Get()));
    check(device->SetDepthStencilSurface(depth.Get()));
    check(state->Apply());
    // D3DSBT_ALL can leave the probe FVF set when the entry declaration was null.
    check(fvf ? device->SetFVF(fvf) : device->SetVertexDeclaration(declaration.Get()));
    check(device->SetViewport(&viewport));
    check(device->SetScissorRect(&clip));
    if (!ok || FAILED(result->LockRect(&bits, nullptr, D3DLOCK_READONLY))) return std::nullopt;

    // Alternating columns/rows measure the center weight. The blue impulse
    // also rejects a constant 2-by-2 average and an unfiltered mip zero.
    constexpr int linearRed[] = {170, 255, 170}, linearBlue[] = {0, 255, 0};
    bool linear = true;
    constexpr int red[] = {115, 128, 140}, green[] = {115, 140}, blue[] = {0, 128, 0};
    for (unsigned y = 0; y < 2; ++y) {
        const auto* row = reinterpret_cast<const DWORD*>(static_cast<const char*>(bits.pBits) + y * bits.Pitch);
        for (unsigned x = 0; x < 3; ++x) {
            const auto matches = [pixel = row[x]](int r, int g, int b) {
                return std::abs(int((pixel >> 16) & 255) - r) <= 3 &&
                       std::abs(int((pixel >> 8) & 255) - g) <= 3 &&
                       std::abs(int(pixel & 255) - b) <= 3;
            };
            ok &= matches(red[x], green[y], blue[x]);
            linear &= matches(linearRed[x], 191, linearBlue[x]);
        }
    }
    if (FAILED(result->UnlockRect()) || (!ok && !linear)) return std::nullopt;
    return ok;
}
} // namespace mikumikustudio::classic_mips
