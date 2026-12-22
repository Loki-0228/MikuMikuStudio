#pragma once

#include <d3d9.h>
#include <cstdint>

namespace mikumikustudio::scene_font {
// Only the host's completed, immutable glyph atlas carries this tag. A
// replacement may reuse the same DX9 address and must have a fresh revision.
inline constexpr GUID revisionKey =
    {0x69c5fbdb,0x5ac1,0x47ee,{0x9d,0x5f,0x1d,0x48,0x24,0xac,0xed,0x64}};

inline std::uint64_t Revision(IDirect3DTexture9* texture) noexcept {
    std::uint64_t revision = 0;
    DWORD bytes = sizeof(revision);
    return texture && SUCCEEDED(texture->GetPrivateData(revisionKey, &revision, &bytes)) &&
        bytes == sizeof(revision) ? revision : 0;
}

struct UploadStamp {
    std::uint64_t revision = 0, reset = 0;
    bool Matches(const UploadStamp& source) const noexcept {
        return revision && revision == source.revision && reset == source.reset;
    }
};
} // namespace mikumikustudio::scene_font
