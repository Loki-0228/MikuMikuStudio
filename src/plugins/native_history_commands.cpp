#include "native_history_commands.hpp"
#include "local_pose_host.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_audio_history.hpp"
#include "native_pose_scope.hpp"
#include "native_pose_axis.hpp"
#include "native_model_outline_ui.hpp"
#include "native_object_commands.hpp"
#include "native_accessory_parent_history.hpp"
#include "native_picture_history.hpp"
#include "native_camera_follow_ui.hpp"
#include "native_morph_commands.hpp"
#include "native_global_commands.hpp"
#include "history_runtime.hpp"
#include "../animation/negative_history.hpp"
#include "legacy_scene_history.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/update_coordinator.hpp"

namespace mikumikustudio {
void RefreshFrameLineViews(MMDApp*);
void PaintTimelineKeys(MMDApp*);
}

namespace mikumikustudio::plugins {
namespace {
bool RefreshesTimelineKeys(HistoryKind kind) noexcept {
    return kind == HistoryKind::ModelKeys || kind == HistoryKind::GlobalKeys || kind == HistoryKind::PluginMotion;
}

class OrdinaryTimelineChange final : public HistoryChange,
    public std::enable_shared_from_this<OrdinaryTimelineChange> {
    MMDApp& app_;
    SharedHistory& history_;
    const int slot_;
    const unsigned char* const model_;
    const std::uint64_t scene_, epoch_, signedCursor_;
    const legacy_undo::Receipt modelCursor_;
    void* const allowedCapture_;
    std::shared_ptr<HistoryChange> change_;

    bool CurrentScene() const noexcept {
        return NativeHistory(&app_) == &history_ && app_.SceneGeneration() == scene_ &&
            history_.NativeEpoch() == epoch_ && (slot_ < 0 || app_.ModelSlot(slot_) == model_);
    }
    bool CurrentTimeline() const noexcept {
        if (negative_frames::LegacyHistoryCursor(app_) != signedCursor_) return false;
        if (slot_ < 0) return app_.CameraMode() != 0;
        return !app_.CameraMode() && app_.SelectedModelSlot() == unsigned(slot_) &&
            legacy_undo::Matches(*mdl::Mdl(model_), modelCursor_);
    }
    static std::uint64_t WithGuardBytes(std::uint64_t bytes) noexcept {
        constexpr auto extra = sizeof(OrdinaryTimelineChange) + 4 * sizeof(void*);
        return bytes > UINT64_MAX - extra ? UINT64_MAX : bytes + extra;
    }

    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<OrdinaryTimelineChange> source;
        std::unique_ptr<PreparedHistoryChange> change;
        Candidate(std::shared_ptr<OrdinaryTimelineChange> guard, std::unique_ptr<PreparedHistoryChange> inner)
            : source(std::move(guard)), change(std::move(inner)) {}
        bool IsCurrent() const noexcept override {
            return source->CurrentScene() && source->CurrentTimeline() && change->IsCurrent();
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            PublishValidated();
        }
        void PublishValidated() noexcept override {
            change->PublishValidated();
        }
        bool TargetRetainedBytes(std::uint64_t& out) const noexcept override {
            if (!change->TargetRetainedBytes(out)) return false;
            out = WithGuardBytes(out);
            return true;
        }
    };

