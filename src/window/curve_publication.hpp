#pragma once
#include "curve_coordinates.hpp"
#include "interpolation_settings.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../animation/negative_value_source.hpp"
#endif
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
class SharedHistory;
void CurveMappingChanged(MMDApp*, bool eligibilityChanged) noexcept;
}
namespace interpolation_ui {
// Both the bitmap and numeric parameters use this selection pass. A
// gesture can only read the revision that actually reached the bitmap.
class Publication {
    MMDApp& app_;
    std::uint64_t serial_;
    std::uint64_t settings_ = 0;
    HDC surface_;
    std::vector<std::uint64_t> selection_;
    bool ready_ = false;
public:
    Mapping plot;
#if !MMD_ORIGINAL_PROFILE
    negative_frames::ValueSource incoming;
#endif
    bool unsupportedSelection = false;
    bool firstInterval = false, lastInterval = false;
    double startValue = 0, endValue = 0;
    double outWeight = 0, inWeight = 0;
    explicit Publication(MMDApp&, HDC surface);
    bool Painting() const noexcept { return surface_ != nullptr; }
    ~Publication();
    Publication(const Publication&) = delete;
    Publication& operator=(const Publication&) = delete;
    void Select(std::uint32_t slot, std::uint32_t frame) {
        selection_.push_back((std::uint64_t(slot) << 32) | frame);
    }
    void Finish() noexcept { ready_ = true; }
};

const Mapping* Current(MMDApp*) noexcept;
#if !MMD_ORIGINAL_PROFILE
void PublishSelection(MMDApp&);
void LinkChanged(MMDApp&) noexcept;
const Mapping* CurrentSelection(MMDApp*) noexcept;
// A captured gesture must never silently move to a different journal.
class DraftSource {
    plugins::SharedHistory* history_ = nullptr;
    std::uint64_t binding_ = 0, epoch_ = 0, revision_ = 0, scene_ = 0;
public:
    bool Start(MMDApp&);
    bool Current(MMDApp&) const;
};
bool BeginRateDraft(MMDApp&, unsigned handle, POINT press, RECT plot);
bool MoveRateDraft(MMDApp&, POINT);
bool ReleaseRateDraft(MMDApp&, POINT);
void CancelRateDraft(MMDApp&) noexcept;
#endif
bool OffersInput(MMDApp*) noexcept;
void RefreshInterval(MMDApp*);
void Forget(MMDApp*) noexcept;
}
}
