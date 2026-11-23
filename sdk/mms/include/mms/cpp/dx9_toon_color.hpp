#pragma once

#include <d3d9.h>
#include <wrl/client.h>
#include <array>

namespace mms::dx9 {

inline std::array<float, 4> ReadFixedToonColor(IDirect3DBaseTexture9* texture) noexcept {
    std::array<float, 4> color{1.f, 1.f, 1.f, 1.f};
    if (!texture) return color;

    // Cache on the resource. Releasing it also releases the value, even if COM reuses its address.
    constexpr GUID key{0x1102d63e, 0x061d, 0x4a49, {0xa1, 0x88, 0xca, 0x55, 0xb8, 0x60, 0xdd, 0xc9}};
    std::array<float, 4> cached;
    DWORD size = sizeof(cached);
    if (SUCCEEDED(texture->GetPrivateData(key, cached.data(), &size)) && size == sizeof(cached)) return cached;

    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture2d;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> surface;
    D3DSURFACE_DESC desc{};
    if (SUCCEEDED(texture->QueryInterface(IID_PPV_ARGS(&texture2d))) && texture2d &&
        SUCCEEDED(texture2d->GetSurfaceLevel(0, &surface)) && surface &&
        SUCCEEDED(surface->GetDesc(&desc)) && desc.Width && desc.Height &&
        (desc.Format == D3DFMT_R8G8B8 || desc.Format == D3DFMT_A8R8G8B8 || desc.Format == D3DFMT_X8R8G8B8)) {
        const auto height = static_cast<LONG>(desc.Height);
        const RECT lastPixel{0, height - 1, 1, height};
        D3DLOCKED_RECT locked{};
        if (SUCCEEDED(surface->LockRect(&locked, &lastPixel, D3DLOCK_READONLY))) {
            if (const auto* pixel = static_cast<const unsigned char*>(locked.pBits)) {
                color = {pixel[2] / 255.f, pixel[1] / 255.f, pixel[0] / 255.f,
                    desc.Format == D3DFMT_A8R8G8B8 ? pixel[3] / 255.f : 1.f};
            }
            surface->UnlockRect();
        }
    }
    texture->SetPrivateData(key, color.data(), sizeof(color), 0);
    return color;
}

}
