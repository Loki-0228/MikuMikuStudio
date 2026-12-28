#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace mikumikustudio {
class MMDApp;
void SyncLightControls(MMDApp* app);

namespace ui {
inline int HundredthTick(float value) noexcept {
    // A tick stored as a float can be slightly below its nominal hundredth.
    // Recover it exactly, retaining truncation for authored in-between values.
    if (!std::isfinite(value)) return 0;
    const double scaled = (std::clamp)(double(value) * 100.,
        double((std::numeric_limits<int>::min)()), double((std::numeric_limits<int>::max)()));
    const int nearest = static_cast<int>(std::round(scaled));
    return static_cast<float>(double(nearest) / 100.) == value ? nearest : static_cast<int>(scaled);
}
inline int MorphPanelTick(float value) noexcept {
    return HundredthTick(value);
}
inline void FormatLightDirection(char* text, std::size_t size, double value) noexcept {
    std::snprintf(text, size, "%+.2f", value);
}
inline int ShadowDistanceTick(float distance) noexcept {
    if (!std::isfinite(distance)) return 0;
    return static_cast<int>(std::round((std::clamp)(10000. - double(distance) * 100000.,
        double((std::numeric_limits<int>::min)()), double((std::numeric_limits<int>::max)()))));
}
}
}
