#include "native_key_commands.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_bone_registration.hpp"
#include "native_camera_interpolation.hpp"
#include "native_model_keys.hpp"
#include "native_morph_keys.hpp"
#include "native_display_keys.hpp"
#include "native_global_key_delete.hpp"
#include "native_signed_key_delete.hpp"
#include "scene_resource_budget.hpp"
#include "scene_object_history.hpp"
#include "../animation/negative_history.hpp"
#include "../animation/negative_selection.hpp"
#include "../model/keyframe_common.hpp"
#include "native_global_commands.hpp"
#include "native_history_commands.hpp"
#include "legacy_scene_history.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "../window/interpolation_link_state.hpp"
#include "../window/interpolation_settings.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>

namespace mikumikustudio { void PaintTimelineKeys(MMDApp*); }

namespace mikumikustudio::plugins {
#include "native_signed_key_delete.inc"
namespace {
bool ModelReady(const MMDApp& app) noexcept {
    return !app.state.optflag[0] && app.SelectedModelSlot() < kModelSlotCount &&
        app.ModelSlot(app.SelectedModelSlot()) && !app.PlaybackActive() &&
        !app.FrameStepPlayback() && !app.state.recordPlaybackStartPending &&
        !app.SceneMutationInProgress();
}
bool CameraInterpolationReady(MMDApp& app) noexcept {
    return !app.PlaybackActive() && !app.FrameStepPlayback() &&
        !app.state.recordPlaybackStartPending && !app.SceneMutationInProgress() &&
        !bake::UiLocked() && !SceneSaveBlocksEdits() && !GetCapture() &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !app.GravitySettingDialog() && !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() &&
        !app.state.accessoryEditDialogOpen && !NativeModelOutlineDialogBlocks(app);
}
bool ReadNumber(HWND dialog, int id, double& value) noexcept {
    const auto edit = GetDlgItem(dialog, id);
    char text[64]{};
    if (!edit || GetWindowTextLengthA(edit) >= sizeof(text) ||
        GetWindowTextA(edit, text, sizeof(text)) <= 0) return false;
    errno = 0; char* end = nullptr;
    value = std::strtod(text, &end);
    if (end == text || errno == ERANGE || !std::isfinite(value)) return false;
    while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    return !*end;
}
MmsResult CommitKeyChange(MMDApp& app, SharedHistory& history,
    std::shared_ptr<HistoryChange> change, NativeHistoryAction label, bool morphs = false, bool physicsReset = true) {
    if (!change) return MMS_OK;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    if (auto result = history.PrepareNative(label, std::move(change), transaction)) return result;
    if (auto result = history.CommitNative(std::move(transaction))) return result;
    PublishBoundPoseEdit(app, history, physicsReset);
    curve_host::NotifyModelRegistered(&app, false);
    if (morphs) curve_host::NotifyModelRegistered(&app, true);
    return MMS_OK;
}
enum class Registration { Morph, AllMorphs, Display };
bool TryRegister(MMDApp* app, Registration kind, unsigned lane = 0) noexcept {
    if (!app) return false;
    auto* const bound = BoundNativePoseHistory(app);
    auto* history = bound;
    if (!history && kind != Registration::Display) history = NativeHistory(app);
    if (!history) return false;
    if (!ModelReady(*app) || (kind == Registration::Morph && lane >= 4) ||
        ((!bound || kind == Registration::AllMorphs) && !OrdinaryPluginSceneEditReady(*app)) ||
        history->CheckNativeEdit() != MMS_OK) return true;
    Boundary([&]() -> MmsResult {
        const auto slot = app->SelectedModelSlot();
        std::shared_ptr<HistoryChange> change;
        NativeHistoryAction label = "Register display key";
        MmsResult result = MMS_E_ARGUMENT;
        switch (kind) {
        case Registration::Morph: {
            label = kMorphRegistrationHistoryLabel;
            auto* model = app->ModelSlot(slot);
            const int morph = mdl::Mdl(model)->selectedMorphs[lane];
            const int frame = app->CurrentFrame();
            result = PlanMorphRegistration(*app, slot, morph, frame, change, !bound);
            if (result == MMS_OK && !change && !bound) {
                // Clicking Register on an existing value still selects its diamond.
                // A selection gesture leaves the journal and its redo branch intact.
                kfa::ClearNativeKeySelection(*mdl::Mdl(model));
                if (frame < 0) negative_frames::SelectRegisteredMorph(*app, morph, frame);
                else RegisterMorphKeyCurrent(model, morph, frame);
                if (app->Renderer() && app->PanelDC()) PaintTimelineKeys(app);
            }
            break;
        }
        case Registration::AllMorphs:
            label = kAllMorphRegistrationHistoryLabel;
            result = PlanAllMorphRegistration(*app, slot, change);
            break;
        case Registration::Display:
            result = PlanDisplayRegistration(*app, slot, app->CurrentFrame(), change);
            break;
        }
        if (result != MMS_OK || !change) return result;
        if (!bound) {
            if (auto r = GuardOrdinaryTimelineChange(*app, *history, int(slot), change)) return r;
        }
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if (auto r = history->PrepareNative(label, std::move(change), transaction)) return r;
        if (auto r = history->CommitNative(std::move(transaction))) return r;
        if (!bound) DiscardOrdinaryTimelineRedo(*app, int(slot));
        // Registration records the current authored state without seeking or
        // resetting physics. Only the affected curve editor needs notification.
        if (!bound && kind == Registration::Morph) {
            PublishBoundHistoryEffects(*app, *history, HistoryEffects::ProjectData);
            if (app->Renderer() && app->PanelDC()) PaintTimelineKeys(app);
        } else {
            PublishBoundPoseEdit(*app, *history, false);
            RefreshTimelineKeyUi(*app);
        }
        if (kind != Registration::Display) curve_host::NotifyModelRegistered(app, true);
        return MMS_OK;
    });
    return true;
}
}
bool TryRegisterMorph(MMDApp* app, unsigned lane) noexcept { return TryRegister(app, Registration::Morph, lane); }
bool TryRegisterAllBoundMorphs(MMDApp* app) noexcept { return TryRegister(app, Registration::AllMorphs); }
bool TryRegisterBoundDisplay(MMDApp* app) noexcept { return TryRegister(app, Registration::Display); }
bool TryApplyBoundInterpolation(MMDApp* app, HWND window, bool reset) noexcept {
    if (!app) return false;
    auto* bound = BoundNativePoseHistory(app);
    const bool camera = app->state.optflag[0] != 0;
    const auto slot = camera ? UINT32_MAX : unsigned(app->SelectedModelSlot());
    if (!bound && ((!camera && (slot >= kModelSlotCount || !app->ModelSlot(slot))) ||
        !negative_frames::HasSelectedInterpolationKey(*app, camera ? nullptr : app->ModelSlot(slot)))) return false;
    auto* history = bound ? bound : NativeHistory(app);
    if (!history || (!bound && (!OrdinaryPluginSceneEditReady(*app) || !CameraInterpolationReady(*app)))) return true;
    if (!(camera ? CameraInterpolationReady(*app) : ModelReady(*app)) || history->Enter() != MMS_OK) return true;
    history->Leave();
    const auto binding = BoundNativePoseGeneration(app);
    const auto generation = app->SceneGeneration();
    const auto revision = app->SceneRevision();
    const auto* model = camera ? nullptr : app->ModelSlot(slot);
    Boundary([&]() -> MmsResult {
        const auto combo = GetDlgItem(window, panel::kInterpCurveCombo);
        if (!combo) return MMS_E_ARGUMENT;
        // A live editor owns its channel. Avoid dispatching a window message
        // between target validation and planning the selected tracks.
        const auto* editor = curve_host::Settings(*app);
        if (editor && !editor->Valid(camera)) return MMS_E_NOT_READY;
        const auto channel = editor ? editor->channel : SendMessageW(combo, CB_GETCURSEL, 0, 0);
        if (GetDlgItem(window, panel::kInterpCurveCombo) != combo || camera != bool(app->CameraMode()) ||
            generation != app->SceneGeneration() || revision != app->SceneRevision() ||
            (!camera && (slot != app->SelectedModelSlot() || model != app->ModelSlot(slot))) ||
            binding != BoundNativePoseGeneration(app) || bound != BoundNativePoseHistory(app) ||
            (!bound && (history != NativeHistory(app) || !OrdinaryPluginSceneEditReady(*app) ||
                        !CameraInterpolationReady(*app)))) return MMS_E_STALE;
        std::shared_ptr<HistoryChange> change;
        if (camera) {
            if (channel < 0 || channel > 6) return MMS_E_ARGUMENT;
            CameraInterpolationOptions options;
            options.channels = channel == 6 ? 63u : std::uint8_t(1u << channel);
            for (unsigned lane = 0; lane < options.values.size(); ++lane) {
                if (!(options.channels & (1u << lane))) continue;
                options.values[lane] = reset ? std::array<std::uint8_t, 4>{20, 20, 107, 107} :
                    std::array<std::uint8_t, 4>{app->state.lightA[lane], app->state.lightB[lane],
                        app->state.lightC[lane], app->state.lightD[lane]};
            }
            if (auto result = PlanCameraInterpolationEdit(*app, options, change)) return result;
        } else {
            if (channel < 0 || channel > bone_scale::kInterpBoneAll) return MMS_E_ARGUMENT;
            BoneInterpolationOptions options;
            options.channels = channel == bone_scale::kInterpBoneAll ? 31u : std::uint8_t(1u << channel);
            for (unsigned lane = 0; lane < options.values.size(); ++lane) {
                if (!(options.channels & (1u << lane))) continue;
                options.values[lane] = reset ? bone_scale::LinearCurve() : bone_scale::Curve{
                    app->state.lightA[lane], app->state.lightB[lane], app->state.lightC[lane], app->state.lightD[lane]};
            }
            if (auto result = PlanBoneInterpolationEdit(*app, slot, options, change)) return result;
        }
        if (!change) return MMS_OK;
        const int timeline = camera ? -1 : int(slot);
        if (!bound) {
            if (auto r = GuardOrdinaryTimelineChange(*app, *history, timeline, change)) return r;
        }
        const auto label = camera ? (reset ? "Reset camera interpolation" : "Apply camera interpolation") :
                                    (reset ? "Reset bone interpolation" : "Apply bone interpolation");
        const auto kind = camera ? HistoryKind::GlobalKeys : HistoryKind::ModelKeys;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if (auto r = history->PrepareNative({label, kind}, std::move(change), transaction,
                SharedHistory::NativeIntent::ExplicitCommit)) return r;
        if (auto r = history->CommitNative(std::move(transaction))) return r;
        if (!bound) DiscardOrdinaryTimelineRedo(*app, timeline);
        PublishBoundPoseEdit(*app, *history, false);
        if (camera) curve_host::NotifyRegistered(app, curve_host::Kind::Camera);
        else curve_host::NotifyModelRegistered(app, false);
        // Win32 messages and optional editor callbacks run after publication.
        SelectionReeval(app);
        SetFocus(window);
        return MMS_OK;
    });
    return true;
}
bool TryDeleteTimelineKeys(MMDApp* app, bool selectedAtCurrentFrame) noexcept {
    if (!app) return false;
    const bool global=app->CameraMode()!=0;
    auto* bound = BoundNativePoseHistory(app);
    auto* history = bound;
    if (!history && (global || (app->SelectedModelSlot() < kModelSlotCount && app->SelectedModel())))
        history = NativeHistory(app);
    if (!history) return false;
    Boundary([&]() -> MmsResult {
        const bool automatic = !global && curve_host::LinkAdjacent(*app);
        std::shared_ptr<HistoryChange> change;
        if (auto result = PlanSignedKeyDeletion(*app, *history, automatic, selectedAtCurrentFrame, change)) return result;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if (auto result = history->PrepareNative(global ? kGlobalKeyDeletionHistoryLabel : kModelKeyDeletionHistoryLabel,
            std::move(change), transaction,
            SharedHistory::NativeIntent::ExplicitCommit)) return result;
        if (auto result = history->CommitNative(std::move(transaction))) return result;
        if (!bound) {
            negative_frames::DiscardLegacyRedo(*app);
            if (!global) {
                auto& record = *mdl::Mdl(app->SelectedModel());
                record.undoState[1] = record.undoState[0];
                record.redoDirty = 0;
            }
        }
        PublishBoundHistoryEffects(*app, *history, history->LastPublicationEffects(), history->LastPublicationRequiresPhysicsReset());
        RefreshTimelineKeyUi(*app);
        if(global) {
            RefreshBoundGlobalReadout(*app);
            curve_editor::NotifyOwnedChanged(app->Hwnd());
        } else {
            curve_host::NotifyModelRegistered(app, false);
            curve_host::NotifyModelRegistered(app, true);
        }
        if(app->MainWindow())SetFocus(app->MainWindow());
        return MMS_OK;
    });
    return true;
}
bool TryDeleteBoundKeys(MMDApp* app, bool selectedAtCurrentFrame) noexcept {
    return app && BoundNativePoseHistory(app) && TryDeleteTimelineKeys(app, selectedAtCurrentFrame);
}
bool TryDeleteUnusedBoundKeys(MMDApp* app, std::uint32_t& deleted, MmsResult& result) noexcept {
    deleted = 0; result = MMS_E_NOT_READY;
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app);
    if (!history) return false;
    if (!ModelReady(*app) || !CameraInterpolationReady(*app)) { result = MMS_E_BUSY; return true; }
    if ((result = history->CheckNativeEdit()) != MMS_OK) return true;
    result = Boundary([&]() -> MmsResult {
        bake::ScopedUiInputGate gate;
        const bool automatic = curve_host::LinkAdjacent(*app);
        std::shared_ptr<HistoryChange> change; std::uint32_t count = 0;
        if (auto r = PlanUnusedModelKeyDeletion(*app, app->SelectedModelSlot(), automatic, change, count)) return r;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if (auto r = history->PrepareNative("Delete unused model keys", std::move(change), transaction,
            SharedHistory::NativeIntent::ExplicitCommit)) return r;
        if (auto r = history->CommitNative(std::move(transaction))) return r;
        deleted = count;
        PublishBoundPoseEdit(*app, *history, false);
        try { curve_host::NotifyModelRegistered(app, false); curve_host::NotifyModelRegistered(app, true); } catch (...) {}
        return MMS_OK;
    });
    return true;
}
bool TryScaleBoundBoneRange(MMDApp* app, HWND dialog) noexcept {
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app);
    if (!history) return false;
    if (!ModelReady(*app) || history->Enter() != MMS_OK) return true;
    history->Leave();
    Boundary([&]() -> MmsResult {
        ModelRangeScaleOptions options; double start, end;
        options.bones = IsDlgButtonChecked(dialog, panel::kScaleBoneCheckbox) == BST_CHECKED;
        options.morphs = IsDlgButtonChecked(dialog, panel::kScaleMorphCheckbox) == BST_CHECKED;
        options.display = IsDlgButtonChecked(dialog, panel::kScaleDispIkCheckbox) == BST_CHECKED;
        if (!ReadNumber(dialog, panel::kScaleFromEdit, start) ||
            !ReadNumber(dialog, panel::kScaleToEdit, end) ||
            !ReadNumber(dialog, panel::kScaleRateEdit, options.scale) ||
            start < 0 || end <= start || end > frame_limits::maximum ||
            std::floor(start) != start || std::floor(end) != end) return MMS_E_ARGUMENT;
        options.start = static_cast<std::uint32_t>(start);
        options.end = static_cast<std::uint32_t>(end);
        options.automaticInterpolation = curve_host::LinkAdjacent(*app);
        std::shared_ptr<HistoryChange> change;
        if (auto result = PlanModelRangeScale(*app, app->SelectedModelSlot(), options, change)) return result;
        const bool changed = bool(change);
        if (auto result = CommitKeyChange(*app, *history, std::move(change), "Scale model key range", options.morphs)) return result;
        if (changed) app->FrameRangeStartFrame() = static_cast<std::int32_t>(options.start);
        return MMS_OK;
    });
    return true;
}
}
#endif
