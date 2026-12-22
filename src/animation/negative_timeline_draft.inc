// Included in negative_frames.cpp after the signed selection helpers.
namespace {
timeline_rows::Row NegativeTrack(const Key& key, std::uint32_t modelSlot) noexcept {
    if (!key.model) {
        if (key.target >= 1000) return {timeline_rows::Accessory, unsigned(key.target - 1000)};
        return {unsigned(key.target - int(Global::Camera))};
    }
    if (key.target < 0) return {timeline_rows::Display, modelSlot};
    return {key.morph ? timeline_rows::Morph : timeline_rows::Bone, modelSlot, unsigned(key.target)};
}
}

bool HasSelectedInterpolationKey(const MMDApp& app, const unsigned char* model, int bone) noexcept {
    const auto found = states.find(&app);
    if (found == states.end()) return false;
    const auto* record = model ? mdl::Mdl(model) : nullptr;
    for (const auto& key : found->second.keys) {
        if (!key.selected || key.model != model) continue;
        if (!model) {
            if (key.target == int(Global::Camera) && Current(app, key)) return true;
        } else if (!key.morph && key.target >= 0 && (bone < 0 || key.target == bone) &&
                   CurrentModelTrack(record, key)) return true;
    }
    return false;
}

void SelectTimelineFamily(MMDApp& app, std::uint32_t kind) noexcept {
    const auto found = states.find(&app);
    if (found == states.end()) return;
    const auto slot = app.SelectedModelSlot();
    const auto* model = app.CameraMode() || slot >= kModelSlotCount ? nullptr : app.ModelSlot(slot);
    if (!app.CameraMode() && !model) return;
    for (auto& key : found->second.keys) {
        if (key.model != model || NegativeTrack(key, slot).kind != kind) continue;
        if (model ? CurrentModelTrack(mdl::Mdl(model), key) : Current(app, key)) key.selected = true;
    }
}

MmsResult VisitTimelineSelection(MMDApp& app, void* context, TimelineSelectionVisitor visit) noexcept {
    if (!visit) return MMS_E_ARGUMENT;
    const bool global = app.CameraMode() != 0;
    const auto slot = app.SelectedModelSlot();
    const auto* model = global || slot >= kModelSlotCount ? nullptr : app.ModelSlot(slot);
    if (!global && !model) return MMS_E_NOT_READY;
    const auto found = states.find(&app);
    if (found == states.end()) return MMS_OK;
    const auto* record = model ? mdl::Mdl(model) : nullptr;
    return plugins::Boundary([&]() -> MmsResult {
        for (auto& key : found->second.keys) {
            if (key.model != model) continue;
            if (!(global ? Current(app, key) : CurrentModelTrack(record, key))) {
                // Never omit a marked orphan and then publish a partial replacement.
                if (key.selected) return MMS_E_STALE;
                continue;
            }
            if (key.frame >= 0 || key.frame < frame_limits::minimum ||
                (key.morph && (global || key.target < 0))) return MMS_E_FAILED;
            const auto track = NegativeTrack(key, slot);
            if (const auto r = visit(context, track.kind, track.ownerSlot, track.index,
                                     key.frame, key.selected)) return r;
        }
        return MMS_OK;
    });
}

MmsResult QueryNegativeTimelineKey(MMDApp& app, const MmsUiTimelineCellV1& anchor, bool& selected) noexcept {
    if (anchor.frame >= 0 || anchor.frame < frame_limits::minimum) return MMS_E_ARGUMENT;
    const auto* rows = timeline_rows::Current(&app);
    if (!rows || anchor.row >= rows->rows.size()) return MMS_E_STALE;
    const auto& track = rows->rows[anchor.row];
    if (track.kind != anchor.kind || track.ownerSlot != anchor.ownerSlot || track.index != anchor.index)
        return MMS_E_STALE;
    if (track.kind == timeline_rows::Empty) return MMS_E_NOT_FOUND;
    if (track.kind == timeline_rows::Group || (track.flags & timeline_rows::Collapsed)) return MMS_E_UNSUPPORTED;
    const auto found = states.find(&app);
    if (found == states.end()) return MMS_E_NOT_FOUND;

    // Read committed keys, even while a draft is painting a displaced icon.
    // Use track identity rather than the first row matching a repeated morph.
    std::optional<bool> mark;
    for (const auto& key : found->second.keys) {
        if (key.frame != anchor.frame || !InActiveTimeline(app, key) || !Current(app, key)) continue;
        const auto identity = NegativeTrack(key, rows->modelSlot);
        if (identity.kind != track.kind || identity.ownerSlot != track.ownerSlot ||
            identity.index != track.index) continue;
        // Visibility, IK and external parents form a single display cell. A
        // partially selected cell has no unambiguous movable anchor.
        if (mark && (track.kind != timeline_rows::Display || *mark != key.selected)) return MMS_E_CONFLICT;
        mark = key.selected;
    }
    if (!mark) return MMS_E_NOT_FOUND;
    selected = *mark;
    return MMS_OK;
}

namespace {
class TimelineMoveDraft final : public plugins::UiTimelineDraft {
    MMDApp& app_;
    HWND window_;
    int origin_;
    std::shared_ptr<BoundDrag> drag_;
    mutable int painted_ = 0;
    bool failed_ = false;

