#pragma once

#include "native_model_paste.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string_view>

namespace mikumikustudio::plugins {

// Pure converter for the non-negative display half of a cross-zero model paste
// (HIS-01). Negative display keys are split across three target encodings:
//   target == -1:             visibility   [visible (0 or 1)]
//   -999999 <= target <= -2:  IK chain     ikIndex = -2 - target, [enabled (0 or 1)]
//   target <= -1000000:       ext selector selIndex = -1000000 - target,
//                                          [linkedModel (-1..254), linkedBone (-1..max)]
// Each destination frame is materialized into one ModelDisplayPasteRecord.
namespace signed_display_detail {

inline bool IsIntInRange(double v, double lo, double hi) noexcept {
    return std::isfinite(v) && v >= lo && v <= hi && std::trunc(v) == v;
}

inline void CopyShortName(char (&dst)[20], std::string_view src) noexcept {
    std::fill_n(dst, 20, '\0');
    const std::size_t n = (std::min)(std::size_t(20), src.size());
    for (std::size_t i = 0; i < n; ++i) dst[i] = src[i];
}

inline ModelDisplayPasteRecord& FindOrCreateFrame(ModelPasteSource& out, std::uint32_t frame) {
    for (auto& rec : out.displays) {
        if (rec.frame == frame) return rec;
    }
    ModelDisplayPasteRecord rec{};
    rec.frame = frame;
    rec.visible = 1u;
    rec.ikTargetsResolved = true;
    out.displays.push_back(std::move(rec));
    return out.displays.back();
}

} // namespace signed_display_detail

inline bool AppendSignedDisplayToPasteSource(
    std::int32_t target,
    std::int32_t mappedBone,
    std::string_view boneName,
    std::int32_t frame,
    const std::array<double, 16>& values,
    ModelPasteSource& out) noexcept {
    if (frame < 0 || frame > frame_limits::maximum || target >= 0) return false;
    const auto uframe = static_cast<std::uint32_t>(frame);

    try {
        if (target == -1) {
            if (!signed_display_detail::IsIntInRange(values[0], 0.0, 1.0)) return false;
            auto& rec = signed_display_detail::FindOrCreateFrame(out, uframe);
            rec.visible = values[0] != 0.0 ? 1u : 0u;
            return true;
        }
        if (target <= -1000000) {
            if (!signed_display_detail::IsIntInRange(values[0], -1.0, 254.0) ||
                !signed_display_detail::IsIntInRange(values[1], -1.0, frame_limits::maximum))
                return false;
            auto& rec = signed_display_detail::FindOrCreateFrame(out, uframe);
            mdl::SelectorClipboardState sel{};
            signed_display_detail::CopyShortName(sel.boneName, boneName);
            sel.modelIndex = static_cast<std::int32_t>(values[0]);
            sel.boneIndex = static_cast<std::int32_t>(values[1]);
            rec.selectors.push_back(sel);
            return true;
        }
        // IK chain: -999999 <= target <= -2
        if (!signed_display_detail::IsIntInRange(values[0], 0.0, 1.0) || mappedBone < -1)
            return false;
        auto& rec = signed_display_detail::FindOrCreateFrame(out, uframe);
        mdl::IkClipboardState ik{};
        signed_display_detail::CopyShortName(ik.boneName, boneName);
        ik.enabled = values[0] != 0.0 ? 1u : 0u;
        rec.ik.push_back(ik);
        rec.ikTargets.push_back(mappedBone);
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace mikumikustudio::plugins
