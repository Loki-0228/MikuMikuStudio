#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include <array>
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::curve_host { enum class Kind; }
namespace mikumikustudio::negative_frames::authoring { class Curves; }
namespace mikumikustudio::plugins {
struct BoneMotionRangeTrack;
struct CameraMotionRangeKey {
    int frame;
    std::array<double,11> values;
    bool nativeControls;
    std::array<std::uint8_t,24> controls;
};
MmsResult PlanSignedCameraMotionRange(MMDApp&,SharedHistory&,int first,int last,
    const std::vector<CameraMotionRangeKey>&,std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanNegativeCameraPoseRegistration(MMDApp&, SharedHistory&, const std::array<double,11>&,
    std::uint32_t fields, std::shared_ptr<HistoryChange>&) noexcept;
struct LegacyCameraKeySlot {
    std::uint32_t slot;
    mdl::CameraKey target;
};
MmsResult PlanLegacyCameraSlots(MMDApp&, SharedHistory&, const std::vector<LegacyCameraKeySlot>&,
    std::shared_ptr<HistoryChange>&) noexcept;
struct EnvironmentMotionRangeKey {
    int frame;
    std::array<double,6> values;
};
MmsResult PlanSignedEnvironmentMotionRange(MMDApp&,SharedHistory&,curve_host::Kind,int first,int last,
    const std::vector<EnvironmentMotionRangeKey>&,std::shared_ptr<HistoryChange>&) noexcept;
struct AccessoryMotionRangeKey;
MmsResult PlanSignedAccessoryMotionRange(MMDApp&,SharedHistory&,unsigned slot,int first,int last,
    const std::vector<AccessoryMotionRangeKey>&,std::shared_ptr<HistoryChange>&) noexcept;
struct NegativeEnvironmentAuthorEdit {
    int frame;
    std::array<double,6> values;
    unsigned mode;
    std::shared_ptr<const negative_frames::authoring::Curves> curves;
};
struct NegativeAccessoryAuthorEdit {
    int frame;
    std::array<double,12> values;
    unsigned mode;
    std::shared_ptr<const negative_frames::authoring::Curves> curves;
};
MmsResult PlanSignedAccessoryAuthorEdit(MMDApp&,SharedHistory&,unsigned slot,
    const std::vector<NegativeAccessoryAuthorEdit>&,std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedEnvironmentAuthorEdit(MMDApp&,SharedHistory&,curve_host::Kind,
    const std::vector<NegativeEnvironmentAuthorEdit>&,std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedAccessoryTailEdit(MMDApp&,SharedHistory&,unsigned slot,int first,unsigned mode,
    std::shared_ptr<const negative_frames::authoring::Curves>,std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedEnvironmentTailEdit(MMDApp&,SharedHistory&,curve_host::Kind,int first,unsigned mode,
    std::shared_ptr<const negative_frames::authoring::Curves>,std::shared_ptr<HistoryChange>&) noexcept;
struct NegativeCameraAuthorEdit {
    int frame;
    std::array<double,11> values;
    std::shared_ptr<const negative_frames::authoring::Curves> curves;
};
MmsResult PlanSignedCameraAuthorEdit(MMDApp&,SharedHistory&,
    const std::vector<NegativeCameraAuthorEdit>&,std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedBoneMotionRange(MMDApp&,SharedHistory&,unsigned slot,int first,int last,
    const std::vector<BoneMotionRangeTrack>&,std::shared_ptr<HistoryChange>&) noexcept;
// One native journal participant for the active timeline's signed selection.
// Source and direction targets remain detached until the journal commits it.
// The caller uses the bound history or the ordinary scene journal.
// A null result is a true no-op.
// Same transaction/budget/lifecycle contract for exact-offset movement. Both
// storage halves move together and final negative poses consume target zero
// baselines. Cross-zero storage conversion is not admitted by this planner.
MmsResult PlanSignedKeyMove(MMDApp&,SharedHistory&,int offset,
    std::shared_ptr<HistoryChange>&) noexcept;
// Only the active bound mouse session can admit its own capture. All normal
// commands retain their existing exclusion while a drag is active.
MmsResult PlanSignedGestureKeyMove(MMDApp&,SharedHistory&,int offset,
    std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedKeyDeletion(MMDApp&,SharedHistory&,bool automaticInterpolation,
    bool selectedAtCurrentFrame,std::shared_ptr<HistoryChange>&) noexcept;
}
#endif
