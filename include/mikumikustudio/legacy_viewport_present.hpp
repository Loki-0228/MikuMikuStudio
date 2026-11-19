#pragma once
#include <d3d9.h>

namespace mikumikustudio {

// Keep the same cropped destination as the legacy device Present path.
// Some implementations reject the nonblocking swap-chain entry point;
// let those devices keep the existing compatible Present behavior.
inline HRESULT TryPresentD3D9Viewport(IDirect3DDevice9* device, const RECT* source,
        const RECT* destination, HWND window, const RGNDATA* dirty) noexcept {
    IDirect3DSwapChain9* chain = nullptr;
    HRESULT result = device->GetSwapChain(0, &chain);
    if (SUCCEEDED(result) && chain) {
        result = chain->Present(source, destination, window, dirty, D3DPRESENT_DONOTWAIT);
        chain->Release();
        if (result != D3DERR_INVALIDCALL && result != D3DERR_NOTAVAILABLE && result != E_NOTIMPL)
            return result;
    } else if (result == D3DERR_DEVICELOST || result == D3DERR_DEVICENOTRESET) {
        return result;
    }
    return device->Present(source, destination, window, dirty);
}

}  // namespace mikumikustudio
