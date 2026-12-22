#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mikumikustudio::interpolation_ui {
inline constexpr int kMiniFirstX = 8, kMiniLastX = 119, kMiniFirstY = 21, kMiniLastY = 116;
inline constexpr int kHandleRadius = 3;

// The control centre is the pixel actually used by the native painter.
// Keep it alongside the exact data, including sub-frame value handles.
struct Control {
    double x = 0, y = 0;
    POINT design{};
    bool operator==(const Control& b) const noexcept {
        return x == b.x && y == b.y && design.x == b.design.x && design.y == b.design.y;
    }
};
struct Mapping {
    std::uint64_t revision = 0;
    bool camera = true, valueMode = false, linear = false, step = false, preview = false;
    bool linked = false;
    std::uint8_t blockedLinks = 0;
    bool Blocked(unsigned handle) const noexcept { return linked && (blockedLinks & handle); }
    std::uint32_t ownerSlot = UINT32_MAX, channel = 0, axis = UINT32_MAX, boneIndex = UINT32_MAX, selectedCount = 0;
    double xMin = 0, xMax = 127, yMin = 0, yMax = 127;
    Control controls[2]{};

    bool SamePlot(const Mapping& b) const noexcept {
        return camera == b.camera && valueMode == b.valueMode && linear == b.linear &&
            linked == b.linked && blockedLinks == b.blockedLinks &&
            step == b.step && preview == b.preview && ownerSlot == b.ownerSlot &&
            channel == b.channel && axis == b.axis && boneIndex == b.boneIndex && selectedCount == b.selectedCount &&
            xMin == b.xMin && xMax == b.xMax && yMin == b.yMin && yMax == b.yMax &&
            controls[0] == b.controls[0] && controls[1] == b.controls[1];
    }
};

inline POINT MiniPoint(double ratio, double value, double low, double high) {
    return {LONG(std::lround(kMiniFirstX + ratio * (kMiniLastX - kMiniFirstX))),
        LONG(std::lround(std::clamp(kMiniLastY - (value - low) / (high - low) * (kMiniLastY - kMiniFirstY),
                                    -4096.0, 4096.0)))};
}

// Rate uses two ordered squares. Value uses the nearest circular grip,
// preferring the outgoing side on a tie.
inline unsigned HitControl(bool valueMode, POINT p, POINT a, POINT b) noexcept {
    if (!valueMode) {
        const auto nearGrip = [&](POINT h) {
            return std::abs(p.x - h.x) <= kHandleRadius + 1 && std::abs(p.y - h.y) <= kHandleRadius + 1;
        };
        return nearGrip(a) ? 1 : nearGrip(b) ? 2 : 0;
    }
    const auto distance = [&](POINT h) {
        const auto dx = p.x - h.x, dy = p.y - h.y;
        return dx * dx + dy * dy;
    };
    const auto d1 = distance(a), d2 = distance(b);
    return (std::min)(d1, d2) > 64 ? 0 : d1 <= d2 ? 1 : 2;
}
} // namespace mikumikustudio::interpolation_ui