    State* OwnedState() const noexcept {
        const auto found = states.find(&app_);
        if (!drag_ || found == states.end() || found->second.boundDrag != drag_) return nullptr;
        return &found->second;
    }
    void Repaint() const noexcept {
        if (app_.MainWindow() != window_ || !IsWindow(window_) || !app_.PanelDC() || !app_.Renderer() ||
            app_.SceneGeneration() != drag_->scene || app_.SceneMutationInProgress() ||
            app_.sceneRecoveryPending || !app_.WindowLayoutReady()) return;
        // PaintTimelineKeys invalidates just the grid without PostViewRefresh,
        // range-selection writes or a new scene evaluation.
        plugins::Boundary([&]() -> MmsResult { PaintTimelineKeys(&app_); return MMS_OK; });
    }
public:
    TimelineMoveDraft(MMDApp& app, int frame) : app_(app), window_(app.MainWindow()), origin_(frame) {}

    MmsResult Start() {
        if (!window_ || GetCapture() != window_ || !TimelineMoveHistory(app_) ||
            !app_.WindowLayoutReady() || !DragReady(app_)) return MMS_E_NOT_READY;
        auto& state = states.try_emplace(&app_).first->second;
        if (state.boundDragOwned || state.boundDrag || !state.dragging.empty() ||
            app_.SelectionBoxDragging()) return MMS_E_BUSY;
        const auto result = plugins::Boundary([&]() -> MmsResult {
            PrepareDragSelection(&app_, state);
            return BeginBoundDrag(app_, state, true);
        });
        if (result || !state.boundDrag) {
            AbortDrag(state);
            return result ? result : MMS_E_NOT_READY;
        }
        drag_ = state.boundDrag;
        return MMS_OK;
    }

    bool Current() const noexcept override {
        const auto* state = OwnedState();
        return state && !failed_ && app_.MainWindow() == window_ && app_.WindowLayoutReady() &&
            !app_.SelectionBoxDragging() && DragReady(app_) && drag_->ContextCurrent(app_, *state, true);
    }

    bool SourceCurrent() const noexcept override {
        return drag_ && drag_->IsCurrent();
    }

    MmsResult Update(int32_t targetFrame, int32_t& effectiveFrame) override {
        if (!Current()) return MMS_E_STALE;
        auto& state = *OwnedState();
        const auto delta = std::int64_t(targetFrame) - origin_;
        if (targetFrame < frame_limits::minimum || targetFrame > frame_limits::maximum ||
            delta < frame_limits::minimum || delta > frame_limits::maximum) return MMS_E_ARGUMENT;
        // Only this router-owned draft can cross the capture boundary. Its
        // final update runs after UP has returned and ReleaseCapture has
        // completed. From here the exact planning proof requires no capture.
        if (!GetCapture()) {
            if (drag_->capture != window_) return MMS_E_STALE;
            drag_->capture = nullptr;
        }
        if (const auto r = SampleBoundDrag(app_, state, int(delta))) {
            failed_ = true;
            return r;
        }
        const auto destination = std::int64_t(origin_) + state.dragOffset;
        if (destination < frame_limits::minimum || destination > frame_limits::maximum) {
            failed_ = true;
            return MMS_E_FAILED;
        }
        effectiveFrame = int32_t(destination);
        return MMS_OK;
    }

    void Paint() const noexcept override {
        const auto* state = OwnedState();
        if (!state || failed_ || state->dragOffset == painted_) return;
        painted_ = state->dragOffset;
        Repaint();
    }
    MmsResult Commit() override {
        if (!Current() || drag_->capture || GetCapture()) return MMS_E_STALE;
        auto& state = *OwnedState();
        const bool moved = state.dragOffset != 0;
        const auto result = FinishBoundDrag(app_, state);
        // A plugin consumes UP, so the native release handler cannot refresh
        // the curve for us. UI work must not change a completed journal result.
        if (result == MMS_OK && moved && app_.MainWindow() == window_ && IsWindow(window_) &&
            app_.SceneGeneration() == drag_->scene && !app_.SceneMutationInProgress() && !app_.sceneRecoveryPending)
            plugins::Boundary([&]() -> MmsResult { SelectionReeval(&app_); return MMS_OK; });
        return result;
    }
    ~TimelineMoveDraft() override {
        const auto found = states.find(&app_);
        if (!drag_ || found == states.end() || found->second.lifetime != drag_->lifetime) return;
        auto& state = found->second;
        if (state.boundDrag == drag_) AbortDrag(state);
        if (!state.boundDragOwned && state.dragging.empty() && painted_) Repaint();
    }
};
}

MmsResult CreateTimelineDraft(MMDApp& app, const MmsUiTimelineCellV1& anchor,
                              std::unique_ptr<plugins::UiTimelineDraft>& out) {
    if (!anchor.frame || anchor.frame < frame_limits::minimum || anchor.frame > frame_limits::maximum)
        return MMS_E_ARGUMENT;
    auto draft = std::make_unique<TimelineMoveDraft>(app, anchor.frame);
    if (const auto r = draft->Start()) return r;
    out = std::move(draft);
    return MMS_OK;
}
