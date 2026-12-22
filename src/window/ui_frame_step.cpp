#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/frame_limits.hpp"
// ===========================================================================
// Left frame-editor refresh and single-frame stepping helpers.
//   0x00430F20 / 0x004312E0  StepFrame(app, true/false) - one frame forward /
//                             back plus the full apply/refresh chain
//   0x00432FA0  RefreshAfterFrameApply - re-apply the current frame to every
//                             model/accessory track and refresh the panels
// (0x0040D070 is ported once, as PostLanguageSweep2 in ui_view_refresh.cpp;
//  the Sub40D070 twin that used to live here was that same function.)
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstdio>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "parameter_readout.hpp"
#include "mikumikustudio/panel_controls.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/native_history_commands.hpp"
#endif

namespace mikumikustudio {

void SnapshotPoseBeforeFrameChange(unsigned char* model, int frame);  // VA 0x004A0080, was Sub4A0080
void SyncModelEditControls(unsigned char* model);                     // VA 0x004A02C0, was Sub4A02C0
void RefreshSelfShadowPanel(MMDApp* app);
void ApplyGravityTrack(MMDApp* app);
void ApplyAccessoryTrack(MMDApp* app, int index);
void SyncAccessoryEditPanel(MMDApp* app);
void AviBgOverlayRefresh(MMDApp* app);
void WaveRestartAt(void* subsystem, double time);   // VA 0x004C3530, was Sub4C3530

namespace {

void SnapshotAndClearBoneEdits(MMDApp* app) {
    // x64 twins sub_7FF7CB4840E0 (0x430F20) / sub_7FF7CB484600 (0x4312E0)
    // sweep all 255 slots (count-down from 0xFF at 0x7FF7CB484121).
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        unsigned char* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        const mdl::ModelRecord& record = *mdl::Mdl(model);
        const std::int32_t count = record.boneCount;
        // A frame change discards unregistered edits, not the selected
        // bones. Clearing boneSelection left the old red label visible
        // while the drag code saw no selected roots to move.
        unsigned char* dirty = record.bonePhysicsState;
        int index = 0;
        while (index < count && dirty[index] == 0)
            ++index;
        if (index >= count)
            continue;
        SnapshotPoseBeforeFrameChange(model, app->state.currentFrame);
        for (index = 0; index < count; ++index)
            dirty[index] = 0;
    }
}

void SetFrameEditText(MMDApp* app) {
    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    const HWND edit = GetDlgItem(hwnd, panel::kCurrentFrameEdit);
    const LRESULT length = GetWindowTextLengthA(edit);
    SendMessageA(edit, EM_SETSEL, 0, length);
    char text[0x100];
    sprintf_s(text, sizeof(text), "%d",
              app->state.currentFrame);
    SendMessageA(edit, EM_REPLACESEL, 0, reinterpret_cast<LPARAM>(text));
}

void ApplyFrameToModels(MMDApp* app) {
    // x64 twins run the apply walk as v16 < 255 (0x7FF7CB48424B..290).
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        unsigned char* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        SeekModelFrame(model, app->state.currentFrame,
                  app->PlaybackPhysicsMode());
        if (slot == app->SelectedModelSlot())
            SyncModelEditControls(model);
    }
}

