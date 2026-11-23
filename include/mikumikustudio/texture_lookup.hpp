#pragma once

#include "mikumikustudio/d3d_wrapper.hpp"
#include <atomic>
#include <cstdlib>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace mikumikustudio {
namespace texture_lookup_detail {
// Keep the ABI-pinned renderer unchanged. Keys own their strings so clearing a
// renderer never leaves a dangling string_view in another thread's index.
inline std::atomic<std::uint64_t> generation{1};
struct Index {
    D3DRenderer* renderer = nullptr;
    std::uint64_t generation = 0;
    std::deque<std::wstring> names;
    std::unordered_map<std::wstring_view, ResourcePoolEntry*> entries;
    std::unordered_map<IUnknown*, D3DSURFACE_DESC> descriptions;
};
inline thread_local Index index;
}

// Call before reset/disposal/reload and after publishing a newly loaded entry.
// Resource access itself remains on the renderer's owning thread.
inline void InvalidateTextureLookup() {
    texture_lookup_detail::generation.fetch_add(1, std::memory_order_relaxed);
}

inline void ReleaseTexturePool(D3DRenderer& renderer) {
    for (auto& slot : renderer.resourcePool) {
        auto retired = std::exchange(slot, ResourcePoolEntry{});
        std::free(retired.heapBuffer);
        if (retired.comObject) retired.comObject->Release();
    }
    InvalidateTextureLookup();
}

inline ResourcePoolEntry* FindTextureResource(D3DRenderer* renderer, const wchar_t* name) {
    if (!renderer || !name || !*name) return nullptr;
    auto& index = texture_lookup_detail::index;
    const auto generation = texture_lookup_detail::generation.load(std::memory_order_relaxed);
    if (index.renderer != renderer || index.generation != generation) {
        index.entries.clear();
        index.names.clear();
        index.descriptions.clear();
        for (auto& entry : renderer->resourcePool) {
            const auto* path = static_cast<const wchar_t*>(entry.heapBuffer);
            if (!path) break;
            index.names.emplace_back(path);
            // The original scan returns the first exact, case-sensitive match.
            index.entries.emplace(std::wstring_view(index.names.back()), &entry);
        }
        index.renderer = renderer;
        index.generation = generation;
    }
    const auto found = index.entries.find(std::wstring_view(name));
    return found == index.entries.end() ? nullptr : found->second;
}

// The level description is immutable for a texture. Cache scalar copies only
// and drop them whenever the renderer publishes or invalidates its name index.
inline bool DescribeTextureResource(D3DRenderer* renderer, const wchar_t* name,
                                    D3DSURFACE_DESC& out, std::uint64_t& revision) {
    if (!renderer || !name || !*name) return false;
    const auto* entry = FindTextureResource(renderer, name);
    auto& index = texture_lookup_detail::index;
    revision = index.generation;
    if (!entry || !entry->comObject) return false;
    auto found = index.descriptions.find(entry->comObject);
    if (found != index.descriptions.end()) {
        out = found->second;
        return true;
    }
    IDirect3DTexture9* texture = nullptr;
    if (FAILED(entry->comObject->QueryInterface(IID_PPV_ARGS(&texture))) || !texture) return false;
    D3DSURFACE_DESC level{};
    const auto status = texture->GetLevelDesc(0, &level);
    texture->Release();
    if (FAILED(status)) return false;
    index.descriptions.emplace(entry->comObject, level);
    out = level;
    return true;
}
} // namespace mikumikustudio
