#pragma once

#include "native_signed_paste.hpp"
#include <cstdint>
#include <set>
#include <tuple>
#include <vector>

namespace mikumikustudio::plugins {

enum class SignedPastePlanStatus : std::uint8_t {
    Ok = 0,
    Empty,
    InvalidOrigin,
    OutOfRange,
    DuplicateDestination,
    MixedSignUnsupported,
};

struct SignedPasteKeyIntent {
    std::int32_t track = 0;       // domain-specific track/target id
    bool isMorph = false;         // disambiguates bone vs morph id spaces
    std::int64_t sourceOffset = 0; // signed offset relative to batch anchor
    std::size_t sourceIndex = 0;  // index into caller's frozen clipboard snapshot
};

struct SignedPasteResolvedKey {
    std::int32_t track = 0;
    bool isMorph = false;
    std::int32_t destinationFrame = 0;
    std::size_t sourceIndex = 0;
};

struct SignedPastePartition {
    SignedPastePlanStatus status = SignedPastePlanStatus::Empty;
    std::int32_t pasteOrigin = 0;
    std::vector<SignedPasteResolvedKey> negative;    // destinationFrame < 0
    std::vector<SignedPasteResolvedKey> nonNegative; // destinationFrame >= 0
    bool touchesZero = false;

    bool IsCrossZero() const noexcept {
        return !negative.empty() && !nonNegative.empty();
    }
};

// Pure, allocation-contained planner for command 421/422 signed paste batches.
// Validates every destination before any side effect, rejects overflow and
// duplicate (track, isMorph, destinationFrame) destinations atomically, and
// cleanly partitions rows into negative (< 0) and non-negative (>= 0) halves
// so callers can prepare both halves inside one SharedHistory transaction.
inline SignedPastePartition PlanSignedPastePartition(
    std::int64_t pasteOrigin,
    const std::vector<SignedPasteKeyIntent>& intents,
    bool allowCrossZero) noexcept {
    SignedPastePartition out;
    if (intents.empty()) {
        out.status = SignedPastePlanStatus::Empty;
        return out;
    }
    if (pasteOrigin < frame_limits::minimum || pasteOrigin > frame_limits::maximum) {
        out.status = SignedPastePlanStatus::InvalidOrigin;
        return out;
    }
    out.pasteOrigin = static_cast<std::int32_t>(pasteOrigin);

    try {
        std::set<std::tuple<std::int32_t, bool, std::int32_t>> seen;
        out.negative.reserve(intents.size());
        out.nonNegative.reserve(intents.size());

        for (const auto& item : intents) {
            std::int32_t dest = 0;
            if (!ResolveSignedPasteFrame(pasteOrigin, item.sourceOffset, dest)) {
                out.negative.clear();
                out.nonNegative.clear();
                out.touchesZero = false;
                out.status = SignedPastePlanStatus::OutOfRange;
                return out;
            }
            if (!seen.emplace(item.track, item.isMorph, dest).second) {
                out.negative.clear();
                out.nonNegative.clear();
                out.touchesZero = false;
                out.status = SignedPastePlanStatus::DuplicateDestination;
                return out;
            }
            if (dest == 0) out.touchesZero = true;
            if (dest < 0) {
                out.negative.push_back({item.track, item.isMorph, dest, item.sourceIndex});
            } else {
                out.nonNegative.push_back({item.track, item.isMorph, dest, item.sourceIndex});
            }
        }

        if (!allowCrossZero && !out.negative.empty() && !out.nonNegative.empty()) {
            out.negative.clear();
            out.nonNegative.clear();
            out.touchesZero = false;
            out.status = SignedPastePlanStatus::MixedSignUnsupported;
            return out;
        }

        out.status = SignedPastePlanStatus::Ok;
        return out;
    } catch (...) {
        out.negative.clear();
        out.nonNegative.clear();
        out.touchesZero = false;
        out.status = SignedPastePlanStatus::OutOfRange;
        return out;
    }
}

} // namespace mikumikustudio::plugins
