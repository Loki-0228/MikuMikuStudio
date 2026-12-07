#include "native_key_paste.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_bone_registration.hpp"
#include "native_morph_keys.hpp"
#include "native_display_keys.hpp"
#include "native_global_paste.hpp"
#include "native_model_paste.hpp"
#include "native_pose_scope.hpp"
#include "native_history_commands.hpp"
#include "history_runtime.hpp"
#include "legacy_scene_history.hpp"
#include "scene_store.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/frame_clipboard.hpp"
#include "mikumikustudio/force_paste.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/ui_message.hpp"
#include <array>
#include <set>
#include <type_traits>
namespace mikumikustudio::plugins {
bool TryForcePasteTimelineKeys(MMDApp& app, HWND owner, ForcePasteKind kind, int target, UINT flags) noexcept {
    auto* bound = BoundNativePoseHistory(&app);
    auto* history = bound ? bound : NativeHistory(&app);
    if (!history || (!bound && app.CurrentFrame() < 0)) return false;
    Boundary([&]() -> MmsResult {
        if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
        if (auto result = history->CheckNativeEdit()) return result;
        const bool accessory = kind == ForcePasteKind::Accessory;
        const bool morph = kind == ForcePasteKind::Morph;
        const unsigned slot = accessory ? app.SelectedAccessorySlot() : app.SelectedModelSlot();
        if (slot >= kModelSlotCount || (app.CameraMode() != 0) != accessory) return MMS_E_NOT_READY;
        const auto selection = [&]() -> const void* {
            if ((app.CameraMode() != 0) != accessory) return nullptr;
            if (accessory) return app.SelectedAccessorySlot() == slot ? app.AccessorySlot(slot) : nullptr;
            const auto* model = app.SelectedModelSlot() == slot ? app.ModelSlot(slot) : nullptr;
            if (!model || target < 0) return nullptr;
            const auto& record = *mdl::Mdl(model);
            const bool current = morph ? ForcePasteMorphTarget(&app) == target :
                record.selectedBone == target && unsigned(target) < record.boneCount;
            return current ? model : nullptr;
        };
        const auto* object = selection();
        if (!object) return MMS_E_NOT_READY;
        const auto identity = SceneObjectIdentity(object);
        const auto generation = app.SceneGeneration();
        const auto sceneRevision = app.SceneRevision();
        const auto binding = BoundNativePoseGeneration(&app);
        const auto frame = app.CurrentFrame();
        std::uint64_t revision = 0;
        if (auto result = history->Revision(revision)) return result;
        std::shared_ptr<HistoryChange> change;
        if (accessory) {
            const auto count = app.ClipboardCounts().accessories;
            const auto* clipboard = app.AccessoryClipboard();
            if (!count || !clipboard || count > mdl::KeyPoolLimit<mdl::AccessoryKey>() || frame < 0) return MMS_E_ARGUMENT;
            GlobalPasteSource source;
            source.frameOffset = unsigned(frame);
            source.accessories.assign(clipboard, clipboard + count);
            for (auto& record : source.accessories) record.slot = std::uint8_t(slot);
            if (auto result = PlanGlobalKeyPaste(app, source, change)) return result;
        } else {
            ModelPasteSource source;
            if (auto result = CaptureModelPasteSource(app, source, morph ? ModelPasteMorphs : ModelPasteBones)) return result;
            source.forceDestination = true;
            if (morph) {
                for (auto& record : source.morphs) {
                    record.targetResolved = true;
                    record.targetIndex = target;
                }
                if (auto result = PlanMorphKeyPaste(app, slot, source, change)) return result;
            } else {
                for (auto& record : source.bones) {
                    record.targetResolved = true;
                    record.targetIndex = target;
                }
                if (auto result = PlanBoneKeyPaste(app, slot, false, source, change)) return result;
            }
        }
        ScopedSceneCloseDeferral holdClose(app);
        const auto message = accessory ? UiMessage::PasteAccessory : morph ? UiMessage::PasteMorph : UiMessage::PasteBone;
        if (ShowUiMessage(&app, owner, message, flags) != IDOK || !change) return MMS_OK;
        MmsObjectRef currentIdentity{};
        const auto* currentHistory = bound ? BoundNativePoseHistory(&app) : NativeHistory(&app);
        if (!OrdinaryPluginSceneEditReady(app) || currentHistory != history ||
            BoundNativePoseGeneration(&app) != binding || app.SceneGeneration() != generation ||
            app.SceneRevision() != sceneRevision || app.CurrentFrame() != frame || selection() != object ||
            !FindSceneObjectIdentity(object, currentIdentity) || !Same(identity, currentIdentity)) return MMS_E_STALE;
        std::uint64_t currentRevision = 0;
        if (auto result = history->Revision(currentRevision)) return result;
        if (currentRevision != revision) return MMS_E_STALE;
        const int modelSlot = accessory ? -1 : int(slot);
        if (!bound) {
            if (auto result = GuardOrdinaryTimelineChange(app, *history, modelSlot, change)) return result;
        }
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        const auto label = accessory ? kForcePasteAccessoryHistoryLabel :
            morph ? kForcePasteMorphHistoryLabel : kForcePasteBoneHistoryLabel;
        if (auto result = history->PrepareNative(label, std::move(change), transaction)) return result;
        if (auto result = history->CommitNative(std::move(transaction))) return result;
        if (!bound) DiscardOrdinaryTimelineRedo(app, modelSlot);
        PublishBoundPoseEdit(app, *history, !morph);
        if (accessory) curve_host::NotifyRegistered(&app, curve_host::Kind::Accessory, int(slot));
        else curve_host::NotifyModelRegistered(&app, morph);
        SelectionReeval(&app);
        if (app.MainWindow() && app.Renderer()) PanelPaint(&app);
        return MMS_OK;
    });
    return true;
}
bool TryPasteBoundKeys(MMDApp* app, HWND window, bool mirror, bool* missingTrack) noexcept {
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app);
    if (!history) return false;
    // Unsupported families are rejected as a whole, never partly committed.
    const auto& copied = app->ClipboardCounts();
    const bool global = app->CameraMode() != 0;
    const unsigned families = unsigned(copied.bones != 0) + unsigned(copied.morphs != 0) + unsigned(copied.displays != 0);
    if ((global ? mirror : (mirror ? !copied.bones : !families)) ||
        app->PlaybackActive() || app->FrameStepPlayback() ||
        app->state.recordPlaybackStartPending || app->SceneMutationInProgress() ||
        bake::UiLocked() || SceneSaveBlocksEdits() || GetCapture() ||
        app->FrameRangeDialog() || app->state.frameCopyDialog || app->RecordingWindow() ||
        app->GravitySettingDialog() || app->GroundShadowColorDialog() || app->AccessoryOrderArray() ||
        app->state.accessoryEditDialogOpen || NativeModelOutlineDialogBlocks(*app) ||
        history->CheckNativeEdit() != MMS_OK) return true;
    Boundary([&]() -> MmsResult {
        std::shared_ptr<HistoryChange> change;
        const auto slot = app->SelectedModelSlot();
        const bool morph = !global && !mirror && copied.morphs != 0;
        const bool display = !global && !mirror && copied.displays != 0;
        const bool mixed = !global && !mirror && families > 1;
        MmsResult result;
        if (global) result = PlanGlobalKeyPaste(*app, change);
        else if (mirror) result = PlanBoneKeyPaste(*app, slot, true, change);
        else {
            // Clipboard-only identity resolution belongs here, not in the
            // shared VMD capture path or mirror's left/right name mapping.
            ModelPasteSource source;
            const unsigned capture = mixed ? ModelPasteAll : morph ? ModelPasteMorphs :
                display ? ModelPasteDisplays : ModelPasteBones;
            if (auto captured = CaptureModelPasteSource(*app, source, capture)) return captured;
            const auto* model = slot < kModelSlotCount ? app->ModelSlot(slot) : nullptr;
            std::vector<std::string> missingBones, missingMorphs;
            const auto resolveTargets = [&](auto& records, auto resolve, std::vector<std::string>& missingOut) {
                std::vector<std::remove_reference_t<decltype(records[0])>> kept;
                kept.reserve(records.size());
                std::set<std::string> seenMissing;
                for (std::size_t i = 0; i < records.size(); ++i) {
                    const int target = resolve(app, model, i);
                    if (target == frame_clipboard::kMissingTarget) {
                        std::string name(records[i].key.name, strnlen_s(records[i].key.name, sizeof(records[i].key.name)));
                        if (seenMissing.emplace(name).second)
                            missingOut.push_back(std::move(name));
                        continue;
                    }
                    if (target >= 0) {
                        records[i].targetResolved = true;
                        records[i].targetIndex = target;
                    }
                    kept.push_back(std::move(records[i]));
                }
                records.swap(kept);
            };
            resolveTargets(source.bones, frame_clipboard::BoneTarget, missingBones);
            resolveTargets(source.morphs, frame_clipboard::MorphTarget, missingMorphs);
            if (!missingBones.empty() || !missingMorphs.empty()) {
                if (!frame_clipboard::ConfirmMissingTracks(app, window, missingBones, missingMorphs))
                    return MMS_OK;
            }
            if (source.bones.empty() && source.morphs.empty() && source.displays.empty())
                return MMS_OK;
            result = mixed ? PlanModelKeyPaste(*app, slot, source, change) : morph ? PlanMorphKeyPaste(*app, slot, source, change) :
                display ? PlanDisplayKeyPaste(*app, slot, source, change) : PlanBoneKeyPaste(*app, slot, false, source, change);
        }
        if (result) return result;
        if (!change) return MMS_OK;
        std::array<bool,255> accessories{};
        if(global)for(unsigned i=0;i<copied.accessories;++i)accessories[app->AccessoryClipboard()[i].slot]=true;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        const char* label = global ? "Paste global keys" : mixed ? "Paste model keys" : mirror ? "Mirror paste bone keys" : morph ? "Paste morph keys"
            : display ? "Paste display keys" : "Paste bone keys";
        if (auto result = history->PrepareNative(label,
            std::move(change), transaction, SharedHistory::NativeIntent::ExplicitCommit)) return result;
        if (auto result = history->CommitNative(std::move(transaction))) return result;
        PublishBoundPoseEdit(*app, *history, global);
        if(global){
            for(auto kind:{curve_host::Kind::Camera,curve_host::Kind::Light,curve_host::Kind::Shadow,curve_host::Kind::Gravity})
                curve_host::NotifyRegistered(app,kind);
            for(unsigned i=0;i<accessories.size();++i)if(accessories[i])curve_host::NotifyRegistered(app,curve_host::Kind::Accessory,int(i));
        }else if(mixed){curve_host::NotifyModelRegistered(app,false);if(copied.morphs)curve_host::NotifyModelRegistered(app,true);}
        else if (!display) curve_host::NotifyModelRegistered(app, morph);
        SelectionReeval(app);
        if (app->MainWindow() && app->Renderer()) PanelPaint(app);
        if (window) SetFocus(window);
        return MMS_OK;
    });
    return true;
}
}
#endif
