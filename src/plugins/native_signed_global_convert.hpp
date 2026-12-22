#pragma once

#include "native_global_paste.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mikumikustudio::plugins {

// Pure converter for the non-negative half of a cross-zero global paste (HIS-01).
// Matches negative_frames.cpp's ApplyGlobal / GlobalValid layout exactly:
//   target == 2: Camera   [eye(3), target(3), distance, fov, perspective, parentModel, parentBone]
//   target == 3: Light    [direction(3), color(3)]
//   target == 4: Shadow   [mode, distance]
//   target == 5: Gravity  [acceleration, direction(3), noise, noiseEnabled]
//   target >= 1000 && < 1255: Accessory slot = target - 1000
//     [position(3), rotation(3), scale, opacity, visible, shadowEnabled, parentModel, parentBone]
namespace signed_global_detail {

inline bool IsFiniteFloat(double v) noexcept {
    return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max();
}

inline bool IsIntInRange(double v, double lo, double hi) noexcept {
    return std::isfinite(v) && v >= lo && v <= hi && std::trunc(v) == v;
}

} // namespace signed_global_detail

inline bool AppendSignedGlobalToPasteSource(
    int target,
    std::int32_t frame,
    const std::array<double, 16>& values,
    GlobalPasteSource& out) noexcept {
    if (frame < 0 || frame > frame_limits::maximum) return false;
    const auto uframe = static_cast<std::uint32_t>(frame);

    try {
        if (target == 2) {
            for (std::size_t i = 0; i < 11; ++i)
                if (!signed_global_detail::IsFiniteFloat(values[i])) return false;
            if (!signed_global_detail::IsIntInRange(values[8], 0.0, 1.0) ||
                !signed_global_detail::IsIntInRange(values[9], -1.0, 254.0) ||
                !signed_global_detail::IsIntInRange(values[10], -1.0, frame_limits::maximum) ||
                values[7] < 0.0 || values[7] > 180.0)
                return false;
            mdl::CameraClipboardRecord rec{};
            rec.frame = uframe;
            for (unsigned axis = 0; axis < 3; ++axis) {
                rec.eye[axis] = static_cast<float>(values[axis]);
                rec.target[axis] = static_cast<float>(values[3 + axis]);
            }
            rec.distance = static_cast<float>(values[6]);
            rec.fov = static_cast<std::int32_t>(std::lround(values[7]));
            rec.perspective = values[8] != 0.0 ? 1u : 0u;
            rec.parentModel = static_cast<std::int32_t>(values[9]);
            rec.parentBone = static_cast<std::int32_t>(values[10]);
            for (unsigned i = 0; i < 12; ++i) rec.interpolation[i] = 20u;
            for (unsigned i = 12; i < 24; ++i) rec.interpolation[i] = 107u;
            out.cameras.push_back(rec);
            return true;
        }
        if (target == 3) {
            for (std::size_t i = 0; i < 6; ++i)
                if (!signed_global_detail::IsFiniteFloat(values[i])) return false;
            mdl::LightClipboardRecord rec{};
            rec.frame = uframe;
            for (unsigned axis = 0; axis < 3; ++axis) {
                rec.direction[axis] = static_cast<float>(values[axis]);
                rec.color[axis] = static_cast<float>(values[3 + axis]);
            }
            out.lights.push_back(rec);
            return true;
        }
        if (target == 4) {
            if (!signed_global_detail::IsFiniteFloat(values[0]) ||
                !signed_global_detail::IsFiniteFloat(values[1]) ||
                !signed_global_detail::IsIntInRange(values[0], 0.0, 2.0))
                return false;
            mdl::ShadowClipboardRecord rec{};
            rec.frame = uframe;
            rec.mode = static_cast<std::uint8_t>(values[0]);
            rec.distance = static_cast<float>(values[1]);
            out.shadows.push_back(rec);
            return true;
        }
        if (target == 5) {
            for (std::size_t i = 0; i < 6; ++i)
                if (!signed_global_detail::IsFiniteFloat(values[i])) return false;
            if (!signed_global_detail::IsIntInRange(
                    values[4],
                    static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                    static_cast<double>(std::numeric_limits<std::int32_t>::max())) ||
                !signed_global_detail::IsIntInRange(values[5], 0.0, 1.0))
                return false;
            mdl::GravityClipboardRecord rec{};
            rec.frame = uframe;
            rec.acceleration = static_cast<float>(values[0]);
            for (unsigned axis = 0; axis < 3; ++axis)
                rec.direction[axis] = static_cast<float>(values[1 + axis]);
            rec.noise = static_cast<std::int32_t>(values[4]);
            rec.noiseEnabled = values[5] != 0.0 ? 1u : 0u;
            out.gravity.push_back(rec);
            return true;
        }
        if (target >= 1000 && target < 1255) {
            for (std::size_t i = 0; i < 12; ++i)
                if (!signed_global_detail::IsFiniteFloat(values[i])) return false;
            if (!signed_global_detail::IsIntInRange(values[8], 0.0, 1.0) ||
                !signed_global_detail::IsIntInRange(values[9], 0.0, 1.0) ||
                !signed_global_detail::IsIntInRange(values[10], -1.0, 254.0) ||
                !signed_global_detail::IsIntInRange(values[11], -1.0, frame_limits::maximum))
                return false;
            mdl::AccessoryClipboardKey rec{};
            rec.frameOffset = uframe;
            rec.slot = static_cast<std::uint8_t>(target - 1000);
            for (unsigned axis = 0; axis < 3; ++axis) {
                rec.position[axis] = static_cast<float>(values[axis]);
                rec.rotation[axis] = static_cast<float>(values[3 + axis]);
            }
            rec.scale = static_cast<float>(values[6]);
            rec.opacity = static_cast<float>(values[7]);
            rec.visible = values[8] != 0.0 ? 1u : 0u;
            rec.shadowEnabled = values[9] != 0.0 ? 1u : 0u;
            rec.parentModel = static_cast<std::int32_t>(values[10]);
            rec.parentBone = static_cast<std::int32_t>(values[11]);
            out.accessories.push_back(rec);
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

} // namespace mikumikustudio::plugins
