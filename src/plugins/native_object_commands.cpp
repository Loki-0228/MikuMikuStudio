#include "native_object_commands.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_accessory_settings.hpp"
#include "native_history_commands.hpp"
#include "native_camera_follow_ui.hpp"
#include "native_global_commands.hpp"
#include "native_audio_history.hpp"
#include "native_picture_history.hpp"
#include "native_morph_commands.hpp"
#include "native_model_names.hpp"
#include "native_model_source.hpp"
#include "../window/enhanced_model_save.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "scene_object_history.hpp"
#include "../animation/negative_history.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/background_save.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/model_order_projection.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/scene_history_ui.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <cwchar>
#include <cstring>
#include <string>
#include <vector>

namespace mikumikustudio { INT_PTR __stdcall AccessorySettingsDlgProc(HWND, UINT, WPARAM, LPARAM); }
namespace mikumikustudio::plugins {
namespace {
class Operation;
// Only the history run may escalate its lightweight guard to the legacy full UI
// lock and scene mutation. Declared here so Operation can grant it access.
void PromoteOperationFull(Operation&);
thread_local Operation* operation = nullptr;
thread_local MMDApp* pendingUi = nullptr;
// Entering the camera panel replaces these live model-view values with the
// evaluated camera key. The model's orbit pivot is resolved from its own bones.
struct ModelFreeView {
    std::array<float, 3> rotation;
    float offsetX, offsetY, distance, fov;
    std::uint8_t perspective;

    explicit ModelFreeView(MMDApp& app) noexcept
        : rotation{app.CameraPitch(), app.CameraYaw(), app.CameraRoll()},
          offsetX(app.ViewOffsetX()), offsetY(app.ViewOffsetY()),
          distance(app.CameraDistance()), fov(app.CameraFov()), perspective(app.CameraPerspective()) {}

