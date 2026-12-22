#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/animation_curve_host.hpp"
namespace mikumikustudio::negative_frames { struct ValueSource; }
namespace mikumikustudio::plugins {
struct BoneCurveEdit;
struct DisplayCurveRow;
// Bound writes consume every outcome. They never return to the legacy writer.
bool WriteBoundGlobalCurves(MMDApp&, curve_host::Kind, int slot,
    const std::vector<curve_editor::Channel>&, std::wstring& error) noexcept;
bool WriteBoundMorphCurves(MMDApp&, unsigned modelSlot,
    const std::vector<animation_curve::NamedTrack>&, std::wstring& error) noexcept;
bool WriteBoundBoneCurves(MMDApp&, unsigned modelSlot,
    const std::vector<BoneCurveEdit>&, const std::vector<DisplayCurveRow>* displayRows,
    std::wstring& error) noexcept;
// The caller has released native capture and revalidated the displayed selection.
bool CommitSignedValue(MMDApp&, const negative_frames::ValueSource&,
                       const animation_curve::Track&, std::wstring& error) noexcept;
bool CommitRateHandle(MMDApp&, bool camera, unsigned modelSlot, unsigned channel, unsigned handle,
                      bool link, unsigned x, unsigned y, std::wstring& error) noexcept;
}
#endif
