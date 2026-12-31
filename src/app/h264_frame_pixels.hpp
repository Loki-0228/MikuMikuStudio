#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace mikumikustudio::h264_pixels {

// 4:2:0 encoders require even dimensions. Extend the right and bottom edges
// in the encoder buffer only. The source keeps its original dimensions.
constexpr int CodedExtent(int extent) { return extent + (extent & 1); }

// Zero pitch denotes the packed bottom-up AVI/MOV buffer. A mapped DX12
// readback is already top-down and may contain padding between scanlines.
inline const unsigned char* SourceRow(const unsigned char* source, int y,
                                      int width, int height, std::size_t topDownPitch) {
    y = std::min(y, height - 1);
    return topDownPitch ? source + y * topDownPitch
                        : source + std::size_t(height - 1 - y) * width * 4;
}

inline void CopyPaddedBgra(const unsigned char* source, int width, int height,
                           unsigned char* target, std::size_t topDownPitch = 0) {
    const auto rowBytes = static_cast<std::size_t>(width) * 4;
    const auto pitch = static_cast<std::size_t>(CodedExtent(width)) * 4;
    if (!topDownPitch && !(width & 1) && !(height & 1)) {
        std::memcpy(target, source, rowBytes * height);
        return;
    }
    // Software RGB32 retains its negative stride.
    const int lines = CodedExtent(height);
    for (int y = 0; y < lines; ++y) {
        const auto* row = SourceRow(source, y, width, height, topDownPitch);
        auto* out = target + (lines - 1 - y) * pitch;
        std::memcpy(out, row, rowBytes);
        if (width & 1) std::memcpy(out + rowBytes, row + rowBytes - 4, 4);
    }
}

#if defined(_M_X64) || defined(__SSE2__)
struct Channels8 { __m128i b, g, r; };

inline Channels8 LoadBgra8(const unsigned char* pixels) {
    const auto lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pixels));
    const auto hi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pixels + 16));
    const auto mask = _mm_set1_epi32(255);
    const auto pack = [mask](__m128i a, __m128i b) {
        return _mm_packs_epi32(_mm_and_si128(a, mask), _mm_and_si128(b, mask));
    };
    return {pack(lo, hi), pack(_mm_srli_epi32(lo, 8), _mm_srli_epi32(hi, 8)),
            pack(_mm_srli_epi32(lo, 16), _mm_srli_epi32(hi, 16))};
}

inline __m128i FullLuma8(Channels8 c) {
    // Unsigned 16-bit arithmetic is exact through 256 * 255 + 128.
    const auto b = _mm_mullo_epi16(c.b, _mm_set1_epi16(19));
    const auto g = _mm_mullo_epi16(c.g, _mm_set1_epi16(183));
    const auto r = _mm_mullo_epi16(c.r, _mm_set1_epi16(54));
    return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(b, g),
                                        _mm_add_epi16(r, _mm_set1_epi16(128))), 8);
}

inline void StoreLuma8(unsigned char* out, Channels8 c) {
    const auto scaled = _mm_mullo_epi16(FullLuma8(c), _mm_set1_epi16(219));
    const auto rounded = _mm_srli_epi16(_mm_add_epi16(scaled, _mm_set1_epi16(128)), 8);
    const auto y = _mm_add_epi16(rounded, _mm_set1_epi16(16)); // range 16..234
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_packus_epi16(y, y));
}

inline __m128i Average2x2(__m128i top, __m128i bottom) {
    const auto sums = _mm_madd_epi16(_mm_add_epi16(top, bottom), _mm_set1_epi16(1));
    const auto mean = _mm_srli_epi32(sums, 2);
    return _mm_packs_epi32(mean, mean);
}

inline void StoreChroma8(unsigned char* out, Channels8 top, Channels8 bottom) {
    const Channels8 mean{Average2x2(top.b, bottom.b), Average2x2(top.g, bottom.g),
                         Average2x2(top.r, bottom.r)};
    const auto full = FullLuma8(mean);
    // |B-Y| <= 236 and |R-Y| <= 201, so signed products fit in 16 bits.
    const auto u = _mm_mullo_epi16(_mm_sub_epi16(mean.b, full), _mm_set1_epi16(121));
    const auto v = _mm_mullo_epi16(_mm_sub_epi16(mean.r, full), _mm_set1_epi16(143));
    const auto uv = _mm_add_epi16(_mm_srai_epi16(_mm_unpacklo_epi16(u, v), 8), _mm_set1_epi16(128));
    const auto clamped = _mm_min_epi16(_mm_max_epi16(uv, _mm_set1_epi16(16)), _mm_set1_epi16(240));
    _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_packus_epi16(clamped, clamped));
}
#endif

// Hardware input is top-down BT.709 studio-range NV12. Process both planes
// together so each 2x2 block is read once from the mapped readback buffer.
inline void ConvertBgraToNv12(const unsigned char* bgra, int width, int height,
                              unsigned char* nv12, std::size_t topDownPitch = 0) {
    const auto pitch = static_cast<std::size_t>(CodedExtent(width));
    auto* chroma = nv12 + pitch * CodedExtent(height);
    for (int y = 0; y < height; y += 2) {
        const auto* row0 = SourceRow(bgra, y, width, height, topDownPitch);
        const auto* row1 = SourceRow(bgra, y + 1, width, height, topDownPitch);
        auto* y0 = nv12 + y * pitch;
        auto* y1 = y0 + pitch;
        auto* uv = chroma + (y / 2) * pitch;
        int x = 0;
#if defined(_M_X64) || defined(__SSE2__)
        for (; x + 8 <= width; x += 8) {
            const auto top = LoadBgra8(row0 + x * 4);
            const auto bottom = LoadBgra8(row1 + x * 4);
            StoreLuma8(y0 + x, top);
            StoreLuma8(y1 + x, bottom);
            StoreChroma8(uv + x, top, bottom);
        }
#endif
        for (; x < width; x += 2) {
            int b = 0, g = 0, r = 0;
            for (int dy = 0; dy < 2; ++dy) {
                const auto* row = dy == 0 ? row0 : row1;
                auto* luma = dy == 0 ? y0 : y1;
                for (int dx = 0; dx < 2; ++dx) {
                    const auto* p = row + std::min(x + dx, width - 1) * 4;
                    const int full = (54 * p[2] + 183 * p[1] + 19 * p[0] + 128) >> 8;
                    luma[x + dx] = static_cast<unsigned char>(16 + ((219 * full + 128) >> 8));
                    b += p[0];
                    g += p[1];
                    r += p[2];
                }
            }
            b /= 4;
            g /= 4;
            r /= 4;
            const int full = (54 * r + 183 * g + 19 * b + 128) >> 8;
            uv[x] = static_cast<unsigned char>(std::clamp(128 + (((b - full) * 121) >> 8), 16, 240));
            uv[x + 1] = static_cast<unsigned char>(std::clamp(128 + (((r - full) * 143) >> 8), 16, 240));
        }
    }
}

} // namespace mikumikustudio::h264_pixels