    void Restore(MMDApp& app) const noexcept {
        std::copy(rotation.begin(), rotation.end(), app.CameraRotation());
        app.ViewOffsetX() = offsetX;
        app.ViewOffsetY() = offsetY;
        app.CameraDistance() = distance;
        app.CameraFov() = fov;
        app.CameraPerspective() = perspective;
        app.cameraProjectionRefreshPending = true;
    }
};
struct SelectionToken {
    MmsId model{}, accessory{}, scopeAccessory{};
    bool cameraMode = true;
    bool enterImportedModelPanel = false;
    int globalScope = 0;
    std::optional<ModelFreeView> modelFreeView;
};
thread_local SelectionToken pendingSelection;
thread_local bool hasPendingSelection = false;
struct AccessorySettingsSession {
    MMDApp& app;
    AccessorySettingsPlan plan;
    HWND dialog = nullptr;
    MmsResult result = MMS_E_CANCELLED;
};
thread_local AccessorySettingsSession* accessorySettings = nullptr;
constexpr UINT_PTR kOperationSubclass = 0x4d4d536e;

bool Ready(MMDApp& app, bool pluginCall = false) noexcept {
    return !operation && !bake::UiLocked() && !SceneSaveBlocksEdits() &&
        !app.SceneMutationInProgress() && (!InCallback() || pluginCall) &&
        !app.PlaybackActive() && !app.FrameStepPlayback() && !app.state.recordPlaybackStartPending &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !GetCapture() && app.MainWindow() &&
        GetWindowThreadProcessId(app.MainWindow(), nullptr) == GetCurrentThreadId();
}
// This is deliberately separate from the journal gate. Message boxes and UI
// refreshes must keep native/menu callbacks out while journal access is denied.
class Operation {
    struct Window { HWND handle; bool close = false; };
    std::vector<Window> windows_;
    std::unique_ptr<bake::ScopedUiLock> uiLock_;
    std::unique_ptr<ScopedSceneMutation> mutation_;
    // A lightweight guard holds only the input rejection gate and the window
    // subclass; the optional itself allocates nothing.
    std::optional<bake::ScopedUiInputGate> inputGate_;
    // The full UI lock and scene mutation are created only when a traversal
    // really publishes scene/readout effects. Exceptions propagate; the caller's
    // RAII and this class's Release clean up whatever was built.
    void PromoteToFull() {
        if (uiLock_) return;
        uiLock_ = std::make_unique<bake::ScopedUiLock>(nullptr);
        mutation_ = std::make_unique<ScopedSceneMutation>(app);
        inputGate_.reset();
    }
    friend void PromoteOperationFull(Operation&);
    static LRESULT CALLBACK Filter(HWND window, UINT message, WPARAM wp, LPARAM lp,
                                   UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<Operation*>(data);
        if (message == WM_CLOSE || (message == WM_SYSCOMMAND && (wp & 0xfff0) == SC_CLOSE)) {
            for (auto& item : self.windows_) if (item.handle == window) item.close = true;
            return 0;
        }
        if (message == WM_COMMAND && native_mesh::ConsumeAssignmentAutosaveCommand(window, wp, lp))
            return DefSubclassProc(window, message, wp, lp);
        if (message == WM_COMMAND || message == WM_NOTIFY || message == WM_HSCROLL || message == WM_VSCROLL ||
            (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
            (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)) return 0;
        return DefSubclassProc(window, message, wp, lp);
    }
    void Release() noexcept {
        // The guard remains visible through synchronous paint/enable messages.
        mutation_.reset(); uiLock_.reset(); inputGate_.reset();
        if (!ClosingRequested()) {
            if (effectsCaptureFailed)
                background_save::SetStatus(&app, background_save::Status::HistoryEffectCaptureFailed);
            else if (restoredEffects && !native_mesh::RestoreLegacyObjectEffects(app, *restoredEffects))
                background_save::SetStatus(&app, background_save::Status::HistoryEffectRestoreFailed);
        }
        for (auto& item : windows_) if (IsWindow(item.handle)) {
            RemoveWindowSubclass(item.handle, Filter, kOperationSubclass);
            if (item.close) PostMessageW(item.handle, WM_CLOSE, 0, 0);
        }
        operation = nullptr;
    }
public:
    // Full keeps the legacy painter/edit exclusion for every scene-touching
    // caller. Lightweight only rejects native input and closing while a pure
    // renderer or None traversal runs: it never disables windows, changes the
    // scene-mutation depth/layout-ready flag or clears MessageSeen.
    enum class Mode { Full, KeepViewport, Lightweight };
    MMDApp& app;
    bool publishing = false;
    MmsId restoredModel{}, restoredAccessory{}, restoredAccessoryScope{};
    bool restoreModelSelection = false, restoredCameraMode = false;
    std::optional<ModelFreeView> restoredModelView;
    std::optional<int> restoredGlobalScope;
    bool restoreAccessorySelection = true;
    MmsObjectRef removedObject{};
    bool modelRemoved = false, modelRestored = false;
    bool effectsCaptureFailed = false;
    native_mesh::LegacyObjectEffectsPtr restoredEffects;
    explicit Operation(MMDApp& value, Mode mode = Mode::Full) : app(value) {
        if (operation) throw std::invalid_argument("nested object operation");
        // Only MMS's command windows need an input filter. Existing modeless
        // editors are rejected before entry; the confirmation is created later.
        windows_.push_back({app.MainWindow()});
        if (app.FloatingWindow() && app.FloatingWindow() != app.MainWindow())
            windows_.push_back({app.FloatingWindow()});
        operation = this;
        try {
            for (const auto& item : windows_)
                if (!SetWindowSubclass(item.handle, Filter, kOperationSubclass, reinterpret_cast<DWORD_PTR>(this)))
                    throw std::runtime_error("object operation input guard");
            if (mode == Mode::Lightweight) inputGate_.emplace();
            else {
                uiLock_ = std::make_unique<bake::ScopedUiLock>(nullptr);
                mutation_ = std::make_unique<ScopedSceneMutation>(app, mode == Mode::Full);
            }
        } catch (...) { Release(); throw; }
    }
    ~Operation() { Release(); }
    bool ClosingRequested() const noexcept {
        for (const auto& item : windows_)
            if (item.close || !IsWindow(item.handle)) return true;
        return false;
    }
    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;
};
void PromoteOperationFull(Operation& value) { value.PromoteToFull(); }
struct Publication {
    Operation& operation;
    explicit Publication(Operation& value) : operation(value) { operation.publishing = true; }
    ~Publication() { operation.publishing = false; }
};
bool EditorsOpen(MMDApp& app) noexcept {
    // These native dialogs hold writable scene pointers/scratch state. A
    // curve editor uses checked identities and receives a read notification.
    return app.FrameRangeDialog() || app.state.frameCopyDialog ||
        app.GravitySettingDialog() || app.GroundShadowColorDialog() || app.AccessoryOrderArray() ||
        app.state.accessoryEditDialogOpen || NativeModelOutlineDialogBlocks(app);
}
bool ValidOrder(const MMDApp& app, bool repairModelRanks = false) noexcept {
    std::array<bool, kModelSlotCount + 1> models{};
    std::array<bool, kModelSlotCount> accessories{};
    unsigned modelCount = 0, accessoryCount = 0;
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
        if (const auto* model = mdl::Mdl(app.ModelSlot(slot))) {
            const auto order = model->comboSelIndex;
            if (!repairModelRanks && (order < 1 || order > kModelSlotCount || models[order])) return false;
            models[order] = true; ++modelCount;
        }
        if (const auto* accessory = app.AccessorySlot(slot)) {
            const auto order = accessory->order;
            if (order >= kModelSlotCount || accessories[order]) return false;
            accessories[order] = true; ++accessoryCount;
        }
    }
    if (!repairModelRanks)
        for (unsigned order = 1; order <= modelCount; ++order) if (!models[order]) return false;
    for (unsigned order = 0; order < accessoryCount; ++order) if (!accessories[order]) return false;
    return true;
}
SelectionToken CaptureSelectionToken(MMDApp& app) {
    const auto selection = scene_history_ui::CaptureSelection(app);
    SelectionToken token;
    if (selection.model) token.model = SceneObjectIdentity(selection.model).id;
    if (selection.accessory) token.accessory = SceneObjectIdentity(selection.accessory).id;
    if (selection.scopeAccessory) token.scopeAccessory = SceneObjectIdentity(selection.scopeAccessory).id;
    token.cameraMode = selection.cameraMode; token.globalScope = selection.globalScope;
    return token;
}
scene_history_ui::Selection ResolveSelection(const MMDApp& app, const SelectionToken& token) noexcept {
    scene_history_ui::Selection selection;
    selection.cameraMode = token.cameraMode; selection.globalScope = token.globalScope;
    // Resolve IDs against live scene pointers only. A queued retry owns no
    // pointer to a potentially released object, and address reuse cannot bind it.
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot); model && SceneObjectPresent(model, token.model)) selection.model = model;
        if (auto* accessory = app.AccessorySlot(slot)) {
            if (SceneObjectPresent(accessory, token.accessory)) selection.accessory = accessory;
            if (SceneObjectPresent(accessory, token.scopeAccessory)) selection.scopeAccessory = accessory;
        }
    }
    return selection;
}
void ScheduleUi(MMDApp& app, const SelectionToken* token = nullptr) noexcept {
    pendingUi = &app;
    if (token) { pendingSelection = *token; hasPendingSelection = true; }
    RequestBoundHistoryUiRefresh(&app);
}
void SafeSelection(MMDApp& app) noexcept {
    // This must precede even the first allocation/control read of UI refresh:
    // an allocation failure must not leave WM_PAINT pointing at a removed model.
    if (!app.CameraMode() && (app.SelectedModelSlot() >= kModelSlotCount || !app.SelectedModel())) {
        app.CameraMode() = 1; app.SetSelectedModelSlot(0); app.MainModelComboSelection() = 0;
        app.EditMode() = ViewportEditMode::None;
    }
    if (app.SelectedAccessorySlot() >= kModelSlotCount || !app.AccessorySlot(app.SelectedAccessorySlot())) {
        app.SelectedAccessorySlot() = 0;
        for (unsigned i = 0; i < kModelSlotCount; ++i)
            if (app.AccessorySlot(i) && app.AccessorySlot(i)->order == 0) { app.SelectedAccessorySlot() = std::uint8_t(i); break; }
    }
}
void AccessoryReadout(MMDApp& app) {
    const auto main = app.MainWindow();
    const auto* accessory = app.AccessorySlot(app.SelectedAccessorySlot());
    for (int id : {473, 474, 475, 476, 477, 478, 479, 480, 481, 482, 483, 484, 485, 486, 487})
        EnableWindow(GetDlgItem(main, id), accessory != nullptr);
    for (int id : {476, 477, 486})
        SendDlgItemMessageW(main, id, BM_SETCHECK, accessory &&
            (id == 476 ? accessory->visible : id == 477 ? accessory->additiveBlend : accessory->shadowEnabled)
                ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int id = 478; id <= 485; ++id) {
        char text[96]{};
        if (accessory) {
            const auto value = id < 481 ? double(accessory->position[id - 478]) :
                id < 484 ? double(accessory->rotation[id - 481]) * 180.0 / 3.141592025756836 :
                id == 484 ? double(accessory->scale) : double(accessory->opacity);
            sprintf_s(text, id == 485 ? "%3.2f" : "%3.4f", value);
        }
        const auto edit = GetDlgItem(main, id);
        if (!SendMessageW(edit, EM_GETMODIFY, 0, 0)) SetWindowTextA(edit, text);
    }
}
bool RefreshUi(MMDApp& app, SharedHistory& history, SelectionToken& token) {
    const auto selection = ResolveSelection(app, token);
    const auto main = app.MainWindow();
    const auto previousModels = SendDlgItemMessageW(main, 436, CB_GETCOUNT, 0, 0);
    const auto previousAccessories = SendDlgItemMessageW(main, 471, CB_GETCOUNT, 0, 0);
    const bool wasCameraMode = app.CameraMode() != 0;
    const auto* previousModel = wasCameraMode ? nullptr : app.SelectedModel();
    // This refresh is the editor import that must switch the camera panel into
    // the model panel. The legacy LoadModelFile body runs the same transition
    // by hand (RebuildModelModePanelForImport + PostLanguageSweep + ...); the
    // history path publishes the state, so it has to reproduce every step here.
    // The token is consumed below, so remember the request first.
    const bool importedModelPanel = token.enterImportedModelPanel;
    // A successful import rebuilds the model panel below, but RefreshObjectLists
    // has already published the model-mode state by then, so the camera pivot
    // that the panel switch must compensate for has to be captured first.
    float importedPanelFocus[3] = {0.0f, 0.0f, 0.0f};
    bool hasImportedPanelFocus = false;
    if (importedModelPanel && app.CameraMode()) {
        ResolveFrameFocus(&app, static_cast<int>(app.CameraReferenceMode()), importedPanelFocus);
        hasImportedPanelFocus = true;
    }
    const auto result = scene_history_ui::RefreshObjectLists(app, selection, history.UndoCount() != 0, history.RedoCount() != 0);
    if (result != scene_history_ui::Result::Ok) {
        ScheduleUi(app);
        runtime_log::Write("PLUGIN_ABI object list refresh pending: %d", static_cast<int>(result));
        return false;
    }
    // The panel writers below (and the paint paths they invalidate) read the
    // selected model once the list reports model mode; a published list that
    // lost its model would fault there. Repair that pair before any panel write.
    if (!app.CameraMode() && app.SelectedModel() == nullptr) {
        app.CameraMode() = 1;
        app.SetSelectedModelSlot(0);
        app.MainModelComboSelection() = 0;
        app.EditMode() = ViewportEditMode::None;
    }
    // A removal that takes the edited model away returns the panel to camera
    // mode. The legacy 437 handler reaches the camera view through
    // ApplyModelComboSelection(0) -> RebuildCameraModePanel, but this refresh
    // publishes the lists itself and never runs that branch. Replay it: the
    // camera key at the current frame must own the viewport again, instead of
    // the deleted model's free-view yaw, distance and pan offsets staying put.
    // The token holds the mode captured before the removal; SafeSelection has
    // already repaired CameraMode by the time this refresh runs.
    if (!token.cameraMode && app.CameraMode() != 0 && app.Renderer())
        EnterCameraModePanelFromTopology(&app);
    // A later readout failure retries the lists, but must not reapply the camera key.
    if (importedModelPanel) {
        token.enterImportedModelPanel = false;
        if (selection.model && !app.CameraMode() && app.SelectedModel() == selection.model)
            RebuildModelModePanelForImport(&app,
                hasImportedPanelFocus ? importedPanelFocus : nullptr);
    }
    const bool modelCountChanged = previousModels != SendDlgItemMessageW(main, 436, CB_GETCOUNT, 0, 0);
    const bool modeChanged = wasCameraMode != bool(app.CameraMode());
    const bool modelChanged = !app.CameraMode() && app.SelectedModel() != previousModel;
    const bool topologyChanged = pendingUi == &app || modelCountChanged ||
        previousAccessories != SendDlgItemMessageW(main, 471, CB_GETCOUNT, 0, 0) ||
        modeChanged || modelChanged;
    // Deleting the edited model selects camera mode; no seek/evaluation or
    // registration handler is called. Remaining author poses/marks stay live.
    if (topologyChanged) {
        if (modelChanged) {
            PostLoadInit(app.SelectedModel());
            RefreshBoneModePanel(&app);
            // The legacy LoadModelFile body leaves the model panel's shadow
            // toggle checked after a load. PostLoadInit echoes the record's
            // toon flag instead, so an ordinary import would otherwise land on
            // a different panel state than the reference transition.
            if (importedModelPanel && app.SelectedModel() != nullptr)
                SendMessageA(GetDlgItem(main, panel::kShadowCheckbox), BM_SETCHECK, 1, 0);
        }
        PostModelReload2(&app);
        EnsureInterpChannelCombo(&app);
        RefreshModelModeCommands(&app);
        SetModelExtensionMenuEnabled(&app, !app.CameraMode() && app.SelectedModel() != nullptr);
        if (modeChanged || modelCountChanged) HandleWindowSize(&app);
    }
    // A second import changes the selected model while staying in model mode.
    // Build its timeline rows as well as refreshing camera-mode object labels.
    if (app.Renderer() && app.PanelDC() && (app.CameraMode() || importedModelPanel || modelChanged))
        PostLanguageSweep(&app);
    if (token.modelFreeView) {
        if (!app.CameraMode() && !app.state.followCameraEnabled &&
            selection.model && app.SelectedModel() == selection.model)
            token.modelFreeView->Restore(app);
        token.modelFreeView.reset();
    }
    EnableMenuItem(GetMenu(main), 249, MF_BYCOMMAND |
        (SendDlgItemMessageW(main, 471, CB_GETCOUNT, 0, 0) > 0 ? MF_ENABLED : MF_GRAYED));
    AccessoryReadout(app);
    if (!RefreshTimelineHistoryButtons(app)) {
        EnableWindow(GetDlgItem(main, panel::kUndoButton), history.UndoCount() != 0);
        EnableWindow(GetDlgItem(main, panel::kRedoButton), history.RedoCount() != 0);
    }
    if (app.CurveDC()) SelectionReeval(&app);
    InvalidateRect(main, nullptr, FALSE);
    RefreshBoundPoseReadout(app);
    RefreshBoundGlobalReadout(app);
    const bool audioReady = RefreshBoundAudioUi(app);
    RefreshBoundMorphReadout(app);
    curve_editor::NotifyOwnedChanged(main);
    if (audioReady && pendingUi == &app) { pendingUi = nullptr; hasPendingSelection = false; }
    return audioReady;
}
bool RefreshPublishedUi(MMDApp& app, SharedHistory& history, SelectionToken selection) noexcept {
    const auto result = Boundary([&]() -> MmsResult { return RefreshUi(app, history, selection) ? MMS_OK : MMS_E_FAILED; });
    if (result != MMS_OK) ScheduleUi(app, &selection);
    return result == MMS_OK;
}
int ResolveSelectedModel(MMDApp& app, HWND window) noexcept {
    const auto combo = GetDlgItem(window, panel::kMainComboModel);
    const auto row = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (row <= 0 || row > kModelSlotCount) return -1;
    const auto order = model_order::Project<kModelSlotCount>([&](std::size_t slot) noexcept {
        const auto* model = mdl::Mdl(app.ModelSlot(static_cast<int>(slot)));
        return model ? int(model->comboSelIndex) : -1;
    });
    return model_order::Resolve(order, static_cast<int>(row), SendMessageW(combo, CB_GETCOUNT, 0, 0),
        [&](std::size_t index) noexcept { return SendMessageW(combo, CB_GETITEMDATA, index, 0); });
}
class OrdinaryObjectMembership final : public HistoryChange {
    struct ModelCursor { unsigned slot; legacy_undo::Receipt receipt; };
    MMDApp& app_;
    SharedHistory& history_;
    const unsigned slot_;
    const void* const object_;
    const bool model_;
    SelectionToken before_;
    const bool removesForward_;
    const std::uint64_t scene_, epoch_, signedCursor_;
    const std::shared_ptr<HistoryChange> membership_;
    std::vector<ModelCursor> modelCursors_;
    native_mesh::LegacyObjectEffectsPtr retainedEffects_;

