#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
inline constexpr char kBoneMotionRangeHistoryLabel[] = "Plugin bone motion range";
inline constexpr char kModelMotionBakeHistoryLabel[] = "Bake model motion";
inline constexpr char kBoneMotionBatchHistoryLabel[] = "Plugin multi-model bone motion";
inline constexpr char kBonePoseBatchHistoryLabel[] = "Edit selected bones";
inline constexpr char kBonePoseHistoryLabel[] = "Edit bone pose";
inline constexpr char kProjectMeshCacheHistoryLabel[] = "Publish project mesh cache";
inline constexpr char kCameraMotionRangeHistoryLabel[] = "Plugin camera motion range";
inline constexpr char kEnvironmentMotionRangeHistoryLabel[] = "Plugin environment motion range";
inline constexpr char kAccessoryMotionRangeHistoryLabel[] = "Plugin accessory motion range";
inline constexpr char kAccessoryCurveHistoryLabel[] = "Plugin negative accessory curves";
inline constexpr char kAccessoryPositiveCurveHistoryLabel[] = "Plugin nonnegative accessory curves";
inline constexpr char kAccessoryTailCurveHistoryLabel[] = "Plugin accessory curves to frame zero";
inline constexpr char kCameraCurveHistoryLabel[] = "Edit negative camera curves";
inline constexpr char kPositiveCameraCurveHistoryLabel[] = "Edit nonnegative camera curves";
inline constexpr char kMorphMotionRangeHistoryLabel[] = "Plugin morph motion range";
inline constexpr char kModelKeyDeletionHistoryLabel[] = "Delete selected model keys";
inline constexpr char kGlobalKeyDeletionHistoryLabel[] = "Delete selected camera and accessory keys";
inline constexpr char kMoveModelTimelineHistoryLabel[] = "Move model timeline keys";
inline constexpr char kMoveGlobalTimelineHistoryLabel[] = "Move camera and accessory timeline keys";
inline constexpr char kInsertModelFrameLineHistoryLabel[] = "Insert model timeline frame";
inline constexpr char kDeleteModelFrameLineHistoryLabel[] = "Delete model timeline frame";
inline constexpr char kInsertGlobalFrameLineHistoryLabel[] = "Insert camera and light timeline frame";
inline constexpr char kDeleteGlobalFrameLineHistoryLabel[] = "Delete camera and light timeline frame";
inline constexpr char kMorphRegistrationHistoryLabel[] = "Register morph key";
inline constexpr char kAllMorphRegistrationHistoryLabel[] = "Register all morph keys";
inline constexpr char kVsqMorphImportHistoryLabel[] = "Import VSQ lip sync";
inline constexpr char kForcePasteBoneHistoryLabel[] = "Force paste bone keys";
inline constexpr char kForcePasteMorphHistoryLabel[] = "Force paste morph keys";
inline constexpr char kForcePasteAccessoryHistoryLabel[] = "Force paste accessory keys";
// modelSlot == -1 selects the camera/accessory timeline.
MmsResult GuardOrdinaryTimelineChange(MMDApp&, SharedHistory&, int modelSlot,
    std::shared_ptr<HistoryChange>&) noexcept;
void DiscardOrdinaryTimelineRedo(MMDApp&, int modelSlot) noexcept;
void RefreshBoundPoseReadout(MMDApp&) noexcept;
bool RefreshTimelineHistoryButtons(MMDApp&) noexcept;
void RefreshTimelineKeyUi(MMDApp&);
// Only after a successful, nonempty edit and after its token has been released.
// Publishes exactly the frozen effects of that publication: project scalars for
// ProjectData, pose/scene readouts for SceneReadout, and a drawing-only viewport
// request for Viewport. Physics invalidation stays independent of the mask. A
// failed UI write can only queue a retry at the normal message boundary; it can
// never fail the history publication that already committed.
void PublishBoundHistoryEffects(MMDApp&, SharedHistory&, HistoryEffects, bool physicsReset = false) noexcept;
// Full-mask compatibility wrapper for every native command that predates the
// effect masks. It keeps the original all-readouts publication behavior.
void PublishBoundPoseEdit(MMDApp&, SharedHistory&, bool physicsReset = false) noexcept;
// Internal migration binding only. True means the route is owned, including
// empty/busy/failed history: callers must not fall through to the legacy ring.
// Playback and recording cannot execute this route. Common history is chosen
// before the selected model or camera-mode gate.
bool TryBoundHistoryCommand(MMDApp*, bool redo) noexcept;
bool TryOrdinaryLegacySceneHistory(MMDApp*, bool redo) noexcept;
}
#endif
