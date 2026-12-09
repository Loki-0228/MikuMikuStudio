#pragma once

#include <mms/dx12_viewport.h>
#include <cmath>

namespace mikumikustudio::dx12_detail {

// Shared by the live frame query and its numerical contract test. The optional
// world value has already been sampled by the host; this helper has no side effects.
inline bool FillFrameGravityData(const float* direction, float magnitude, int noise,
    bool noiseEnabled, const float* worldGravity, MmsDx12FrameGravityDataV1& out) noexcept {
    if (!direction || !std::isfinite(magnitude)) return false;
    double lengthSquared = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(direction[axis]) || (worldGravity && !std::isfinite(worldGravity[axis])))
            return false;
        lengthSquared += double(direction[axis]) * direction[axis];
    }
    MmsDx12FrameGravityDataV1 value{};
    value.h = {sizeof(value), 1, 0};
    value.flags = MMS_DX12_FRAME_GRAVITY_SETTINGS;
    value.noiseEnabled = noiseEnabled ? 1u : 0u;
    value.magnitude = magnitude;
    value.noise = noise;
    const double scale = lengthSquared > 0 ? double(magnitude) * 10.0 / std::sqrt(lengthSquared) : 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        value.direction[axis] = direction[axis];
        value.gravity[axis] = worldGravity ? worldGravity[axis] :
            float(lengthSquared > 0 ? double(direction[axis]) * scale : (axis == 1 ? double(magnitude) * 10.0 : 0.0));
        if (!std::isfinite(value.gravity[axis])) return false;
    }
    if (worldGravity) value.flags |= MMS_DX12_FRAME_GRAVITY_WORLD;
    out = value;
    return true;
}

} // namespace mikumikustudio::dx12_detail