    bool CurrentJournal() const noexcept {
        return NativeObjectPublicationAuthorized(&app_) && NativeHistory(&app_) == &history_ &&
            app_.SceneGeneration() == scene_ && history_.NativeEpoch() == epoch_;
    }
    bool CurrentLegacyCursor() const noexcept {
        if (negative_frames::LegacyHistoryCursor(app_) != signedCursor_) return false;
        if (app_.CameraMode()) return true;
        const unsigned slot = app_.SelectedModelSlot();
        const auto* model = slot < kModelSlotCount ? mdl::Mdl(app_.ModelSlot(slot)) : nullptr;
        if (!model) return true;
        const auto cursor = std::find_if(modelCursors_.begin(), modelCursors_.end(),
            [slot](const ModelCursor& entry) { return entry.slot == slot; });
        if (cursor == modelCursors_.end()) return !model->undoDirty && !model->redoDirty;
        return legacy_undo::Matches(*model, cursor->receipt);
    }
    std::uint64_t WithOverhead(std::uint64_t bytes,
                               const native_mesh::LegacyObjectEffectsPtr& effects) const noexcept {
        return resource_budget::Collector::Sum(bytes, sizeof(*this) + 4 * sizeof(void*) +
            modelCursors_.capacity() * sizeof(ModelCursor) +
            (effects ? native_mesh::MeasureLegacyObjectEffects(*effects) : 0));
    }
    struct Candidate final : PreparedHistoryChange {
        OrdinaryObjectMembership& source;
        Operation& scope;
        const bool removing;
        const MmsObjectRef removed;
        std::unique_ptr<PreparedHistoryChange> membership;
        native_mesh::LegacyObjectEffectsPtr effects;
        Candidate(OrdinaryObjectMembership& owner, Operation& guard, bool remove,
            MmsObjectRef identity, std::unique_ptr<PreparedHistoryChange> inner,
            native_mesh::LegacyObjectEffectsPtr assignment)
            : source(owner), scope(guard), removing(remove), removed(identity),
              membership(std::move(inner)), effects(std::move(assignment)) {}
        bool IsCurrent() const noexcept override {
            return operation == &scope && source.CurrentJournal() &&
                source.CurrentLegacyCursor() && membership->IsCurrent();
        }
        void Publish() noexcept override {
            if (removing && source.model_ && source.removesForward_) {
                auto& app = source.app_;
                source.before_.modelFreeView.reset();
                if (!app.CameraMode() && !app.state.followCameraEnabled && app.SelectedModel() == source.object_)
                    source.before_.modelFreeView.emplace(app);
            }
            membership->Publish();
            if (removing) {
                source.retainedEffects_.swap(effects);
                scope.removedObject = removed;
            } else if (effects) {
                scope.restoredEffects = effects;
            }
            if (source.model_) {
                if (removing) {
                    scope.modelRemoved = true;
                    if (!source.removesForward_) {
                        scope.restoredModel = source.before_.model;
                        scope.restoreModelSelection = true;
                        scope.restoredCameraMode = source.before_.cameraMode;
                        if (source.before_.cameraMode) {
                            scope.restoredAccessoryScope = source.before_.scopeAccessory;
                            scope.restoredGlobalScope = source.before_.globalScope;
                        }
                    }
                } else {
                    scope.modelRestored = true;
                    if (!source.removesForward_) {
                        MmsObjectRef current{};
                        if (FindSceneObjectIdentity(source.object_, current)) {
                            scope.restoredModel = current.id;
                            scope.restoreModelSelection = true;
                        }
                    } else if (!source.before_.cameraMode && SceneObjectPresent(source.object_, source.before_.model)) {
                        scope.restoredModel = source.before_.model;
                        scope.restoreModelSelection = true;
                        scope.restoredModelView = source.before_.modelFreeView;
                    }
                }
                return;
            }
            if (removing) {
                if (!source.removesForward_) {
                    scope.restoredAccessory = source.before_.accessory;
                    scope.restoredAccessoryScope = source.before_.scopeAccessory;
                }
            } else {
                MmsObjectRef current{};
                if (FindSceneObjectIdentity(source.object_, current)) scope.restoredAccessory = current.id;
                if (source.removesForward_) {
                    scope.restoreAccessorySelection = SceneObjectPresent(source.object_, source.before_.accessory);
                    scope.restoredAccessoryScope = source.before_.scopeAccessory;
                }
            }
        }
        bool TargetRetainedBytes(std::uint64_t& out) const noexcept override {
            if (!membership->TargetRetainedBytes(out)) return false;
            out = source.WithOverhead(out, effects);
            return true;
        }
    };

public:
    OrdinaryObjectMembership(MMDApp& app, SharedHistory& history, unsigned slot,
        const void* object, bool model, SelectionToken before, bool removesForward,
        std::shared_ptr<HistoryChange> membership)
        : app_(app), history_(history), slot_(slot), object_(object), model_(model), before_(before), removesForward_(removesForward),
          scene_(app.SceneGeneration()), epoch_(history.NativeEpoch()),
          signedCursor_(negative_frames::LegacyHistoryCursor(app)), membership_(std::move(membership)) {}