void RefreshFrameContext(MMDApp* app) {
    if(app->CurrentFrame()<0) {
        const auto frame=app->CurrentFrame();app->CurrentFrame()=0;RefreshFrameContext(app);app->CurrentFrame()=frame;
        negative_frames::EvaluateGlobals(app,frame);
        SyncCameraFovControls(app);
        SyncLightControls(app);
        SyncSelfShadowControls(app);
        negative_frames::RefreshControls(app);
        return;
    }
    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    if (app->state.optflag[0] != 0) {
        ReloadModels(app);
        RefreshLightPanel(app);
        RefreshSelfShadowPanel(app);
        ApplyGravityTrack(app);
        for (int slot = 0; slot < 0xFF; ++slot) {
            if (app->AccessorySlot(slot) != nullptr)
                ApplyAccessoryTrack(app, slot);
        }
        SyncAccessoryEditPanel(app);
        return;
    }

    if (app->state.followCameraEnabled != 0) {
        // Keep the eye: it holds the viewpoint, so resetting the offsets shifted
        // the view on every frame step. See the eye-ownership note in
        // src/app/timeline_advance.cpp.
        ReloadModels(app);
        RefreshLightPanel(app);
        RefreshSelfShadowPanel(app);
        ApplyGravityTrack(app);
        for (int slot = 0; slot < 0xFF; ++slot) {
            if (app->AccessorySlot(slot) != nullptr)
                ApplyAccessoryTrack(app, slot);
        }
        SyncAccessoryEditPanel(app);
        const std::int32_t selected = app->CameraParentModel();
        if (selected >= 0) {
            unsigned char* model = app->ModelSlot(selected);
            if (model != nullptr) {
                ModelApplyMorphs(model);
                SetPhysicsMode(model, 0, app->ModelSlots(),
                    app->NativePhysicsMode());
            }
        }
        // A frame seek already updates the tracked parent and the render path
        // resolves its current bone as the pivot. PostModelReload is a
        // one-time eye re-anchor used for mode/reference changes; applying it
        // here on every seek mutates the eye in model mode while camera mode
        // leaves it alone, so the two views drift apart.
        return;
    }

    RefreshLightPanel(app);
    RefreshSelfShadowPanel(app);
#if !MMD_ORIGINAL_PROFILE
    if (plugins::RefreshTimelineHistoryButtons(*app)) return;
#endif
    EnableWindow(GetDlgItem(hwnd, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(hwnd, panel::kRedoButton), FALSE);
}

void RefreshTimeline(MMDApp* app, bool forward) {
    const std::int64_t frame=app->CurrentFrame();
    const std::uint32_t visible = static_cast<std::uint32_t>(
        TimelineHalfPage(app));
    timeline_scroll::Set(*app, frame < 0
        ? static_cast<std::int32_t>((std::max)(std::int64_t(frame_limits::minimum), frame - visible))
        : frame <= visible ? 0 : static_cast<std::int32_t>(frame - visible));
    PanelPaint(app);

    if (app->WaveEnabled() != 0 && app->CurrentFrame()>=0) {
        TimelineDrawTicks(app->state.timelineStartFrame,
                          app->SidebarWidth());
        RECT rect = TimelineRulerDamage(app);
        InvalidateRect(static_cast<HWND>(app->Hwnd()), &rect, FALSE);
        if (app->state.wavPlaysOnFrameMove != 0) {
            const bool seek =
                app->AutomaticFrameAdvanceEnabled() == 0;
            app->AudioSeekReady() = 1;
            if (seek) {
                SetFrameNormalized(
                    app->FrameNormalization());
                const std::int32_t previous =
                    app->state.currentFrame - 1;
                double time = static_cast<double>(
                    static_cast<std::uint32_t>(previous)) / 30.0;
                if (time < 0.0)
                    time = 0.0;
                WaveRestartAt(app->Audio(), time / playback_timing::Speed(app->PlaybackTiming()));
            }
        }
    }

    if (forward) {
        // Tracking advances the existing world by one frame.
        app->state.physicsBodiesMoved = app->PlaybackPhysicsMode() == 3;
        if (app->state.aviBackgroundEnabled == 1)
            AviBgOverlayRefresh(app);
    } else {
        if (app->state.aviBackgroundEnabled == 1)
            AviBgOverlayRefresh(app);
        if (app->PlaybackPhysicsMode() == 3)
            app->PhysicsResetPending() = 1;
    }
}

}  // namespace

// Advance / move back one frame and run the full apply/refresh chain.  The
// original x86 pair 0x00430F20 (frame +1, command 419) / 0x004312E0
// (frame -1, command 418) differed only in the frame delta (and the 0-guard
// on the way back), so both are covered by this one parameterized step.
// was Sub430F20, VA 0x00430F20 / Sub4312E0, VA 0x004312E0 - the one-line
// forwarding wrappers this used to be reached through were removed; callers
// pass the direction flag directly.
void StepFrame(MMDApp* app, bool forward) {
    if(!app || (forward && app->CurrentFrame()>=frame_limits::maximum) || (!forward && app->CurrentFrame()<=frame_limits::minimum))return;
    app->CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearBoneEdits(app);
    std::int32_t& frame = app->state.currentFrame;
    if (forward)
        ++frame;
    else
        --frame;
    SetFrameEditText(app);
    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    RefreshTimeline(app, forward);
}

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
// The scrub cursor stays inside the visible ruler. Preserve its scroll
// revision, and snapshot unregistered edits against the frame being left.
void SeekVisibleTimelineFrame(MMDApp& app, int target) {
    app.CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearBoneEdits(&app);
    app.CurrentFrame() = target;
    ApplyFrameToModels(&app);
    RefreshFrameContext(&app);
    if (app.state.aviBackgroundEnabled == 1) AviBgOverlayRefresh(&app);
    app.PhysicsResetPending() = 1;
    PanelPaint(&app);
    char text[32]{};
    sprintf_s(text, sizeof(text), "%d", target);
    SetWindowTextA(GetDlgItem(app.MainWindow(), panel::kCurrentFrameEdit), text);
}
#endif

// was Sub432FA0, VA 0x00432FA0 - re-apply the current frame to every model
// and accessory track after a frame change / key registration and refresh
// the timeline, panels and physics-reset flag (the "frame-apply refresh
// chain" of the original command tails).
void RefreshAfterFrameApply(MMDApp* app) {
    if (app == nullptr)
        return;
    app->CameraAttachmentTransformSuppressed() = 0;
    SnapshotAndClearBoneEdits(app);

    const std::int64_t frame=app->CurrentFrame();
    const std::uint32_t visible = static_cast<std::uint32_t>(
        TimelineHalfPage(app));
    timeline_scroll::Set(*app, frame < 0
        ? static_cast<std::int32_t>((std::max)(std::int64_t(frame_limits::minimum), frame - visible))
        : frame <= visible ? 0 : static_cast<std::int32_t>(frame - visible));
    PanelPaint(app);
    if (app->WaveEnabled() != 0 && app->CurrentFrame()>=0) {
        TimelineDrawTicks(app->state.timelineStartFrame,
                          app->SidebarWidth());
        RECT rect = TimelineRulerDamage(app);
        InvalidateRect(static_cast<HWND>(app->Hwnd()), &rect, FALSE);
    }

    ApplyFrameToModels(app);
    RefreshFrameContext(app);
    if (app->state.aviBackgroundEnabled == 1)
        AviBgOverlayRefresh(app);
    app->PhysicsResetPending() = 1;
}

}  // namespace mikumikustudio
