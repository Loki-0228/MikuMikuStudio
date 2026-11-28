#pragma once
#include <d3d9.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace mikumikustudio::classic_msaa {
using Microsoft::WRL::ComPtr;
// Reset can replace the swap-chain surfaces without replacing the D3D9 device.
inline std::atomic<std::uint64_t> resetGeneration{0};

// A legacy HAL may resolve display bytes directly or linearize them first.
// Measure half coverage on a private target, outside the caller's D3D9 scene.
inline int MeasureMidpoint(IDirect3DDevice9* device, UINT ordinal, D3DMULTISAMPLE_TYPE samples) {
    ComPtr<IDirect3DDevice9On12> on12;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (!device || (samples != D3DMULTISAMPLE_2_SAMPLES && samples != D3DMULTISAMPLE_4_SAMPLES &&
        samples != D3DMULTISAMPLE_8_SAMPLES) || device->QueryInterface(IID_PPV_ARGS(&on12)) != E_NOINTERFACE ||
        FAILED(device->GetCreationParameters(&creation)) || creation.DeviceType != D3DDEVTYPE_HAL ||
        creation.AdapterOrdinal != ordinal) return -1;

    D3DCAPS9 caps{};
    D3DVIEWPORT9 viewport{};
    ComPtr<IDirect3DSurface9> back, depth, multisample, resolved, readback;
    ComPtr<IDirect3DStateBlock9> state;
    std::array<ComPtr<IDirect3DSurface9>, 4> targets;
    D3DSURFACE_DESC desc{};
    if (FAILED(device->GetDeviceCaps(&caps)) || FAILED(device->GetViewport(&viewport)) ||
        FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || FAILED(back->GetDesc(&desc)) ||
        (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8)) return -1;
    const UINT count = std::min<UINT>(UINT(targets.size()), caps.NumSimultaneousRTs);
    for (UINT i = 0; i < count; ++i) {
        const HRESULT hr = device->GetRenderTarget(i, &targets[i]);
        if (FAILED(hr) && (!i || hr != D3DERR_NOTFOUND)) return -1;
    }
    const HRESULT depthResult = device->GetDepthStencilSurface(&depth);
    if ((FAILED(depthResult) && depthResult != D3DERR_NOTFOUND) ||
        FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) ||
        FAILED(device->CreateRenderTarget(8, 8, desc.Format, samples, 0, FALSE, &multisample, nullptr)) ||
        FAILED(device->CreateRenderTarget(8, 8, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &resolved, nullptr)) ||
        FAILED(device->CreateOffscreenPlainSurface(8, 8, desc.Format, D3DPOOL_SYSTEMMEM, &readback, nullptr)) ||
        FAILED(device->BeginScene())) return -1;

    // BeginScene succeeded, so no caller-owned scene is open. Always end this
    // one and restore all bindings, including the RTs excluded from D3DSBT_ALL.
    bool ok = true;
    auto check = [&](HRESULT hr) { if (FAILED(hr)) ok = false; };
    check(device->SetDepthStencilSurface(nullptr));
    for (UINT i = 1; i < count; ++i) check(device->SetRenderTarget(i, nullptr));
    check(device->SetRenderTarget(0, multisample.Get()));
    if (ok) {
        const D3DVIEWPORT9 area{0, 0, 8, 8, 0, 1};
        check(device->SetViewport(&area));
        check(device->SetVertexShader(nullptr));
        check(device->SetPixelShader(nullptr));
        check(device->SetStreamSourceFreq(0, 1));
        check(device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
        for (auto rs : {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_FOGENABLE, D3DRS_LIGHTING,
                D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_SCISSORTESTENABLE,
                D3DRS_STENCILENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_CLIPPLANEENABLE})
            check(device->SetRenderState(rs, 0));
        check(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID));
        check(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE));
        check(device->SetRenderState(D3DRS_COLORWRITEENABLE, 15));
        check(device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE));
        check(device->SetTexture(0, nullptr));
        check(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
        check(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
        check(device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1));
        check(device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE));
        check(device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE));
        check(device->SetRenderState(D3DRS_MULTISAMPLEMASK, ~0u));
        check(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0));
        check(device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0x55));
        struct Vertex { float x, y, z, rhw; DWORD color; };
        const Vertex white[] = {{-1,-1,.5f,1,~0u}, {20,-1,.5f,1,~0u}, {-1,20,.5f,1,~0u}};
        if (ok) check(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, white, sizeof(Vertex)));
    }
    check(device->EndScene());
    check(device->SetRenderTarget(0, targets[0].Get()));
    for (UINT i = 1; i < count; ++i) check(device->SetRenderTarget(i, targets[i].Get()));
    check(device->SetDepthStencilSurface(depth.Get()));
    check(state->Apply());
    check(device->SetViewport(&viewport));
    if (!ok || FAILED(device->StretchRect(multisample.Get(), nullptr, resolved.Get(), nullptr, D3DTEXF_NONE)) ||
        FAILED(device->GetRenderTargetData(resolved.Get(), readback.Get()))) return -1;
    D3DLOCKED_RECT lock{};
    if (FAILED(readback->LockRect(&lock, nullptr, D3DLOCK_READONLY))) return -1;
    DWORD pixel;
    std::memcpy(&pixel, static_cast<const BYTE*>(lock.pBits) + 3 * lock.Pitch + 3 * sizeof(DWORD), sizeof(pixel));
    if (FAILED(readback->UnlockRect())) return -1;
    const int r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
    return r == g && g == b ? r : -1;
}
}