    bool MatchesCurrentTimeline() const noexcept override {
        return NativeHistory(&app_) == &history_ && app_.SceneGeneration() == scene_ &&
            history_.NativeEpoch() == epoch_ && CurrentLegacyCursor();
    }
    MmsResult CaptureModelCursors() {
        // The undo button may be used after changing edit modes. Compare the
        // active private model ring at replay to the same history boundary.
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            const auto* pointer = app_.ModelSlot(slot);
            if (!pointer && model_ && !removesForward_ && slot == slot_)
                pointer = static_cast<const unsigned char*>(object_);
            const auto* model = mdl::Mdl(pointer);
            if (!model) continue;
            const auto receipt = legacy_undo::Capture(*model);
            if (!receipt) return MMS_E_NOT_READY;
            modelCursors_.push_back({slot, receipt});
        }
        return MMS_OK;
    }
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();
        if (!CurrentJournal()) return MMS_E_STALE;
        if (!CurrentLegacyCursor()) return MMS_E_CONFLICT;
        const bool removing = forward == removesForward_;
        MmsObjectRef removed{};
        const void* current = model_ ? static_cast<const void*>(app_.ModelSlot(slot_)) : app_.AccessorySlot(slot_);
        if (removing && (current != object_ || !FindSceneObjectIdentity(object_, removed))) return MMS_E_STALE;
        auto effects = retainedEffects_;
        if (removing) {
            const bool captured = model_
                ? native_mesh::CaptureLegacyObjectEffects(app_, *static_cast<const mdl::ModelRecord*>(object_), effects)
                : native_mesh::CaptureLegacyObjectEffects(app_, *static_cast<const mdl::AccessoryRecord*>(object_), effects);
            if (!captured) {
                operation->effectsCaptureFailed = true;
                return MMS_E_FAILED;
            }
        }
        std::unique_ptr<PreparedHistoryChange> prepared;
        if (auto result = membership_->Prepare(forward, prepared)) return result;
        if (!prepared) return MMS_E_FAILED;
        auto candidate = std::make_unique<Candidate>(*this, *operation, removing, removed, std::move(prepared), std::move(effects));
        if (!candidate->IsCurrent()) return MMS_E_STALE;
        out = std::move(candidate);
        return MMS_OK;
    }
    std::uint64_t RetainedBytes() const noexcept override { return WithOverhead(membership_->RetainedBytes(), retainedEffects_); }
};

void PublishObjectMembership(Operation& scope) noexcept {
    const auto& identity = scope.removedObject;
    if (scope.modelRemoved) negative_frames::ClearClipboard(&scope.app);
    if (identity.id.lo || identity.id.hi) PluginNotifyRetainedObjectRemoval(&scope.app, identity);
    if (identity.id.lo || identity.id.hi || scope.modelRestored ||
        scope.restoredAccessory.lo || scope.restoredAccessory.hi)
        InvalidateEffectCurrentObjectCache();
}

MmsResult CommitObjectRemoval(Operation& scope, SharedHistory& history, unsigned slot,
                              bool model, bool ordinary, const SelectionToken& selection,
                              bool deferUi = false, bool allowUnrecorded = false) {
    auto& app = scope.app;
    auto* removedModel = model ? app.ModelSlot(slot) : nullptr;
    const void* object = model ? static_cast<const void*>(removedModel) : app.AccessorySlot(slot);
    const auto removedIdentity = SceneObjectIdentity(object);
    auto retained = RetainSceneObject(app, model ? MMS_OBJECT_MODEL : MMS_OBJECT_ACCESSORY, slot);
    bool warnAboutBudget = false;
    bool withoutUndo = false;
    {
        Publication allow(scope);
        auto change = retained->CaptureRemoval();
        const auto unrecordedRemoval = allowUnrecorded ? change : nullptr;
        MmsResult admission = MMS_OK;
        if (ordinary) {
            auto before = selection;
            if (!model && !SceneObjectPresent(object, before.scopeAccessory)) before.scopeAccessory = {};
            auto removal = std::make_shared<OrdinaryObjectMembership>(
                app, history, slot, object, model, before, true, std::move(change));
            admission = removal->CaptureModelCursors();
            change = std::move(removal);
        }
        const auto label = model ? kModelObjectDeletionHistoryLabel : kAccessoryObjectDeletionHistoryLabel;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        SharedHistory::BudgetExceeded budget;
        if (admission == MMS_OK)
            admission = history.PrepareNative(label, std::move(change), transaction,
                SharedHistory::NativeIntent::ExplicitCommit, allowUnrecorded ? &budget : nullptr);
        // A removal whose undo record cannot be retained must still leave the
        // scene. Publish it as an unrecorded edit, exactly like an oversized
        // import: the byte budget reports limitBytes, while preparation can
        // also fail on its own native allocation or capacity check with
        // MMS_E_MEMORY and no budget figure.
        withoutUndo = allowUnrecorded && admission != MMS_OK &&
            (budget.limitBytes != 0 || admission == MMS_E_UNSUPPORTED ||
             admission == MMS_E_NOT_READY || admission == MMS_E_MEMORY);
        if (withoutUndo) {
            warnAboutBudget = budget.limitBytes != 0;
            admission = history.PrepareNative(label, unrecordedRemoval, transaction,
                SharedHistory::NativeIntent::UnrecordedEdit);
        }
        if (admission != MMS_OK) return admission;
        if (auto result = history.CommitNative(std::move(transaction))) return result;
        if (withoutUndo) {
            // The membership participant was dropped with the undo record, so
            // record the removal facts its Publish would have written before
            // any notification observes the new scene.
            scope.removedObject = removedIdentity;
            scope.modelRemoved = model;
            runtime_log::Write("OBJECT_DELETE without undo: history bytes required=%llu limit=%llu",
                budget.requiredBytes, budget.limitBytes);
        }
    }
    if (ordinary) {
        DiscardOrdinaryTimelineRedo(app, app.CameraMode() ? -1 : int(app.SelectedModelSlot()));
        if (removedModel && !app.CameraMode() && app.SelectedModelSlot() == slot) {
            auto& record = *mdl::Mdl(removedModel);
            record.undoState[1] = record.undoState[0];
            record.redoDirty = 0;
        }
        PublishObjectMembership(scope);
    }
    SafeSelection(app);
    app.SceneModified() = 1;
    app.RecordedFrameCountByte1() = 1;
    app.PhysicsResetPending() = 1;
    if (deferUi) ScheduleUi(app, &selection);
    else {
        RefreshPublishedUi(app, history, selection);
        if (ordinary) updates::RequestViewport(&app, false);
    }
    if (warnAboutBudget) background_save::SetStatus(&app, background_save::Status::ModelDeleteUndoBudgetExceeded);
    return MMS_OK;
}

