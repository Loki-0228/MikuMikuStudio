#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <Windows.h>
#include <commctrl.h>
#include <memory>
#include <array>
#include <mms/plugin.h>
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
class HistoryChange;
class SharedHistory;
// Internal modal session. The app outlives the session; no journal reservation
// or scene resource ownership is held while a dialog pumps messages.
class CameraNumericEdit {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    CameraNumericEdit();
    ~CameraNumericEdit();
    MmsResult Begin(MMDApp&, SharedHistory&) noexcept;
    std::array<float, 7> Values() const noexcept;
    // Consumes the session, including rejection and no-op.
    MmsResult Apply(const std::array<float, 7>&) noexcept;
};
// Owned camera-pose delta, separate from camera keys and curve authoring.
// A successful no-op leaves out empty. The app outlives the record/history.
MmsResult PlanCameraRotationReset(MMDApp&, std::shared_ptr<HistoryChange>& out) noexcept;
bool TryResetBoundCameraRotation(MMDApp*) noexcept;
bool TryResetCamera(MMDApp*) noexcept;
// Fields 0..2 position, 3..5 rotation, 6 distance. Main/floating panels share
// this authoring route; true also consumes rejection and no-op while bound.
bool TryResetBoundCameraField(MMDApp*, unsigned field, bool activateCameraTrack = true) noexcept;
// Authored units: position, radians, signed camera distance. Reports committed
// changes separately from no-op; notifications cannot turn a commit into failure.
MmsResult ApplyBoundCameraField(MMDApp&, unsigned field, float value, bool& changed,
    bool activateCameraTrack = true) noexcept;
MmsResult PlanCameraPose(MMDApp&, const std::array<float, 7>& values, unsigned fieldMask,
    std::shared_ptr<HistoryChange>& out) noexcept;
// Project coordinate-axis/grid visibility; all menu/main/floating entries share it.
// Fields: 0=groundGridEnabled, 1=groundShadowEnabled,
//         2=projectedShadowBlendEnabled, 3=blackBackgroundEnabled.
MmsResult PlanProjectDisplayFlag(MMDApp&, unsigned field, bool enabled, std::shared_ptr<HistoryChange>& out) noexcept;
MmsResult ApplyBoundGridDisplay(MMDApp&, bool enabled, bool& changed) noexcept;
bool TryToggleBoundGridDisplay(MMDApp*) noexcept;
// Projected shadow flags: visibility 0, alpha blending 1. Independent deltas.
MmsResult ApplyBoundProjectedShadowFlag(MMDApp&, unsigned field, bool enabled, bool& changed) noexcept;
bool TryToggleBoundProjectedShadowFlag(MMDApp*, unsigned field) noexcept;
// Project background black/white display. Menu 282 and the eligible B-key
// snapshot share this adjustment; a bound rejection is consumed as well.
MmsResult ApplyBoundBlackBackground(MMDApp&, bool enabled, bool& changed) noexcept;
bool TryToggleBoundBlackBackground(MMDApp*) noexcept;
// Projected shadow ambient RGBA is one authored scalar edit with four mirrors.
// Only the owning modeless dialog may use its own slider's mouse capture.
MmsResult ApplyBoundProjectedShadowAmbient(MMDApp&, float value, bool& changed, HWND dialog = nullptr) noexcept;
bool TryCommitBoundProjectedShadowText(MMDApp*, HWND edit) noexcept;
bool TryCommitBoundProjectedShadowSlider(MMDApp*, HWND dialog, UINT scrollCode = TB_ENDTRACK) noexcept;
// Fields 0..2 color (authored float), 3..5 direction. CPU mirror publication
// is atomic; device and readout updates happen only after journal publication.
MmsResult ApplyBoundLightField(MMDApp&, unsigned field, float value, bool& changed) noexcept;
MmsResult PlanLightDirection(MMDApp&, const std::array<float, 3>& direction, unsigned componentMask,
    std::shared_ptr<HistoryChange>& out) noexcept;
// Main light trackbars 455..460; only the source control may own capture.
bool TryCommitBoundLightSlider(MMDApp*, HWND slider, UINT scrollCode = TB_ENDTRACK) noexcept;
// Accessory fields: position 0..2, radians 3..5, scale 6, opacity 7.
MmsResult ApplyBoundAccessoryField(MMDApp&, unsigned slot, unsigned field, float value, bool& changed) noexcept;
// Accessory flags: visibility 0, additive blend 1, projected shadow 2.
MmsResult ApplyBoundAccessoryFlag(MMDApp&, unsigned slot, unsigned field, bool enabled, bool& changed) noexcept;
bool TryToggleBoundAccessoryFlag(MMDApp*, unsigned field) noexcept;
// Self-shadow distance is authored float; mode is 0 (off), 1 or 2.
MmsResult ApplyBoundShadowDistance(MMDApp&, float value, bool& changed) noexcept;
MmsResult PlanSelfShadowDistance(MMDApp&, float distance, std::shared_ptr<HistoryChange>& out) noexcept;
MmsResult PlanSelfShadowMode(MMDApp&, std::int32_t mode, std::shared_ptr<HistoryChange>& out) noexcept;
bool TrySetBoundShadowMode(MMDApp*, int mode) noexcept;
// Live range slider 560; permits only this control to own mouse capture.
bool TryCommitBoundShadowSlider(MMDApp*, HWND slider, UINT scrollCode = TB_ENDTRACK) noexcept;
MmsResult ApplyBoundCameraFov(MMDApp&, float value, bool& changed) noexcept;
MmsResult PlanCameraFov(MMDApp&, float fov, std::shared_ptr<HistoryChange>& out) noexcept;
// Main viewport FOV trackbar 447; only its own capture permits live edits.
bool TryCommitBoundCameraFovSlider(MMDApp*, HWND slider, UINT scrollCode = TB_ENDTRACK) noexcept;
// true selects orthographic; false selects perspective (legacy byte is inverted).
MmsResult ApplyBoundCameraProjection(MMDApp&, bool orthographic, bool& changed) noexcept;
MmsResult PlanCameraProjection(MMDApp&, bool orthographic, std::shared_ptr<HistoryChange>& out) noexcept;
bool TryToggleBoundCameraPerspective(MMDApp*) noexcept;
// True consumes the bound command, including busy/invalid/no-op outcomes.
// These read controls before planning and never enter a legacy registrar.
bool TryRegisterBoundCamera(MMDApp*, HWND) noexcept;
bool TryRegisterBoundLight(MMDApp*, HWND) noexcept;
bool TryRegisterBoundShadow(MMDApp*, HWND) noexcept;
bool TryRegisterBoundAccessory(MMDApp*, HWND) noexcept;
// Echo current global values after history publication without evaluating keys.
void RefreshBoundLightReadout(MMDApp&) noexcept;
void RefreshBoundGlobalReadout(MMDApp&) noexcept;
}
#endif
