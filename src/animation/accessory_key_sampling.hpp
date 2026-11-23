#pragma once

#include "mikumikustudio/accessory_layout.hpp"
#include "negative_key_sampling.hpp"

namespace mikumikustudio::accessory_key_sampling {
namespace signed_sampling = negative_frames::sampling;
using Values = signed_sampling::Values;
using SignedKey = negative_frames::detail::Key;

inline Values NativeValues(const mdl::AccessoryKey& key) noexcept {
    return {key.position[0], key.position[1], key.position[2],
        key.rotation[0], key.rotation[1], key.rotation[2], key.scale, key.opacity,
        double(key.visible), double(key.shadowEnabled), double(key.parentModel), double(key.parentBone)};
}

// The ordinary signed player holds the first negative key before its frame,
// then uses the destination's author for the open interval. The terminal
// interval targets the raw zero row. The caller handles an absent signed layer.
inline bool SampleSigned(const std::vector<SignedKey>& sortedNegative, const SignedKey& rawZero,
                         double frame, int floor, Values& out) noexcept {
    if (floor >= 0 || floor < frame_limits::minimum || !std::isfinite(frame) ||
        sortedNegative.empty() || rawZero.frame != 0) return false;
    constexpr auto family = signed_sampling::Family::Accessory;
    const double first = floor;
    const double at = std::clamp(frame, first, std::nextafter(first + 1.0, first));
    const auto next = std::upper_bound(sortedNegative.begin(), sortedNegative.end(), floor,
        [](int frame, const SignedKey& row) { return frame < row.frame; });
    const auto& lower = next == sortedNegative.begin() ? sortedNegative.front() : *(next - 1);
    signed_sampling::Result result{};
    const bool sampled = at <= lower.frame ? signed_sampling::Point(family, lower, result) :
        next == sortedNegative.end() ? signed_sampling::ZeroInterval(family, lower, rawZero, at, result) :
                                        signed_sampling::Interval(family, lower, *next, at, result);
    if (sampled) out = result.values;
    return sampled;
}

// Match the float stores of the normal positive playback path. Its optional
// fractional transform interpolation applies only to adjacent registrations.
inline bool SampleNative(const Values& left, const Values& right, int span, double elapsed,
                         bool interpolateAdjacentTransforms, Values& out) noexcept {
    if (span <= 0 || !std::isfinite(elapsed) || elapsed < 0 || elapsed >= span) return false;
    const float fraction = static_cast<float>(elapsed / span);
    auto sampled = left;
    const unsigned start = span == 1 && interpolateAdjacentTransforms ? 0 : 6;
    for (unsigned i = start; i < 8; ++i) {
        const auto from = float(left[i]), to = float(right[i]);
        sampled[i] = fraction * (to - from) + from;
    }
    if (!signed_sampling::detail::Finite(sampled)) return false;
    out = sampled;
    return true;
}

// The two discrete authoring lanes may change at different hidden keys.
// Enumerate their reachable pairs in time order. The capture owns deduplication
// and resource admission and may throw from the visitor before retaining a pair.
inline bool VisitAuthoredParents(const animation_curve::Track& models,
                                const animation_curve::Track& bones,
                                void* context, void (*visit)(void*, int model, int bone)) {
    if (!visit || !models.discrete || !bones.discrete || models.keys.empty() || bones.keys.empty()) return false;
    auto modelKey = models.keys.begin();
    auto boneKey = bones.keys.begin();
    double model = modelKey->value, bone = boneKey->value;
    const auto emit = [&] {
        if (!std::isfinite(model) || !std::isfinite(bone)) return false;
        constexpr auto family = signed_sampling::Family::Accessory;
        const auto modelSlot = int(signed_sampling::detail::GlobalBound(family, 10, model));
        const auto boneIndex = int(signed_sampling::detail::GlobalBound(family, 11, bone));
        if (modelSlot >= 0) visit(context, modelSlot, boneIndex);
        return true;
    };
    if (!emit()) return false;
    while (modelKey != models.keys.end() || boneKey != bones.keys.end()) {
        const int at = modelKey == models.keys.end() ? boneKey->frame : boneKey == bones.keys.end() ?
            modelKey->frame : (std::min)(modelKey->frame, boneKey->frame);
        if (modelKey != models.keys.end() && modelKey->frame == at) model = (modelKey++)->value;
        if (boneKey != bones.keys.end() && boneKey->frame == at) bone = (boneKey++)->value;
        if (!emit()) return false;
    }
    return true;
}
}
