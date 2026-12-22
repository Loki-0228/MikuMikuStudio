#pragma once

#include "native_model_paste.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace mikumikustudio::plugins {

// Pure converter for the non-negative half of a cross-zero model paste (HIS-01).
// Matches negative_frames.cpp's Apply / Valid layout for bone and morph keys:
//   morph == false: [pos(3), rotQuat(4), scale3x3(9)]
//   morph == true:  [weight(1)]
// Display keys (-1, IK chains, external parent selectors) require a separate
// deep-payload snapshot and are intentionally not converted here.
namespace signed_model_detail {

inline bool IsFiniteFloat(double v) noexcept {
    return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max();
}

inline void CopyNameBounded(char* dst, std::size_t dstSize, std::string_view src) noexcept {
    std::memset(dst, 0, dstSize);
    const std::size_t n = (std::min)(dstSize, src.size());
    if (n > 0) std::memcpy(dst, src.data(), n);
}

inline void FillLinearBoneInterpolation(std::uint8_t (&interp)[16]) noexcept {
    // 4 channels x (x1, y1, x2, y2) with linear (20, 20, 107, 107).
    for (int ch = 0; ch < 4; ++ch) {
        interp[ch * 4 + 0] = 20u;
        interp[ch * 4 + 1] = 20u;
        interp[ch * 4 + 2] = 107u;
        interp[ch * 4 + 3] = 107u;
    }
}

} // namespace signed_model_detail

inline bool AppendSignedModelToPasteSource(
    bool morph,
    int targetIndex,
    std::string_view encodedName,
    std::int32_t frame,
    const std::array<double, 16>& values,
    ModelPasteSource& out) noexcept {
    if (frame < 0 || frame > frame_limits::maximum || targetIndex < 0) return false;
    const auto uframe = static_cast<std::uint32_t>(frame);

    try {
        if (morph) {
            if (!signed_model_detail::IsFiniteFloat(values[0])) return false;
            ModelMorphPasteRecord rec{};
            signed_model_detail::CopyNameBounded(rec.key.name, sizeof(rec.key.name), encodedName);
            rec.key.frame = uframe;
            rec.key.value = static_cast<float>(values[0]);
            rec.targetResolved = true;
            rec.targetIndex = targetIndex;
            out.morphs.push_back(rec);
            return true;
        }

        for (std::size_t i = 0; i < 16; ++i)
            if (!signed_model_detail::IsFiniteFloat(values[i])) return false;
        double norm = 0.0;
        for (std::size_t i = 3; i < 7; ++i) norm += values[i] * values[i];
        if (norm <= 1e-20) return false;

        bone_scale::Matrix scale{};
        for (std::size_t i = 0; i < 9; ++i) scale.v[i] = static_cast<float>(values[7 + i]);
        if (!bone_scale::Valid(scale)) return false;

        ModelBonePasteRecord rec{};
        signed_model_detail::CopyNameBounded(rec.key.name, sizeof(rec.key.name), encodedName);
        rec.key.frame = uframe;
        for (std::size_t i = 0; i < 3; ++i) rec.key.position[i] = static_cast<float>(values[i]);
        for (std::size_t i = 0; i < 4; ++i) rec.key.rotation[i] = static_cast<float>(values[3 + i]);
        signed_model_detail::FillLinearBoneInterpolation(rec.key.interpolation);
        rec.scale = scale;
        rec.scaleCurve = bone_scale::LinearCurve();
        rec.targetResolved = true;
        rec.targetIndex = targetIndex;
        out.bones.push_back(rec);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace mikumikustudio::plugins
