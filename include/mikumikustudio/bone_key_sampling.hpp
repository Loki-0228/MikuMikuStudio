#pragma once
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/motion_math.hpp"

namespace mikumikustudio::bone_key_sampling {
// Shared native direct-seek math. Preserve operation order for VMD parity.
inline float Ease(const mdl::BoneKey& key, unsigned channel, float time) {
    // CurveTime is the same architecture-specific byte Bezier as BoneEase,
    // and accepts the private target bytes without borrowing a live model.
    return bone_scale::CurveTime({key.interpolation[channel], key.interpolation[channel + 4],
        key.interpolation[channel + 8], key.interpolation[channel + 12]}, time);
}
using motion_math::SeekSlerp;
}
