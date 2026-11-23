#pragma once

#include <d3d9.h>
#include <atomic>

namespace mikumikustudio {
// Set after device creation. Private-desktop 9Ex allocations cannot use
// D3DPOOL_MANAGED. Other devices keep their normal allocation policy.
inline std::atomic<IDirect3DDevice9*> isolatedExDevice{nullptr};

inline D3DPOOL SceneResourcePool(IDirect3DDevice9* device) noexcept {
    return device && device == isolatedExDevice.load(std::memory_order_relaxed)
        ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
}
inline DWORD SceneMeshOptions(IDirect3DDevice9* device, DWORD options) noexcept {
    constexpr DWORD managed = 0x220; // D3DXMESH_VB_MANAGED | D3DXMESH_IB_MANAGED
    return SceneResourcePool(device) == D3DPOOL_DEFAULT ? options & ~managed : options;
}
inline DWORD LockableTextureUsage(IDirect3DDevice9* device, DWORD usage = 0) noexcept {
    return SceneResourcePool(device) == D3DPOOL_DEFAULT ? usage | D3DUSAGE_DYNAMIC : usage;
}
}
