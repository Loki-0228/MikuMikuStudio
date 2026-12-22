#pragma once
#include "mikumikustudio/d3dx_dyn.hpp"
#include "../src/render/compressed_effect.hpp"

namespace mikumikustudio::test {

// These fixtures use a bare D3D9 device without the host resource hook.
// Feed D3DX the same unpacked bytes while preserving raw resource builds.
inline HRESULT LoadModelEffect(IDirect3DDevice9* device, int resource, void** effect) {
    auto& api = d3dx::Get();
    const auto info = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
    const DWORD size = info ? SizeofResource(nullptr, info) : 0;
    const auto memory = size ? LoadResource(nullptr, info) : nullptr;
    const auto* data = memory ? static_cast<const char*>(LockResource(memory)) : nullptr;
    if (!data) return HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);
    if (size < 4 || std::memcmp(data, "LFX1", 4) != 0)
        return api.createEffectFromResA(device, nullptr, MAKEINTRESOURCEA(resource),
                                        nullptr, nullptr, 0, nullptr, effect, nullptr);
    std::vector<char> decoded;
    if (!effect_res::MaybeDecompress(data, size, decoded)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (!api.createEffect) return E_NOINTERFACE;
    return api.createEffect(device, decoded.data(), static_cast<UINT>(decoded.size()),
                            nullptr, nullptr, 0, nullptr, effect, nullptr);
}

} // namespace mikumikustudio::test