    MmsResult PrepareChange(bool forward, SharedHistory* journal, bool record,
        std::unique_ptr<PreparedHistoryChange>& out) {
        out.reset();
        if (!CurrentScene()) return MMS_E_STALE;
        if (!CurrentTimeline()) return MMS_E_CONFLICT;
        if (!OrdinaryPluginSceneEditReady(app_, !journal, journal ? allowedCapture_ : nullptr)) return MMS_E_BUSY;
        std::unique_ptr<PreparedHistoryChange> prepared;
        const auto result = journal ? change_->PrepareInitial(*journal, record, prepared)
                                    : change_->Prepare(forward, prepared);
        if (result) return result;
        if (!prepared) return MMS_E_FAILED;
        // Each timeline participant validates its candidate before returning.
        // Recheck the outer scene and cursor that it did not own.
        if (!CurrentScene() || !CurrentTimeline()) return MMS_E_STALE;
        out = std::make_unique<Candidate>(shared_from_this(), std::move(prepared));
        return MMS_OK;
    }

public:
    OrdinaryTimelineChange(MMDApp& app, SharedHistory& history, int slot, legacy_undo::Receipt modelCursor,
        std::shared_ptr<HistoryChange> change, void* allowedCapture = nullptr)
        : app_(app), history_(history), slot_(slot), model_(slot < 0 ? nullptr : app.ModelSlot(slot)),
          scene_(app.SceneGeneration()), epoch_(history.NativeEpoch()), signedCursor_(negative_frames::LegacyHistoryCursor(app)),
          modelCursor_(modelCursor), allowedCapture_(allowedCapture), change_(std::move(change)) {}
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareChange(forward, nullptr, true, out);
    }
    MmsResult PrepareInitial(SharedHistory& journal, bool record, std::unique_ptr<PreparedHistoryChange>& out) override {
        if (&journal != &history_) return MMS_E_STALE;
        return PrepareChange(true, &journal, record, out);
    }
    std::uint64_t RetainedBytes() const noexcept override { return WithGuardBytes(change_->RetainedBytes()); }
    bool MatchesCurrentTimeline() const noexcept override { return CurrentScene() && CurrentTimeline(); }
    bool RequiresPhysicsReset() const noexcept override { return change_->RequiresPhysicsReset(); }
    HistoryEffects Effects() const noexcept override { return change_->Effects(); }
};

// Plugin transactions can span multiple model slots, or contain only serializer
// bytes. Either way, pin their place relative to all live legacy undo cursors.
class PluginTimelineChange final : public HistoryChange {
    struct ModelCursor { unsigned slot; legacy_undo::Receipt receipt; };
    MMDApp& app_;
    SharedHistory& history_;
    const std::uint64_t scene_, epoch_, signedCursor_;
    std::vector<ModelCursor> models_;
    std::shared_ptr<HistoryChange> inner_;

    std::uint64_t Charge(std::uint64_t inner) const noexcept {
        const auto own = sizeof(*this) + 4 * sizeof(void*) + models_.capacity() * sizeof(ModelCursor);
        return inner > UINT64_MAX - own ? UINT64_MAX : inner + own;
    }
    struct Candidate final : PreparedHistoryChange {
        PluginTimelineChange& owner;
        std::unique_ptr<PreparedHistoryChange> inner;
        const bool initial;
        Candidate(PluginTimelineChange& c, std::unique_ptr<PreparedHistoryChange> next, bool first)
            : owner(c), inner(std::move(next)), initial(first) {}
        bool IsCurrent() const noexcept override {
            return owner.MatchesCurrentTimeline() && (!inner || inner->IsCurrent());
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            PublishValidated();
        }
        void PublishValidated() noexcept override {
            if (inner) inner->PublishValidated();
            if (!initial) return;
            negative_frames::DiscardLegacyRedo(owner.app_);
            for (const auto& entry : owner.models_) {
                auto* model = mdl::Mdl(owner.app_.ModelSlot(entry.slot));
                if (model && legacy_undo::Matches(*model, entry.receipt)) {
                    model->undoState[1] = model->undoState[0];
                    model->redoDirty = 0;
                }
            }
        }
        bool TargetRetainedBytes(std::uint64_t& out) const noexcept override {
            if (!inner || !inner->TargetRetainedBytes(out)) return false;
            out = owner.Charge(out);
            return true;
        }
    };
    MmsResult PrepareChange(bool forward, SharedHistory* initial, bool retain,
                            std::unique_ptr<PreparedHistoryChange>& out) {
        if (!MatchesCurrentTimeline()) return MMS_E_CONFLICT;
        std::unique_ptr<PreparedHistoryChange> prepared;
        if (inner_) {
            const auto status = initial ? inner_->PrepareInitial(*initial, retain, prepared)
                                        : inner_->Prepare(forward, prepared);
            if (status) return status;
            if (!prepared) return MMS_E_FAILED;
        }
        out = std::make_unique<Candidate>(*this, std::move(prepared), initial != nullptr);
        return MMS_OK;
    }
public:
    PluginTimelineChange(MMDApp& app, SharedHistory& history, std::shared_ptr<HistoryChange> inner)
        : app_(app), history_(history), scene_(app.SceneGeneration()), epoch_(history.NativeEpoch()),
          signedCursor_(negative_frames::LegacyHistoryCursor(app)), inner_(std::move(inner)) {}
    MmsResult CaptureCursors() {
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            if (const auto* model = mdl::Mdl(app_.ModelSlot(slot))) {
                const auto receipt = legacy_undo::Capture(*model);
                if (!receipt) return MMS_E_NOT_READY;
                models_.push_back({slot, receipt});
            }
        }
        return MMS_OK;
    }
    bool MatchesCurrentTimeline() const noexcept override {
        if (NativeHistory(&app_) != &history_ || app_.SceneGeneration() != scene_ ||
            history_.NativeEpoch() != epoch_ || negative_frames::LegacyHistoryCursor(app_) != signedCursor_)
            return false;
        for (const auto& entry : models_) {
            const auto* model = mdl::Mdl(app_.ModelSlot(entry.slot));
            if (!model || !legacy_undo::Matches(*model, entry.receipt)) return false;
        }
        return !inner_ || inner_->MatchesCurrentTimeline();
    }
    bool AllowsLegacyTraversal(int modelSlot) const noexcept override {
        if (modelSlot < 0) return negative_frames::LegacyHistoryCursor(app_) != signedCursor_;
        for (const auto& entry : models_) {
            if (entry.slot != static_cast<unsigned>(modelSlot)) continue;
            const auto* model = mdl::Mdl(app_.ModelSlot(entry.slot));
            return model && !legacy_undo::Matches(*model, entry.receipt);
        }
        return true;
    }
    bool RequiresPhysicsReset() const noexcept override { return !inner_ || inner_->RequiresPhysicsReset(); }
    HistoryEffects Effects() const noexcept override { return inner_ ? inner_->Effects() : HistoryEffects::None; }
    std::uint64_t RetainedBytes() const noexcept override { return Charge(inner_ ? inner_->RetainedBytes() : 0); }
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareChange(forward, nullptr, true, out);
    }
    MmsResult PrepareInitial(SharedHistory& history, bool retain, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareChange(true, &history, retain, out);
    }
};
}

