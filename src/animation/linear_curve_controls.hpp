#pragma once
#include "mikumikustudio/animation_curve.hpp"
#include <array>

namespace mikumikustudio::animation_curve {
// SetMmdControls marks diagonal handles as Linear while retaining both
// authored weights. Preserve the byte pair when it is exactly representable.
// A generic straight segment (e.g. weights of 1/3) keeps the native default.
inline std::array<double, 4> LinearControls(const Track& track, std::size_t end) {
    std::array<double, 4> bytes{};
    if (GetMmdControls(track, end, bytes) &&
        track.keys[end - 1].outWeight == bytes[0] / 127.0 &&
        (track.keys[end].inWeight == 1.0 - bytes[2] / 127.0 ||
         track.keys[end].inWeight == (127.0 - bytes[2]) / 127.0))
        return bytes;
    return {20, 20, 107, 107};
}
}
