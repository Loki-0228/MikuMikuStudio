#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mikumikustudio::effect_res {

// Decompresses "LFX1" (LZNT1) RCDATA blobs emitted by scripts/gen_resources.py
// for full builds. Uncompressed blobs (e.g. mmd932 raw HLSL or plain D3DX
// bytecode) return false so callers use the original resource bytes verbatim.
inline bool MaybeDecompress(const char* data, DWORD size, std::vector<char>& out) {
    if (!data || size < 8 || std::memcmp(data, "LFX1", 4) != 0) return false;
    std::uint32_t rawSize = 0;
    std::memcpy(&rawSize, data + 4, 4);
    if (rawSize == 0 || rawSize > 64u * 1024u * 1024u) return false;
    using RtlDecompressBufferFn = LONG(NTAPI*)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG);
    auto* ntdll = GetModuleHandleW(L"ntdll.dll");
    auto* decompress = ntdll
        ? reinterpret_cast<RtlDecompressBufferFn>(GetProcAddress(ntdll, "RtlDecompressBuffer"))
        : nullptr;
    if (!decompress) return false;
    out.resize(rawSize);
    ULONG finalSize = 0;
    const LONG status = decompress(
        0x0002 /* COMPRESSION_FORMAT_LZNT1 */,
        reinterpret_cast<PUCHAR>(out.data()), rawSize,
        const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(data + 8)),
        size - 8, &finalSize);
    if (status < 0 || finalSize != rawSize) {
        out.clear();
        return false;
    }
    return true;
}

}  // namespace mikumikustudio::effect_res
