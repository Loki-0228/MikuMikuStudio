#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
#include <cstddef>
#include <optional>
#include "mikumikustudio/bone_curve.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
struct NativeBoneCurveControls {
    int frame=0;
    std::array<bone_scale::Curve,5> controls{};
    int targetFrame=-1; // -1 retains the frame in the source row.
};
struct BoneCurveEdit {
    unsigned bone=0;
    bool freeCurves=false;
    bone_curve::Tracks tracks;
    // Native mode supplies every existing native row in its original order.
    // Frame-zero handles remain untouched, matching the original editor.
    std::vector<NativeBoneCurveControls> nativeControls;
    std::optional<bool> quaternionInterpolation; // Mode-only edit when set.
    // Native insertion carries the unchanged source rows. The transaction
    // samples the pose and creates both halves of the split in private storage.
    std::optional<int> insertFrame;
};
// Split the five incoming MMD timing curves at a normalized frame fraction.
// The editor preview and the committed native key use the same byte rounding.
bool SplitNativeBoneControls(const std::array<bone_scale::Curve,5>& source, double fraction,
    std::array<bone_scale::Curve,5>& left, std::array<bone_scale::Curve,5>& right) noexcept;
struct DisplayCurveRow {
    int frame=0;
    std::uint8_t visible=1;
    std::vector<std::uint8_t> ik;
};
using DisplayCurveRows=std::vector<DisplayCurveRow>;
// One detached multi-bone/display edit. A null display input leaves that family
// unowned. Display values retain all existing native frames and parent data.
// A successful null result is a no-op and must not clear shared redo history.
// Clean affected bones are evaluated locally at the current playhead. A dirty
// bone, including the edited bone itself, keeps its unregistered live pose;
// seeking later evaluates the new track through the normal frame path.
// Display-only visibility/IK writes leave authored bone poses intact. The
// normal viewport draw consumes IK enabled flags and rebuilds solver output.
MmsResult PlanBoneCurveWrite(MMDApp&,unsigned modelSlot,
    const std::vector<BoneCurveEdit>&,const DisplayCurveRows*,
    std::shared_ptr<HistoryChange>&) noexcept;
// Edit one incoming interval of an existing free axis, using the frozen
// sampling source as the baseline. Never changes the registered frame set.
MmsResult PlanBoneCurveHandle(MMDApp&, unsigned modelSlot, unsigned bone,
    const bone_curve::Tracks& frozen, bool quaternion, unsigned axis, std::size_t end,
    const animation_curve::Key& first, const animation_curve::Key& last,
    std::shared_ptr<HistoryChange>& out) noexcept;
}
#endif