// A plugin can address a model outside the active panel. Use the same
// cursor checks as a motion transaction, including legacy undo traversal.
MmsResult GuardPluginPoseChange(MMDApp& app, SharedHistory& history, std::shared_ptr<HistoryChange>& change) {
    auto guard = std::make_shared<PluginTimelineChange>(app,history,change);
    if (auto result = guard->CaptureCursors()) return result;
    change = std::move(guard);
    return MMS_OK;
}

MmsResult ReserveOrdinaryPluginHistory(MMDApp& app, SharedHistory& history,
    std::shared_ptr<const EditRecord> input, std::unique_ptr<EditPublication>& out) noexcept {
    if (!input || (!input->native && input->before.empty())) return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        auto change = std::make_shared<PluginTimelineChange>(app, history, input->native);
        if (auto result = change->CaptureCursors()) return result;
        return history.ReservePlugin(std::move(input), std::move(change), out);
    });
}

MmsResult GuardOrdinaryTimelineChange(MMDApp& app, SharedHistory& history, int modelSlot,
    std::shared_ptr<HistoryChange>& change, void* allowedCapture) noexcept {
    if (!change || modelSlot < -1 || modelSlot >= int(kModelSlotCount)) return MMS_E_ARGUMENT;
    legacy_undo::Receipt receipt;
    if (modelSlot >= 0) {
        const auto* model = mdl::Mdl(app.ModelSlot(modelSlot));
        if (!model) return MMS_E_STALE;
        receipt = legacy_undo::Capture(*model);
        if (!receipt) return MMS_E_NOT_READY;
    }
    return Boundary([&]() -> MmsResult {
        change = std::make_shared<OrdinaryTimelineChange>(app, history, modelSlot, receipt, change, allowedCapture);
        return MMS_OK;
    });
}

void DiscardOrdinaryTimelineRedo(MMDApp& app, int modelSlot) noexcept {
    negative_frames::DiscardLegacyRedo(app);
    if (modelSlot < 0 || modelSlot >= int(kModelSlotCount)) return;
    if (auto* model = mdl::Mdl(app.ModelSlot(modelSlot))) {
        model->undoState[1] = model->undoState[0];
        model->redoDirty = 0;
    }
}

