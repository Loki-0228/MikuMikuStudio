#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <mms/plugin.h>
#include <array>
#include <cstdint>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins { class HistoryChange; }
namespace negative_frames {
using RateControl = std::array<std::uint8_t, 4>;
struct RateKey {
    std::uint32_t bone;
    std::int32_t frame;
    std::array<RateControl, 6> lanes;
};
// Host UI thread. Null model means camera. A failed visit invalidates the
// whole result. Never represent a missing or overridden curve as linear.
bool VisitSelectedRates(const MMDApp&, const unsigned char* model, void*,
                        void (*)(void*, const RateKey&), std::uint8_t* blockedLinks = nullptr);

// The caller validates the mask, handle and per-channel values. Use
// UINT32_MAX for camera. One history change owns both signs or neither.
MmsResult JoinRateEdit(MMDApp&, unsigned slot, unsigned channels, unsigned handle,
                       bool link, const RateControl*, std::shared_ptr<plugins::HistoryChange>&) noexcept;
}
}
#endif
