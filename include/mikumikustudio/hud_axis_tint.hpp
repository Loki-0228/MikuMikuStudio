#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mikumikustudio::hud_axis_tint {

// Retints a single BGRA8 pixel in an axis HUD button cell toward targetRgb
// while preserving neutral text/border pixels (low chroma) and value/shade.
inline void RetintBgraPixel(unsigned char* px, std::uint32_t targetRgb) noexcept {
    if (px[3] == 0) return;
    const int b = px[0];
    const int g = px[1];
    const int r = px[2];
    const int hi = (std::max)(r, (std::max)(g, b));
    const int lo = (std::min)(r, (std::min)(g, b));
    const int chroma = hi - lo;
    if (chroma < 24) return;
    const int tr = static_cast<int>((targetRgb >> 16) & 0xFFu);
    const int tg = static_cast<int>((targetRgb >> 8) & 0xFFu);
    const int tb = static_cast<int>(targetRgb & 0xFFu);
    px[0] = static_cast<unsigned char>(std::clamp(lo + (chroma * tb + 127) / 255, 0, 255));
    px[1] = static_cast<unsigned char>(std::clamp(lo + (chroma * tg + 127) / 255, 0, 255));
    px[2] = static_cast<unsigned char>(std::clamp(lo + (chroma * tr + 127) / 255, 0, 255));
}

inline void RetintCell(unsigned char* dst, std::size_t dstPitch, int width, int height,
                       int x0, int y0, int cellW, int cellH, std::uint32_t targetRgb) noexcept {
    const int xEnd = (std::min)(width, x0 + cellW);
    const int yEnd = (std::min)(height, y0 + cellH);
    const int xStart = (std::max)(0, x0);
    const int yStart = (std::max)(0, y0);
    for (int y = yStart; y < yEnd; ++y) {
        unsigned char* row = dst + static_cast<std::size_t>(y) * dstPitch;
        for (int x = xStart; x < xEnd; ++x)
            RetintBgraPixel(row + static_cast<std::size_t>(x) * 4, targetRgb);
    }
}

// Applies per-axis RGB colors to the 512x512 HUD sprite atlas copy.
// When `axisRgb` matches default RGB, dst simply receives an exact copy of src.
inline void ApplyToAtlas(const unsigned char* src, std::size_t srcPitch,
                         unsigned char* dst, std::size_t dstPitch,
                         int width, int height,
                         const std::array<std::uint32_t, 3>& axisRgb) noexcept {
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
    for (int y = 0; y < height; ++y)
        std::memcpy(dst + static_cast<std::size_t>(y) * dstPitch,
                    src + static_cast<std::size_t>(y) * srcPitch, rowBytes);
    if (axisRgb[0] == 0xFF0000u && axisRgb[1] == 0x00FF00u && axisRgb[2] == 0x0000FFu)
        return;
    if (width < 161 || height < 461)
        return;

    // 3-column rotate / move bands (X=1..40, Y=41..80, Z=81..119; 1-based row starts).
    constexpr int kThreeColRows[] = {
        1,    // move highlight (1..30)
        31,   // bone move primary (31..60)
        61,   // bone move alt (61..90)
        91,   // camera move (91..120)
        121,  // rotate highlight (121..150)
        151,  // bone rotate primary (151..180)
        181,  // bone rotate alt (181..210)
        211,  // camera rotate (211..240)
        341,  // accessory rotate (341..370)
        371,  // accessory move (371..400)
    };
    for (int rowY : kThreeColRows) {
        for (int axis = 0; axis < 3; ++axis) {
            const int cellW = (axis == 2) ? 39 : 40;
            RetintCell(dst, dstPitch, width, height, 1 + axis * 40, rowY, cellW, 30, axisRgb[axis]);
        }
    }

    // 4-column scale bands (col 0 = uniform untouched, cols 1..3 = X/Y/Z; y=401..430 and 431..460).
    constexpr int kScaleRows[] = {401, 431};
    for (int rowY : kScaleRows) {
        for (int axis = 0; axis < 3; ++axis)
            RetintCell(dst, dstPitch, width, height, 1 + (axis + 1) * 40, rowY, 40, 30, axisRgb[axis]);
    }
}

}  // namespace mikumikustudio::hud_axis_tint