namespace {
enum class OrdinaryRoute { None, Shared, Negative, ModelRing };

bool AppliesToSelection(HistoryKind kind, bool camera) noexcept {
    switch (kind) {
    case HistoryKind::BoundOnly: return false;
    case HistoryKind::Model: case HistoryKind::ModelKeys: case HistoryKind::ModelFrameLine: return !camera;
    case HistoryKind::Global: case HistoryKind::GlobalKeys: case HistoryKind::GlobalFrameLine:
    case HistoryKind::Environment: return camera;
    case HistoryKind::PluginMotion: case HistoryKind::PluginState: case HistoryKind::SceneObject:
    case HistoryKind::Scene: case HistoryKind::AccessoryParent: return true;
    }
    return false;
}
OrdinaryRoute NextOrdinaryRoute(MMDApp& app, const SharedHistory& history, bool redo) noexcept {
    if (AppliesToSelection(history.NextKind(redo), app.CameraMode() != 0) && history.NextMatchesCurrentTimeline(redo))
        return OrdinaryRoute::Shared;
    if (history.NextAllowsLegacyTraversal(redo, -1) && negative_frames::CanTraverseLegacyHistory(app, redo))
        return OrdinaryRoute::Negative;
    const unsigned slot = app.SelectedModelSlot();
    if (!app.CameraMode() && slot < kModelSlotCount && history.NextAllowsLegacyTraversal(redo, int(slot))) {
        const auto* model = mdl::Mdl(app.ModelSlot(slot));
        if (model && (redo ? model->redoDirty : model->undoDirty)) return OrdinaryRoute::ModelRing;
    }
    return OrdinaryRoute::None;
}
}

bool SetHistoryButtons(MMDApp& app, const SharedHistory& history) noexcept {
    const auto window = app.MainWindow();
    const auto undo = GetDlgItem(window, panel::kUndoButton);
    const auto redo = GetDlgItem(window, panel::kRedoButton);
    if (!undo || !redo) return false;
    const bool ordinary = !BoundNativePoseHistory(&app) && NativeHistory(&app) == &history;
    const bool canUndo = ordinary ? NextOrdinaryRoute(app, history, false) != OrdinaryRoute::None : history.UndoCount() != 0;
    const bool canRedo = ordinary ? NextOrdinaryRoute(app, history, true) != OrdinaryRoute::None : history.RedoCount() != 0;
    EnableWindow(undo, canUndo);
    EnableWindow(redo, canRedo);
    return true;
}

MmsResult CheckOrdinarySharedTraversal(MMDApp& app, const SharedHistory& history, bool redo) noexcept {
    if (NextOrdinaryRoute(app, history, redo) == OrdinaryRoute::Shared) return MMS_OK;
    return (redo ? history.RedoCount() : history.UndoCount()) ? MMS_E_CONFLICT : MMS_E_NOT_FOUND;
}

bool RefreshTimelineHistoryButtons(MMDApp& app) noexcept {
    const auto* bound = BoundNativePoseHistory(&app);
    const auto* history = bound ? bound : NativeHistory(&app);
    if (!history) return false;
    if (!bound) negative_frames::RefreshControls(&app);
    return SetHistoryButtons(app, *history);
}

void RefreshTimelineKeyUi(MMDApp& app) {
    if (!app.MainWindow() || !app.Renderer() || !app.PanelDC()) return;
    PaintTimelineKeys(&app);
    SelectionReeval(&app);
}

