#pragma once
#include "mikumikustudio/build_profile.hpp"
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
#if MMD_ORIGINAL_PROFILE
    return static_cast<int>(scaled);
#else
    const int nearest = static_cast<int>(std::round(scaled));
    return static_cast<float>(double(nearest) / 100.) == value ? nearest : static_cast<int>(scaled);
#endif
}
inline int MorphPanelTick(float value) noexcept {
#if MMD_ORIGINAL_PROFILE
    // The original panel refresh multiplies in single precision.
    return static_cast<int>(value * 100.0f);
#else
    return HundredthTick(value);
#endif
}
inline void FormatLightDirection(char* text, std::size_t size, double value) noexcept {
#if MMD_ORIGINAL_PROFILE
    // VC9 rounded an exact half away from zero.
    const double magnitude = std::floor(std::fabs(value) * 10.0 + 0.5) / 10.0;
    std::snprintf(text, size, "%+3.1f", std::copysign(magnitude, value));
#else
    std::snprintf(text, size, "%+.2f", value);
#endif
}
inline int ShadowDistanceTick(float distance) noexcept {
    if (!std::isfinite(distance)) return 0;
    return static_cast<int>(std::round((std::clamp)(10000. - double(distance) * 100000.,
        double((std::numeric_limits<int>::min)()), double((std::numeric_limits<int>::max)()))));
}
}
}
