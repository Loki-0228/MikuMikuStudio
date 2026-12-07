#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
inline constexpr NativeHistoryAction kBoneMotionRangeHistoryLabel{"Plugin bone motion range", HistoryKind::Model};
inline constexpr NativeHistoryAction kModelMotionBakeHistoryLabel{"Bake model motion", HistoryKind::Model};
inline constexpr NativeHistoryAction kBoneMotionBatchHistoryLabel{"Plugin multi-model bone motion", HistoryKind::Scene};
inline constexpr NativeHistoryAction kBonePoseBatchHistoryLabel{"Edit selected bones", HistoryKind::Model};
inline constexpr NativeHistoryAction kBonePoseHistoryLabel{"Edit bone pose", HistoryKind::Model};
inline constexpr NativeHistoryAction kProjectMeshCacheHistoryLabel{"Publish project mesh cache", HistoryKind::Scene};
inline constexpr NativeHistoryAction kCameraMotionRangeHistoryLabel{"Plugin camera motion range", HistoryKind::Global};
inline constexpr NativeHistoryAction kEnvironmentMotionRangeHistoryLabel{"Plugin environment motion range", HistoryKind::Environment};
inline constexpr NativeHistoryAction kAccessoryMotionRangeHistoryLabel{"Plugin accessory motion range", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryCurveHistoryLabel{"Plugin negative accessory curves", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryPositiveCurveHistoryLabel{"Plugin nonnegative accessory curves", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryTailCurveHistoryLabel{"Plugin accessory curves to frame zero", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraCurveHistoryLabel{"Edit negative camera curves", HistoryKind::Global};
inline constexpr NativeHistoryAction kPositiveCameraCurveHistoryLabel{"Edit nonnegative camera curves", HistoryKind::Global};
inline constexpr NativeHistoryAction kMorphMotionRangeHistoryLabel{"Plugin morph motion range", HistoryKind::Model};
inline constexpr NativeHistoryAction kModelKeyDeletionHistoryLabel{"Delete selected model keys", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kGlobalKeyDeletionHistoryLabel{"Delete selected camera and accessory keys", HistoryKind::GlobalKeys};
inline constexpr NativeHistoryAction kMoveModelTimelineHistoryLabel{"Move model timeline keys", HistoryKind::Model};
inline constexpr NativeHistoryAction kMoveGlobalTimelineHistoryLabel{"Move camera and accessory timeline keys", HistoryKind::Global};
inline constexpr NativeHistoryAction kInsertModelFrameLineHistoryLabel{"Insert model timeline frame", HistoryKind::ModelFrameLine};
inline constexpr NativeHistoryAction kDeleteModelFrameLineHistoryLabel{"Delete model timeline frame", HistoryKind::ModelFrameLine};
inline constexpr NativeHistoryAction kInsertGlobalFrameLineHistoryLabel{"Insert camera and light timeline frame", HistoryKind::GlobalFrameLine};
inline constexpr NativeHistoryAction kDeleteGlobalFrameLineHistoryLabel{"Delete camera and light timeline frame", HistoryKind::GlobalFrameLine};
inline constexpr NativeHistoryAction kMorphRegistrationHistoryLabel{"Register morph key", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kAllMorphRegistrationHistoryLabel{"Register all morph keys", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kVsqMorphImportHistoryLabel{"Import VSQ lip sync", HistoryKind::Model};
inline constexpr NativeHistoryAction kForcePasteBoneHistoryLabel{"Force paste bone keys", HistoryKind::Model};
inline constexpr NativeHistoryAction kForcePasteMorphHistoryLabel{"Force paste morph keys", HistoryKind::Model};
inline constexpr NativeHistoryAction kForcePasteAccessoryHistoryLabel{"Force paste accessory keys", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraResetHistoryLabel{"Reset camera", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraRotationResetHistoryLabel{"Reset camera rotation", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraPoseFieldHistoryLabel{"Edit camera pose component", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraProjectionHistoryLabel{"Change camera projection", HistoryKind::Global};
inline constexpr NativeHistoryAction kCameraFovHistoryLabel{"Edit camera field of view", HistoryKind::Global};
inline constexpr NativeHistoryAction kShadowModeHistoryLabel{"Edit self-shadow mode", HistoryKind::Global};
inline constexpr NativeHistoryAction kShadowDistanceHistoryLabel{"Edit self-shadow distance", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryFieldHistoryLabel{"Edit accessory field", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryVisibilityHistoryLabel{"Accessory visibility", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryAdditiveHistoryLabel{"Accessory additive blend", HistoryKind::Global};
inline constexpr NativeHistoryAction kAccessoryShadowHistoryLabel{"Accessory shadow", HistoryKind::Global};
inline constexpr NativeHistoryAction kLightPoseFieldHistoryLabel{"Edit light pose component", HistoryKind::Environment};
inline constexpr NativeHistoryAction kGridDisplayHistoryLabel{"Coordinate axis display", HistoryKind::Scene};
inline constexpr NativeHistoryAction kProjectedShadowHistoryLabel{"Projected ground shadow", HistoryKind::Scene};
inline constexpr NativeHistoryAction kTransparentShadowHistoryLabel{"Transparent ground shadow", HistoryKind::Scene};
inline constexpr NativeHistoryAction kBlackBackgroundHistoryLabel{"Black background", HistoryKind::Scene};
inline constexpr NativeHistoryAction kProjectedShadowAmbientHistoryLabel{"Projected shadow ambient", HistoryKind::Scene};
inline constexpr NativeHistoryAction kMorphWeightHistoryLabel{"Edit morph weight", HistoryKind::Model};
inline constexpr NativeHistoryAction kMorphResetHistoryLabel{"Reset all morph weights", HistoryKind::Model};
inline constexpr NativeHistoryAction kCameraFollowHistoryLabel{"Follow camera", HistoryKind::Global};
inline constexpr NativeHistoryAction kPhysicsModeHistoryLabel{"Physics playback mode", HistoryKind::Scene};
inline constexpr NativeHistoryAction kModelOutlineColorHistoryLabel{"Model outline color", HistoryKind::Scene};
inline constexpr NativeHistoryAction kPhysicsKeyToggleHistoryLabel{"Change physics key markers", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kCameraMultiplyHistoryLabel{"Multiply camera keyframes", HistoryKind::GlobalKeys};
inline constexpr NativeHistoryAction kAudioImportHistoryLabel{"Import audio", HistoryKind::Scene};
inline constexpr NativeHistoryAction kAudioRemoveHistoryLabel{"Remove audio", HistoryKind::Scene};
inline constexpr NativeHistoryAction kFloorHistoryLabel{"Floor collision", HistoryKind::Scene};
inline constexpr NativeHistoryAction kModelNamesHistoryLabel{"Model English names", HistoryKind::Scene};
inline constexpr NativeHistoryAction kModelToonHistoryLabel{"Model Toon filenames", HistoryKind::Scene};
inline constexpr NativeHistoryAction kTextureReloadHistoryLabel{"Reload textures", HistoryKind::Scene};
inline constexpr NativeHistoryAction kCenterOffsetHistoryLabel{"Offset model root keys", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kModelPhysicsHistoryLabel{"Model physics resources", HistoryKind::Scene};
inline constexpr NativeHistoryAction kMorphCategoryHistoryLabel{"Purge morph category frames", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kRandomBlinkHistoryLabel{"Randomly register blinking", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kShiftLipHistoryLabel{"Shift lip keyframes", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kPictureImportHistoryLabel{"Import background picture", HistoryKind::Scene};
inline constexpr NativeHistoryAction kPictureRemoveHistoryLabel{"Remove background picture", HistoryKind::Scene};
inline constexpr NativeHistoryAction kPictureVisibilityHistoryLabel{"Background picture visibility", HistoryKind::Scene};
inline constexpr NativeHistoryAction kPictureDragHistoryLabel{"Drag background picture", HistoryKind::Scene};
inline constexpr NativeHistoryAction kGlobalCurveWriteHistoryLabel{"Edit animation curves", HistoryKind::GlobalKeys};
inline constexpr NativeHistoryAction kMorphCurveWriteHistoryLabel{"Edit morph curves", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kBoneCurveWriteHistoryLabel{"Edit bone curves", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kModelVmdImportHistoryLabel{"Import VMD motion", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kGlobalVmdImportHistoryLabel{"Import VMD motion", HistoryKind::GlobalKeys};
inline constexpr NativeHistoryAction kAccessoryHudHistoryLabel{"Drag accessory HUD axis", HistoryKind::Global};
inline constexpr NativeHistoryAction kViewportDragCameraHistoryLabel{"Drag camera", HistoryKind::Global};
inline constexpr NativeHistoryAction kViewportDragModelHistoryLabel{"Drag model view", HistoryKind::Model};
inline constexpr NativeHistoryAction kViewportWheelCameraHistoryLabel{"Wheel camera", HistoryKind::Global};
inline constexpr NativeHistoryAction kViewportWheelModelHistoryLabel{"Wheel model view", HistoryKind::Model};
inline constexpr NativeHistoryAction kViewportPresetCameraHistoryLabel{"Preset view", HistoryKind::Global};
inline constexpr NativeHistoryAction kViewportPresetModelHistoryLabel{"Preset view", HistoryKind::Model};
inline constexpr NativeHistoryAction kBoneRegisterHistoryLabel{"Register bone keys", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kModelDrawOrderHistoryLabel{"Model draw order", HistoryKind::Scene};
inline constexpr NativeHistoryAction kModelCalcOrderHistoryLabel{"Model calculation order", HistoryKind::Scene};
inline constexpr NativeHistoryAction kModelOutlineThicknessHistoryLabel{"Model outline thickness", HistoryKind::Scene};
inline constexpr NativeHistoryAction kBoneMultiplyHistoryLabel{"Multiply bone keyframes", HistoryKind::ModelKeys};
inline constexpr NativeHistoryAction kMorphMultiplyHistoryLabel{"Multiply morph keyframes", HistoryKind::ModelKeys};
MmsResult CheckOrdinarySharedTraversal(MMDApp&, const SharedHistory&, bool redo) noexcept;
MmsResult ReserveOrdinaryPluginHistory(MMDApp&, SharedHistory&, std::shared_ptr<const EditRecord>,
    std::unique_ptr<EditPublication>&) noexcept;
// modelSlot == -1 selects the camera/accessory timeline.
MmsResult GuardOrdinaryTimelineChange(MMDApp&, SharedHistory&, int modelSlot,
    std::shared_ptr<HistoryChange>&, void* allowedCapture = nullptr) noexcept;
void DiscardOrdinaryTimelineRedo(MMDApp&, int modelSlot) noexcept;
void RefreshBoundPoseReadout(MMDApp&) noexcept;
bool SetHistoryButtons(MMDApp&, const SharedHistory&) noexcept;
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