bool TryDelete(MMDApp* app, HWND window, bool model, bool allowOrdinary = false) noexcept {
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app);
    const bool ordinary = !history && allowOrdinary;
    if (ordinary) history = NativeHistory(app);
    if (!history) {
        if (ordinary && !model) runtime_log::Write("PLUGIN_ABI accessory deletion refused: %d", MMS_E_NOT_READY);
        return ordinary && !model;
    }
    if (!Ready(*app) || EditorsOpen(*app) || NativeObjectUiPending(app)) return true;
    // Check callback/pending-transaction admission before displaying a modal.
    if (history->CheckNativeEdit() != MMS_OK) return true;
    const auto binding = BoundNativePoseGeneration(app);
    const auto epoch = history->NativeEpoch();
    const auto result = Boundary([&]() -> MmsResult {
        // The scene remains renderable while the user considers the deletion.
        Operation scope(*app, Operation::Mode::Lightweight);
        if (!ValidOrder(*app)) return MMS_E_STALE;
        for (int id : {436, 471, 449, 474, 450, 475, 434})
            if (!GetDlgItem(app->MainWindow(), id)) return MMS_E_NOT_READY;
        unsigned slot = kModelSlotCount;
        if (model) {
            const int resolved = ResolveSelectedModel(*app, window);
            if (resolved < 0) return MMS_E_STALE;
            slot = static_cast<unsigned>(resolved);
        } else {
            const auto selected = SendDlgItemMessageW(window, panel::kAccessoryCombo, CB_GETCURSEL, 0, 0);
            if (selected < 0) return MMS_E_NOT_FOUND;
            for (unsigned i = 0; i < kModelSlotCount; ++i) {
                const auto* accessory = app->AccessorySlot(i);
                if (accessory && accessory->order == selected) { slot = i; break; }
            }
        }
        if (slot == kModelSlotCount) return MMS_E_NOT_FOUND;
        const void* pointer = model ? static_cast<void*>(app->ModelSlot(slot)) : static_cast<void*>(app->AccessorySlot(slot));
        const auto identity = SceneObjectIdentity(pointer);
        const auto name = model ? text_encoding::ModelName(*mdl::Mdl(app->ModelSlot(slot)), UiUsesEnglishNames(app->EnglishUI())) :
            text_encoding::Display(app->AccessorySlot(slot)->name);
        const auto flags = MB_OKCANCEL | (app->FloatingWindow() ? MB_TOPMOST : 0);
        if (ShowUiMessage(app, window, model ? UiMessage::DeleteModelWithHistory : UiMessage::DeleteAccessoryWithHistory, flags, name.c_str()) != IDOK)
            return MMS_OK;
        if (model && ResolveSelectedModel(*app, window) != static_cast<int>(slot)) return MMS_E_STALE;
        if ((ordinary ? NativeHistory(app) : BoundNativePoseHistory(app)) != history ||
            BoundNativePoseGeneration(app) != binding || history->NativeEpoch() != epoch ||
            (ordinary && scope.ClosingRequested())) return MMS_E_STALE;
        if (!model) {
            const auto row = SendDlgItemMessageW(window, panel::kAccessoryCombo, CB_GETCURSEL, 0, 0);
            const auto* accessory = app->AccessorySlot(slot);
            if (!accessory || row == CB_ERR || row != accessory->order) return MMS_E_STALE;
        }
        const void* current = model ? static_cast<void*>(app->ModelSlot(slot)) : static_cast<void*>(app->AccessorySlot(slot));
        if (current != pointer || !SceneObjectPresent(pointer, identity.id) ||
            SceneObjectIdentity(pointer).generation != identity.generation || EditorsOpen(*app) || !ValidOrder(*app)) return MMS_E_STALE;
        PromoteOperationFull(scope);
        return CommitObjectRemoval(scope, *history, slot, model, ordinary, CaptureSelectionToken(*app),
            false, ordinary);
    });
    if (result != MMS_OK) runtime_log::Write("PLUGIN_ABI object deletion refused: %d", result);
    return true;
}
bool TryImport(MMDApp* app, const wchar_t* path, bool model, bool showInfo,
    MmsResult* ordinaryResult = nullptr, std::string* diagnostic = nullptr, MmsObjectRef* imported = nullptr,
    ModelImportInitializer initialize = nullptr, void* context = nullptr) noexcept {
    if (!app) return false;
    const bool pluginCall = imported != nullptr;
    auto* history = BoundNativePoseHistory(app);
    const bool ordinary = ordinaryResult && (!history || pluginCall);
    if (ordinary) history = NativeHistory(app);
    if (!history) return false;
    const auto result = Boundary([&]() -> MmsResult {
        if (!path) return MMS_E_ARGUMENT;
        if (model && !model_import::CanPrepare()) return MMS_E_NOT_READY;
        if (pluginCall && !app->WindowLayoutReady()) return MMS_E_NOT_READY;
        if (!Ready(*app, pluginCall) || EditorsOpen(*app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
        if (const auto status = history->CheckNativeEdit()) return status;
        // An insertion retains the existing scene objects and their GPU resources.
        Operation scope(*app, Operation::Mode::KeepViewport);
        if (!ValidOrder(*app) || !app->Renderer()) return MMS_E_NOT_READY;
        unsigned slot = kModelSlotCount, count = 0;
        for (unsigned i = 0; i < kModelSlotCount; ++i) {
            const void* object = model ? static_cast<void*>(app->ModelSlot(i)) : app->AccessorySlot(i);
            if (object) ++count;
            else if (slot == kModelSlotCount) slot = i;
        }
        if (slot == kModelSlotCount) return MMS_E_NOT_READY;
        wchar_t absolute[256]{};
        const auto length = GetFullPathNameW(path, 256, absolute, nullptr);
        if (!length || length >= 256) return MMS_E_ARGUMENT;
        import_texture_cache::Preparation texturePreparation(*app->Renderer());
        std::shared_ptr<import_texture_cache::Retained> textures;
        std::unique_ptr<import_texture_cache::Publication> texturePublication;
        std::shared_ptr<HistoryChange> change;
        void* pointer = nullptr;
        if (model) {
            if (!app->Physics()) return MMS_E_NOT_READY;
            auto privateScene = std::make_shared<history_physics::ImportScene>(*app->Physics());
            model_import::Prepared prepared;
            const auto loaded = model_import::Prepare(*app, absolute, showInfo, privateScene->Scene(), texturePreparation, prepared);
            if (loaded != model_import::Result::Ready) {
                if (loaded == model_import::Result::Memory) return MMS_E_MEMORY;
                if (loaded == model_import::Result::NotFound) return MMS_E_NOT_FOUND;
                if (loaded == model_import::Result::InvalidPath || loaded == model_import::Result::InvalidModel)
                    return MMS_E_ARGUMENT;
                return MMS_E_NOT_READY;
            }
            if (!pluginCall && !model_import::ShowMessages(app->MainWindow(), prepared.Messages())) return MMS_E_CANCELLED;
            auto& record = *mdl::Mdl(prepared.Object());
            record.comboSelIndex = record.comboSelIndex2 = static_cast<uint8_t>(count + 1);
            record.displayState = app->state.characterTransparentMode;
            if (initialize) {
                if (auto status = initialize(prepared.Object(), context)) return status;
            }
            auto physics = privateScene->Prepare();
            if (auto r = texturePreparation.Finish(textures, texturePublication)) return r;
            pointer = prepared.Object();
            change = RetainedSceneObject::ImportModel(*app, slot, prepared, privateScene,
                std::move(physics), std::move(textures), std::move(texturePublication));
        } else {
            accessory_import::Prepared prepared;
            const auto loaded = accessory_import::Prepare(*app, absolute, texturePreparation, prepared,
                static_cast<int>(slot), diagnostic);
            if (loaded != accessory_import::Result::Ready) {
                if (loaded == accessory_import::Result::NotFound) return MMS_E_NOT_FOUND;
                if (loaded == accessory_import::Result::InvalidPath || loaded == accessory_import::Result::InvalidVac ||
                    loaded == accessory_import::Result::InvalidMesh) return MMS_E_ARGUMENT;
                return loaded == accessory_import::Result::Memory ? MMS_E_MEMORY : MMS_E_NOT_READY;
            }
            prepared.Object()->order = static_cast<uint8_t>(count);
            if (auto r = texturePreparation.Finish(textures, texturePublication)) return r;
            pointer = prepared.Object();
            change = RetainedSceneObject::ImportAccessory(*app, slot, prepared, std::move(textures), std::move(texturePublication));
        }
        auto selection = CaptureSelectionToken(*app);
        const bool editorModel = model && ordinaryResult && !pluginCall;
        bool warnAboutBudget = false;
        {
            Publication allow(scope);
            const auto unrecordedImport = editorModel ? change : nullptr;
            MmsResult admission = MMS_OK;
            if (ordinary) {
                if (scope.ClosingRequested() || NativeHistory(app) != history) return MMS_E_STALE;
                auto insertion = std::make_shared<OrdinaryObjectMembership>(
                    *app, *history, slot, pointer, model, selection, false, std::move(change));
                admission = insertion->CaptureModelCursors();
                change = std::move(insertion);
            }
            const auto label = model ? kModelObjectImportHistoryLabel : kAccessoryObjectImportHistoryLabel;
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            SharedHistory::BudgetExceeded budget;
            if (admission == MMS_OK)
                admission = history->PrepareNative(label, std::move(change), transaction,
                    SharedHistory::NativeIntent::ExplicitCommit, editorModel ? &budget : nullptr);
            // A failure to retain the undo record must never refuse a model that
            // the private loader and the live publication can still present.
            // The byte budget always reports limitBytes; preparation can also
            // fail on its own native allocation or capacity check and report
            // MMS_E_MEMORY without a budget. Both drop the undo entry, keep the
            // earlier journal and publish the import unrecorded.
            const bool withoutUndo = editorModel && admission != MMS_OK &&
                (budget.limitBytes != 0 || admission == MMS_E_UNSUPPORTED ||
                 admission == MMS_E_NOT_READY || admission == MMS_E_MEMORY);
            if (withoutUndo) {
                warnAboutBudget = budget.limitBytes != 0;
                if (scope.ClosingRequested() || (ordinary && NativeHistory(app) != history)) return MMS_E_STALE;
                admission = history->PrepareNative(label, unrecordedImport, transaction, SharedHistory::NativeIntent::UnrecordedEdit);
            }
            if (admission != MMS_OK) return admission;
            if (auto r = history->CommitNative(std::move(transaction))) return r;
            if (withoutUndo) {
                scope.modelRestored = true;
                runtime_log::Write("MODEL_IMPORT without undo: history bytes required=%llu limit=%llu",
                    budget.requiredBytes, budget.limitBytes);
            }
        }
        const auto object = SceneObjectIdentity(pointer);
        const auto id = object.id;
        selection.enterImportedModelPanel = editorModel && selection.cameraMode;
        if (model) { selection.model = id; selection.cameraMode = false; app->EditMode() = ViewportEditMode::Bone; }
        else selection.accessory = id;
        if (ordinary) {
            DiscardOrdinaryTimelineRedo(*app, app->CameraMode() ? -1 : int(app->SelectedModelSlot()));
            PublishObjectMembership(scope);
        }
        app->SceneModified() = 1; app->RecordedFrameCountByte1() = 1; app->PhysicsResetPending() = 1;
        if (pluginCall) {
            *imported = object;
            ScheduleUi(*app, &selection);
        } else {
            RefreshPublishedUi(*app, *history, selection);
        }
        if (ordinary && (model || !pluginCall)) updates::RequestViewport(app, model);
        if (warnAboutBudget) background_save::SetStatus(app, background_save::Status::ModelImportUndoBudgetExceeded);
        return MMS_OK;
    });
    if (result != MMS_OK) runtime_log::Write("PLUGIN_ABI object import refused: %d", result);
    if (ordinaryResult) *ordinaryResult = result;
    return true;
}
}
bool NativeObjectOperationActive(const MMDApp* app) noexcept { return operation && &operation->app == app; }
bool NativeObjectPublicationAuthorized(const MMDApp* app) noexcept {
    return NativeObjectOperationActive(app) && operation->publishing;
}
bool NativeObjectUiPending(const MMDApp* app) noexcept { return pendingUi == app && app; }
void ForgetBoundObjectUi(const MMDApp* app) noexcept {
    if (pendingUi == app) { pendingUi = nullptr; hasPendingSelection = false; }
}
bool TryDeleteBoundModel(MMDApp* app, HWND window) noexcept { return TryDelete(app, window, true); }
bool TryDeleteBoundAccessory(MMDApp* app, HWND window) noexcept { return TryDelete(app, window, false); }
void DeleteAccessoryWithHistory(MMDApp* app, HWND window) noexcept { TryDelete(app, window, false, true); }
bool TryDeleteModelWithHistory(MMDApp* app, HWND window) noexcept { return TryDelete(app, window, true, true); }
static MmsResult RemoveObjectFromPlugin(MMDApp& app, MmsObjectRef object, bool model) noexcept {
    if ((!object.id.lo && !object.id.hi) || !object.generation) return MMS_E_ARGUMENT;
    auto* history = NativeHistory(&app);
    if (!history || !app.WindowLayoutReady()) return MMS_E_NOT_READY;
    if (!Ready(app, true) || EditorsOpen(app) || NativeObjectUiPending(&app)) return MMS_E_BUSY;
    if (const auto result = history->CheckNativeEdit()) return result;
    return Boundary([&]() -> MmsResult {
        Operation scope(app);
        if (scope.ClosingRequested() || NativeHistory(&app) != history || !ValidOrder(app)) return MMS_E_STALE;
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            MmsObjectRef current{};
            const void* target = model ? static_cast<const void*>(app.ModelSlot(slot)) : app.AccessorySlot(slot);
            if (target && FindSceneObjectIdentity(target, current) &&
                current.id.lo == object.id.lo && current.id.hi == object.id.hi && current.generation == object.generation)
                return CommitObjectRemoval(scope, *history, slot, model, true, CaptureSelectionToken(app), true);
        }
        return MMS_E_STALE;
    });
}
MmsResult RemoveAccessoryFromPlugin(MMDApp& app, MmsObjectRef object) noexcept { return RemoveObjectFromPlugin(app, object, false); }
MmsResult RemoveModelFromPlugin(MMDApp& app, MmsObjectRef object) noexcept { return RemoveObjectFromPlugin(app, object, true); }
bool TryImportBoundModel(MMDApp* app, const wchar_t* path, bool showInfo) noexcept { return TryImport(app, path, true, showInfo); }
bool TryImportModelWithHistory(MMDApp* app, const wchar_t* path, bool showInfo, MmsResult& result,
    ModelImportInitializer initialize, void* context) noexcept {
    const auto* extension = path ? std::wcsrchr(path, L'.') : nullptr;
    return extension && (!_wcsicmp(extension, L".pmd") || !_wcsicmp(extension, L".pmx")) &&
        model_import::CanPrepare() && TryImport(app, path, true, showInfo, &result, nullptr, nullptr, initialize, context);
}
bool TryImportBoundAccessory(MMDApp* app, const wchar_t* path) noexcept { return TryImport(app, path, false, false); }
MmsResult ImportAccessoryWithHistory(MMDApp* app, const wchar_t* path, std::string* diagnostic) noexcept {
    MmsResult result = MMS_E_NOT_READY;
    TryImport(app, path, false, false, &result, diagnostic);
    return result;
}
MmsResult ImportAccessoryFromPlugin(MMDApp& app, const wchar_t* path, MmsObjectRef& imported) noexcept {
    MmsResult result = MMS_E_NOT_READY;
    TryImport(&app, path, false, false, &result, nullptr, &imported);
    return result;
}
MmsResult ImportModelFromPlugin(MMDApp& app, const wchar_t* path, MmsObjectRef& imported) noexcept {
    MmsResult result = MMS_E_NOT_READY;
    TryImport(&app, path, true, false, &result, nullptr, &imported);
    return result;
}
namespace {
struct ModelSaveValidation {
    MMDApp& app;
    Operation& operation;
    NativeModelSourcePlan& plan;
    const unsigned slot;
    const unsigned cameraMode;
    bool Current() const noexcept {
        return !operation.ClosingRequested() && g_Block == &app &&
            app.SelectedModelSlot() == slot && app.CameraMode() == cameraMode &&
            app.SelectedModel() == plan.Object() && plan.IsCurrent();
    }
    static bool BeforeFilePublish(void* context) noexcept {
        auto& self = *static_cast<ModelSaveValidation*>(context);
        // Trusted read-only validation only. Never extend this authorization
        // across serialization, the file dialog or a third-party I/O hook.
        Publication authorized(self.operation);
        return self.Current();
    }
};
bool SaveEnhancedModelRoute(MMDApp* app, HWND window, const wchar_t* suppliedPath, bool fileDialog) noexcept {
    static thread_local bool active = false;
    if (active) return true;
    bool fileWritten = false;
    DWORD writeError = ERROR_SUCCESS;
    struct Active { bool& flag; explicit Active(bool& f) : flag(f) { flag = true; } ~Active() { flag = false; } } activeScope(active);
    const auto result = Boundary([&]() -> MmsResult {
        if (!app || g_Block != app || !Ready(*app, true) || EditorsOpen(*app) || !app->SelectedModel()) return MMS_E_BUSY;
        if (window != app->MainWindow() && window != app->FloatingWindow()) return MMS_E_ARGUMENT;
        const auto slot = app->SelectedModelSlot();
        const auto cameraMode = unsigned(app->CameraMode());
        NativeModelSourcePlan plan;
        if (const auto r = plan.Begin(*app, slot)) return r;
        auto* const history = plan.Journal();
        Operation operation(*app, Operation::Mode::Lightweight);
        ModelSaveValidation validation{*app, operation, plan, slot, cameraMode};
        std::array<wchar_t, 256> path{};
        if (fileDialog) {
            app->state.dialogFlags[12] = 1;
            app->state.enterKeyState = 1;
            const bool remember = (GetMenuState(GetMenu(window), 0x12d, MF_BYCOMMAND) & MF_CHECKED) != 0;
            const auto* base = remember ? app->DirModel() : app->ExeDir();
            const auto length = wcsnlen_s(base, 256);
            if (length == 256) return MMS_E_NOT_READY;
            std::wstring directory(base, length);
            if (!remember) {
                if (!directory.empty() && directory.back() != L'\\' && directory.back() != L'/') directory.push_back(L'\\');
                directory += L"UserFile\\Model";
            }
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog); dialog.hwndOwner = window;
            dialog.lpstrFilter = L"Polygon Model files(*.pmd)\0*.pmd\0All Files(*.*)\0*.*\0\0";
            dialog.lpstrFile = path.data(); dialog.nMaxFile = DWORD(path.size());
            dialog.nFilterIndex = 1; dialog.lpstrDefExt = L"pmd";
            dialog.lpstrInitialDir = directory.c_str();
            dialog.lpstrTitle = app->EnglishUI() ? L"save enhanced model" : L"拡張モデル保存";
            dialog.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (!GetUiSaveFileNameW(&dialog)) return CommDlgExtendedError() ? MMS_E_FAILED : MMS_OK;
            if (wcsnlen_s(path.data(), path.size()) == path.size()) return MMS_E_ARGUMENT;
            if (remember) {
                std::array<wchar_t, kPathFieldCapacity> selectedDirectory{};
                CopyDirPathW(app->DirModel(), ExtractDirFromPath(selectedDirectory.data(), path.data(), selectedDirectory.size()));
            }
        } else {
            if (!suppliedPath) return MMS_E_ARGUMENT;
            const auto length = wcsnlen_s(suppliedPath, path.size());
            if (!length || length == path.size()) return MMS_E_ARGUMENT;
            std::memcpy(path.data(), suppliedPath, (length + 1) * sizeof(wchar_t));
        }
        std::shared_ptr<HistoryChange> change;
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        std::unique_ptr<PreparedHistoryChange> unrecorded;
        {
            Publication authorized(operation);
            if (!validation.Current()) return MMS_E_STALE;
            if (const auto r = plan.Set(path.data())) return r;
            if (const auto r = plan.Take(change)) return r;
            if (change) {
                if (history) {
                    if (const auto r = history->PrepareNative("Save enhanced model source", change, transaction,
                        SharedHistory::NativeIntent::ExplicitCommit)) return r;
                } else {
                    if (auto* permission = plan.PermissionHistory())
                        if (const auto r = permission->CheckNativeEdit()) return r;
                    if (const auto r = change->Prepare(true, unrecorded)) return r;
                    if (!unrecorded || !unrecorded->IsCurrent()) return MMS_E_STALE;
                }
            }
        }
        const auto written = WriteEnhancedModelPmd(app, plan.Object(), path.data(),
            {&validation, ModelSaveValidation::BeforeFilePublish, true});
        writeError = GetLastError();
        if (written == EnhancedPmdWriteResult::SourceChanged) return MMS_E_STALE;
        if (written != EnhancedPmdWriteResult::Written) return MMS_E_FAILED;
        fileWritten = true;
        {
            Publication authorized(operation);
            if (!validation.Current()) return MMS_E_STALE;
            if (!change) return MMS_OK; // still wrote the file, kept redo and every path-tail byte
            if (history) {
                if (const auto r = history->CommitNative(std::move(transaction))) return r;
            } else {
                if (auto* permission = plan.PermissionHistory())
                    if (const auto r = permission->CheckNativeEdit()) return r;
                if (!unrecorded->IsCurrent()) return MMS_E_STALE;
                unrecorded->Publish();
            }
        }
        if (history) PublishBoundHistoryEffects(*app, *history, history->LastPublicationEffects(), false);
        else { app->SceneModified() = 1; app->RecordedFrameCountByte1() = 1; }
        return MMS_OK;
    });
    // All reservations and model guards have been released before modal error
    // reporting. A file is external output: never delete or re-export it to
    // disguise a refused final journal commit, or switch a later selection.
    if (result != MMS_OK) {
        runtime_log::Write("PLUGIN_ABI enhanced model save refused: %d fileWritten=%u writeError=%lu",
            result, unsigned(fileWritten), writeError);
        if (app && IsWindow(app->MainWindow())) {
            const unsigned language = app->EnglishUI() <= 2 ? app->EnglishUI() : 1;
            const wchar_t* saved[] = {
                L"モデルファイルは保存されましたが、プロジェクトの参照元を切り替えられませんでした。保存ファイルは保持されています。",
                L"The model file was saved, but the project source could not be switched. The saved file has been kept.",
                L"模型文件已保存，但工程来源未能切换。已保留保存的文件。"};
            const wchar_t* failed[] = {
                L"モデルの保存を完了できませんでした。プロジェクトの参照元は変更していません。",
                L"The model save could not be completed. The project source was not changed.",
                L"模型保存未能完成，工程来源未改变。"};
            MessageBoxW(app->MainWindow(), (fileWritten ? saved : failed)[language], L"PMD", MB_OK | MB_ICONERROR);
        }
    }
    return true;
}
}
bool TrySaveEnhancedModelDialog(MMDApp* app, HWND window) noexcept {
    return SaveEnhancedModelRoute(app, window, nullptr, true);
}
bool TrySaveBoundEnhancedModel(MMDApp* app, const wchar_t* path) noexcept {
    if (!app) return false;
    if (NativeObjectOperationActive(app)) return true;
    if (!BoundNativePoseHistory(app)) {
        // Keep the no-window/direct legacy writer, but never use the missing
        // migration binding as a way around a real Manager edit gate.
        if (auto* permission = NativeHistory(app)) {
            const auto r = Boundary([&] { return permission->CheckNativeEdit(); });
            if (r) { runtime_log::Write("PLUGIN_ABI direct model save refused: %d", r); return true; }
        }
        return false;
    }
    return SaveEnhancedModelRoute(app, app->MainWindow(), path, false);
}
bool BoundAccessorySettingsDialog(const MMDApp* app, HWND dialog) noexcept {
    return accessorySettings && &accessorySettings->app == app && accessorySettings->dialog == dialog &&
        NativeObjectOperationActive(app) && !NativeObjectPublicationAuthorized(app);
}
bool InitializeBoundAccessorySettings(MMDApp* app, HWND dialog, int& count) noexcept {
    if (!accessorySettings || &accessorySettings->app != app || accessorySettings->dialog ||
        !NativeObjectOperationActive(app) || GetParent(dialog) != app->MainWindow()) return false;
    accessorySettings->dialog = dialog;
    const auto result = Boundary([&]() -> MmsResult {
        std::array<mdl::AccessoryRecord*, kModelSlotCount> order{};
        count = 0;
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) if (auto* object = app->AccessorySlot(slot)) {
            if (object->order >= kModelSlotCount || order[object->order]) return MMS_E_STALE;
            order[object->order] = object; ++count;
        }
        if (!count || app->AccessoryOrderArray()) return MMS_E_NOT_READY;
        app->AccessoryOrderArray() = std::calloc(std::size_t(count), sizeof(mdl::AccessoryRecord*));
        if (!app->AccessoryOrderArray()) return MMS_E_MEMORY;
        auto** scratch = static_cast<mdl::AccessoryRecord**>(app->AccessoryOrderArray());
        const auto list = GetDlgItem(dialog, panel::kOrderListBox);
        for (int row = 0; row < count; ++row) {
            if (!order[row]) return MMS_E_STALE;
            scratch[row] = order[row];
            const auto text = text_encoding::Display(order[row]->name);
            if (SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str())) != row) return MMS_E_MEMORY;
        }
        if (!SetDlgItemInt(dialog, panel::kAccessoryOrderEdit, app->AccessoryRenderSplitOrder(), FALSE)) return MMS_E_FAILED;
        SendMessageW(list, LB_SETCURSEL, WPARAM(-1), 0);
        return MMS_OK;
    });
    if (result) accessorySettings->result = result;
    return result == MMS_OK;
}
bool AcceptBoundAccessorySettings(MMDApp* app, HWND dialog) noexcept {
    if (!BoundNativePoseHistory(app)) return false;
    if (!BoundAccessorySettingsDialog(app, dialog)) { EndDialog(dialog, IDCANCEL); return true; }
    accessorySettings->result = accessorySettings->plan.ReadDialog(dialog);
    EndDialog(dialog, accessorySettings->result == MMS_OK ? 1 : IDCANCEL);
    return true;
}
bool TryEditBoundAccessorySettings(MMDApp* app) noexcept {
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app); if (!history) return false;
    if (!Ready(*app) || EditorsOpen(*app) || NativeObjectUiPending(app) || accessorySettings) return true;
    if (history->CheckNativeEdit() != MMS_OK) return true;
    const auto result = Boundary([&]() -> MmsResult {
        Operation scope(*app); AccessorySettingsSession session{*app};
        if (auto r = session.plan.Begin(*app)) return r;
        const auto selection = CaptureSelectionToken(*app);
        accessorySettings = &session;
        struct Cleanup {
            MMDApp& app;
            ~Cleanup() { accessorySettings = nullptr; std::free(app.AccessoryOrderArray()); app.AccessoryOrderArray() = nullptr; }
        } cleanup{*app};
        const auto response = UiDialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() ? 0x293 : 0x273), app->MainWindow(), AccessorySettingsDlgProc, 0);
        // Scratch data is no longer an active editor when entering the journal.
        std::free(app->AccessoryOrderArray()); app->AccessoryOrderArray() = nullptr;
        accessorySettings = nullptr;
        if (response == -1) return MMS_E_FAILED;
        if (response != 1) return session.result == MMS_E_CANCELLED ? MMS_OK : session.result;
        if (session.result != MMS_OK) return session.result;
        std::shared_ptr<HistoryChange> change;
        if (auto r = session.plan.Take(change)) return r;
        if (!change) return MMS_OK;
        {
            Publication allow(scope);
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            if (auto r = history->PrepareNative("Accessory settings", std::move(change), transaction)) return r;
            if (auto r = history->CommitNative(std::move(transaction))) return r;
        }
        app->SceneModified() = 1;
        RefreshPublishedUi(*app, *history, selection);
        return MMS_OK;
    });
    if (result != MMS_OK) runtime_log::Write("PLUGIN_ABI accessory settings refused: %d", result);
    return true;
}
bool RefreshBoundObjectUi(MMDApp& app, SharedHistory& history) noexcept {
    if (!Ready(app)) return false;
    return Boundary([&]() -> MmsResult {
        Operation scope(app);
        const auto selection = pendingUi == &app && hasPendingSelection ? pendingSelection : CaptureSelectionToken(app);
        return RefreshPublishedUi(app, history, selection) ? MMS_OK : MMS_E_FAILED;
    }) == MMS_OK;
}
bool RefreshBoundHistoryUi(MMDApp& app, SharedHistory& history, HistoryEffects effects) noexcept {
    // Also consumes picture-only publications, including the deferred plugin
    // history path that deliberately skips the scene/readout consumer.
    if (!RefreshBoundPictureUi(app)) return false;
    // The scene/readout mask keeps the original full object, list and readout
    // consumer exactly once. It owns its Ready guard, Operation and selection
    // retry; a refusal stays retryable by the host's existing queue.
    if (HasHistoryEffect(effects, HistoryEffects::SceneReadout)) {
        if (!RefreshBoundObjectUi(app, history)) return false;
        // The old full refresh only invalidates its controls, so a publication
        // that also froze the viewport bit still needs the drawing-only request.
        // It never evaluates, seeks, or marks project physics/dirty state.
        // Refusal only retains the UI obligation; the journal already succeeded.
        if (HasHistoryEffect(effects, HistoryEffects::Viewport))
            return Boundary([&]() -> MmsResult {
                updates::RequestViewport(&app, false);
                return MMS_OK;
            }) == MMS_OK;
        return true;
    }
    // Every other mask only updates the journal controls and, for Viewport,
    // asks for a drawing-only render. It must not scan objects, read pose,
    // global, audio, morph or curve state, repair selection or run the frame
    // driver; a saved scene must stay clean after an old deferred request.
    if (!Ready(app)) return false;
    return Boundary([&]() -> MmsResult {
        Operation scope(app, Operation::Mode::Lightweight);
        const auto main = app.MainWindow();
        if (!main) return MMS_E_NOT_READY;
        if (!SetHistoryButtons(app, history)) return MMS_E_NOT_READY;
        if (HasHistoryEffect(effects, HistoryEffects::Viewport)) updates::RequestViewport(&app, false);
        return MMS_OK;
    }) == MMS_OK;
}
MmsResult CommitBoundModelOrder(MMDApp& app, SharedHistory& history,
    std::shared_ptr<HistoryChange> change, bool calculate) noexcept {
    if (!change) return MMS_OK;
    auto* bound = BoundNativePoseHistory(&app);
    const bool sameHistory = bound ? (bound == &history) : (NativeHistory(&app) == &history);
    if (!sameHistory || !Ready(app) || EditorsOpen(app) || NativeObjectUiPending(&app)) return MMS_E_BUSY;
    if (!ValidOrder(app, true)) return MMS_E_STALE;
    if (const auto result = history.CheckNativeEdit()) return result;
    return Boundary([&]() -> MmsResult {
        Operation scope(app);
        const auto selection = CaptureSelectionToken(app);
        if (!ValidOrder(app, true)) return MMS_E_STALE;
        {
            Publication allow(scope);
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            if (auto result = history.PrepareNative(calculate ? kModelCalcOrderHistoryLabel : kModelDrawOrderHistoryLabel,
                    std::move(change), transaction, SharedHistory::NativeIntent::ExplicitCommit)) return result;
            if (auto result = history.CommitNative(std::move(transaction))) return result;
        }
        app.SceneModified() = 1;
        if (!calculate) InvalidateEffectCurrentObjectCache();
        RefreshPublishedUi(app, history, selection);
        return MMS_OK;
    });
}
MmsResult RunBoundObjectHistory(MMDApp& app, SharedHistory& history, bool redo, bool deferUi) noexcept {
    if (!Ready(app, deferUi) || EditorsOpen(app) || NativeObjectUiPending(&app)) return MMS_E_BUSY;
    return Boundary([&]() -> MmsResult {
        // The lightweight guard exists before any UI read: operation identity,
        // the original input/close subclass and the input rejection gate only.
        // A pure Viewport or None traversal must not create ScopedSceneMutation
        // or toggle top-level windows: scene mutation sets MessageSeen, while
        // window enable messages can schedule extra viewport requests.
        Operation scope(app, Operation::Mode::Lightweight);
        // Read the frozen preview of the node this traversal would publish before
        // any message-pumping UI call. The preview authorizes nothing; the final
        // result below always uses the successful publication's frozen mask.
        const auto nextEffects = history.NextPublicationEffects(redo);
        const bool capturedScene = HasHistoryEffect(nextEffects, HistoryEffects::SceneReadout);
        // A renderer-only node must not allocate a pending-edit draft, capture a
        // selection token, scan objects or repair selection. Only the full
        // scene/readout consumer keeps those steps.
        std::unique_ptr<ScopedFollowReadoutDrafts> drafts;
        SelectionToken selection{};
        std::array<const void*, kModelSlotCount * 2> objects{};
        std::array<std::uint8_t, kModelSlotCount> modelDrawOrder{};
        struct AccessoryUi { std::uint8_t order = 0; std::array<char, 100> name{}; };
        std::array<AccessoryUi, kModelSlotCount> accessoryUi{};
        std::int32_t split = 0;
        std::uint64_t namesUiRevision = 0;
        if (capturedScene) {
            // Only the old All/SceneReadout path keeps the legacy UI lock and
            // scene mutation; it is established before the draft capture below.
            PromoteOperationFull(scope);
            // A pending draft may need storage. Capture it before the journal
            // publishes, so failure cannot hide a successfully applied traversal.
            drafts = std::make_unique<ScopedFollowReadoutDrafts>(app);
            selection = CaptureSelectionToken(app);
            split = app.AccessoryRenderSplitOrder();
            namesUiRevision = NativeModelNamesUiRevision();
            for (unsigned i = 0; i < kModelSlotCount; ++i) {
                objects[i] = app.ModelSlot(i); objects[i + kModelSlotCount] = app.AccessorySlot(i);
                if (const auto* model = mdl::Mdl(app.ModelSlot(i))) modelDrawOrder[i] = model->comboSelIndex;
                if (const auto* a = app.AccessorySlot(i)) {
                    accessoryUi[i].order = a->order;
                    std::memcpy(accessoryUi[i].name.data(), a->name, sizeof a->name);
                }
            }
        }
        {
            Publication allow(scope);
            if (auto result = history.History(redo)) return result;
        }
        PublishObjectMembership(scope);
        if (scope.restoreModelSelection) {
            selection.model = scope.restoredModel;
            selection.cameraMode = scope.restoredCameraMode;
            selection.modelFreeView = scope.restoredModelView;
            if (scope.restoredGlobalScope) {
                selection.globalScope = *scope.restoredGlobalScope;
                selection.scopeAccessory = scope.restoredAccessoryScope;
            }
        }
        if (scope.restoreAccessorySelection && (scope.restoredAccessory.lo || scope.restoredAccessory.hi))
            selection.accessory = scope.restoredAccessory;
        if (scope.restoredAccessoryScope.lo || scope.restoredAccessoryScope.hi)
            selection.scopeAccessory = scope.restoredAccessoryScope;
        // The traversed node's frozen mask is authoritative for this refresh. The
        // preview only bounded the pre-publication capture; Last must win here so
        // an older pending All is never replaced by a later Viewport-only peek.
        const auto effects = history.LastPublicationEffects();
        const bool scenePath = HasHistoryEffect(effects, HistoryEffects::SceneReadout);
        bool changedObjects = false, changedLists = false;
        if (scenePath) {
            if (capturedScene) {
                for (unsigned i = 0; i < kModelSlotCount; ++i)
                    changedObjects = changedObjects || objects[i] != app.ModelSlot(i) || objects[i + kModelSlotCount] != app.AccessorySlot(i);
                changedLists = changedObjects || split != app.AccessoryRenderSplitOrder() ||
                    namesUiRevision != NativeModelNamesUiRevision();
                for (unsigned i = 0; i < kModelSlotCount && !changedLists; ++i)
                    if (const auto* model = mdl::Mdl(app.ModelSlot(i))) changedLists = model->comboSelIndex != modelDrawOrder[i];
                for (unsigned i = 0; i < kModelSlotCount && !changedLists; ++i) if (const auto* a = app.AccessorySlot(i))
                    changedLists = a->order != accessoryUi[i].order || std::memcmp(a->name, accessoryUi[i].name.data(), sizeof a->name);
            } else {
                // The frozen preview reports All when it cannot preview, so this
                // is only a defensive fallback: refresh the full consumer rather
                // than skipping a scene readout the publication really needed.
                changedObjects = changedLists = true;
            }
            if (changedObjects) SafeSelection(app);
        }
        if (deferUi) {
            // The plugin host applies project scalars and queues the mask itself.
            // Make native selection safe now, but leave every control update to
            // the host's deferred publication notification.
            if (scenePath && changedLists) ScheduleUi(app, &selection);
            return MMS_OK;
        }
        // A committed history must not be reported as failed because a control
        // write failed: the publisher queues its own UI retry at the safe point.
        PublishBoundHistoryEffects(app, history, effects, history.LastPublicationRequiresPhysicsReset());
        if (!scenePath) return MMS_OK;
        if (changedLists) RefreshPublishedUi(app, history, selection);
        else {
            // The journal already published its local track evaluation.
            // Refresh values without seeking, while Operation still blocks
            // control notifications from starting another scene edit.
            RefreshBoundGlobalReadout(app);
            if (!RefreshBoundAudioUi(app)) ScheduleUi(app, &selection);
            RefreshBoundMorphReadout(app);
            const auto notified = Boundary([&]() -> MmsResult {
                curve_editor::NotifyOwnedChanged(app.MainWindow()); return MMS_OK;
            });
            // A pending-source allocation must not turn an applied undo
            // into a failed command that a caller could repeat.
            if (notified != MMS_OK) ScheduleUi(app, &selection);
        }
        return MMS_OK;
    });
}
}
#endif