void RefreshBoundPoseReadout(MMDApp& app) noexcept {
    // PostViewRefresh assumes a valid selected model/bone in model mode.
    // A common undo may instead affect another model, or run in camera mode.
    bool canRead = app.CameraMode() != 0;
    bool pendingScale = false;
    if (!canRead && app.SelectedModelSlot() < kModelSlotCount) {
        const auto* raw = app.SelectedModel();
        const auto* model = mdl::Mdl(raw);
        const int bone = model ? BoneReadoutIndex(*model) : -1;
        canRead = model && (bone < 0 || (model->boneTable && static_cast<unsigned>(bone) < model->boneCount));
        // Computing a scaled readout can install pending transforms. Ordinary
        // rotation edits still need current angles for their next axis operation.
        if (canRead && bone >= 0)
            pendingScale = !bone_scale::Identity(bone_scale::Pose(raw, bone)) && !bone_scale::TransformsApplied(raw);
    }
    Boundary([&]() -> MmsResult {
        bake::ScopedUiInputGate input;
        if (canRead) {
            if (!pendingScale) PostViewRefresh(&app);
            else if (!BoundNativePoseHistory(&app)) PostViewRefreshPoseOnly(&app);
        }
        RefreshBoundCameraFollowReadout(app);
        RefreshBoundModelOutline(app);
        RefreshBoundMorphReadout(app);
        RefreshBoundLightReadout(app);
        return MMS_OK;
    });
}
void PublishBoundHistoryEffects(MMDApp& app, SharedHistory& history, HistoryEffects effects, bool physicsReset) noexcept {
    // The history publication already committed above this function. Scalars are
    // applied first; every later UI or drawing failure may only queue a retry at
    // the normal message boundary and must never undo or fail that publication.
    if (HasHistoryEffect(effects, HistoryEffects::ProjectData)) {
        app.SceneModified() = 1;
        app.RecordedFrameCountByte1() = 1;
    }
    if (physicsReset) app.PhysicsResetPending() = 1;
    const auto main = app.MainWindow();
    if (!main) return;
    bool refreshFailed = false;
    try {
        if (!HasHistoryEffect(effects, HistoryEffects::SceneReadout) || !RefreshTimelineHistoryButtons(app)) {
            if (!SetHistoryButtons(app, history)) refreshFailed = true;
        }
        // Only a scene/readout publication may repaint the whole main window and
        // read pose-derived control text. None or a renderer-only mask must not
        // force that full repaint or read the author pose.
        if (HasHistoryEffect(effects, HistoryEffects::SceneReadout)) {
            if (!InvalidateRect(main, nullptr, FALSE)) refreshFailed = true;
            RefreshBoundPoseReadout(app);
        }
        // Drawing request only: never Evaluate, seek the playhead or allocate a
        // second queue. The existing coordinator coalesces this wake.
        if (HasHistoryEffect(effects, HistoryEffects::Viewport)) updates::RequestViewport(&app, false);
    } catch (...) { refreshFailed = true; }
    if (!RefreshBoundPictureUi(app)) refreshFailed = true;
    if (refreshFailed) RequestBoundHistoryUiRefresh(&app, effects);
}
void PublishBoundPoseEdit(MMDApp& app, SharedHistory& history, bool physicsReset) noexcept {
    // Existing native commands keep the original fully conservative behavior.
    PublishBoundHistoryEffects(app, history, HistoryEffects::All, physicsReset);
}
bool TryBoundHistoryCommand(MMDApp* app, bool redo) noexcept {
    if (!app) return false;
    auto* history = BoundNativePoseHistory(app);
    if (!history) return false;
    CancelBoundModelOutlineGesture(*app);
    const bool keysChanged = RefreshesTimelineKeys(history->NextKind(redo));
    if (RunBoundObjectHistory(*app, *history, redo) == MMS_OK && keysChanged)
        Boundary([&] { RefreshTimelineKeyUi(*app); return MMS_OK; });
    return true;
}
bool TryOrdinaryLegacySceneHistory(MMDApp* app, bool redo) noexcept {
    if (!app || BoundNativePoseHistory(app)) return false;
    auto* history = NativeHistory(app);
    if (!history) return false;
    switch (NextOrdinaryRoute(*app, *history, redo)) {
    case OrdinaryRoute::None: return true;
    case OrdinaryRoute::ModelRing: return false;
    case OrdinaryRoute::Negative:
        negative_frames::Command(app, redo ? 401 : 400, true);
        RefreshTimelineHistoryButtons(*app);
        return true;
    case OrdinaryRoute::Shared: break;
    }
    const auto kind = history->NextKind(redo);
    if (kind == HistoryKind::SceneObject) {
        RunBoundObjectHistory(*app, *history, redo);
        return true;
    }
    const auto result = Boundary([&] { return history->History(redo); });
    if (result != MMS_OK) {
        runtime_log::Trace("SHARED_HISTORY kind=%u %s result=%d frame=%d", unsigned(kind),
            redo ? "redo" : "undo", result, app->CurrentFrame());
        return true;
    }
    PublishBoundHistoryEffects(*app, *history, history->LastPublicationEffects(),
        history->LastPublicationRequiresPhysicsReset());
    if (kind == HistoryKind::Global || kind == HistoryKind::GlobalKeys || kind == HistoryKind::Environment || kind == HistoryKind::GlobalFrameLine || kind == HistoryKind::Scene) RefreshBoundGlobalReadout(*app);
    if (kind == HistoryKind::Scene) RefreshBoundAudioUi(*app);
    if (kind == HistoryKind::AccessoryParent) RefreshBoundAccessoryParentReadout(*app);
    if (kind == HistoryKind::ModelFrameLine || kind == HistoryKind::GlobalFrameLine) RefreshFrameLineViews(app);
    if (RefreshesTimelineKeys(kind)) Boundary([&] { RefreshTimelineKeyUi(*app); return MMS_OK; });
    return true;
}
}
#endif
