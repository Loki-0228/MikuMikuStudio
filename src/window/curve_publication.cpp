#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/model.hpp"
#include "curve_publication.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/animation_curve.hpp"
#include "mikumikustudio/bottom_panel_resize.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "interpolation_curve_handles.hpp"
#include "../plugins/native_pose_scope.hpp"
#include "../plugins/native_curve_commands.hpp"
#include "../plugins/ui_curve_draft.hpp"
#include "../plugins/ui_curve_options.hpp"
#include "../animation/bone_curve_limits.hpp"
#include "../animation/negative_value.hpp"
#include <cstring>
#include <limits>
#include <optional>
#endif

namespace mikumikustudio {
void CurvePanelRepaint(MMDApp*);
namespace interpolation_ui {
namespace {
struct Identity {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    std::uint64_t generation = 0, poolId = 0;
    const void* model = nullptr;
    const void* pool = nullptr;
    std::size_t capacity = 0;
    bool operator==(const Identity& b) const noexcept {
        return app == b.app && window == b.window && generation == b.generation &&
            model == b.model && poolId == b.poolId && (poolId || (pool == b.pool && capacity == b.capacity));
    }
};

Identity Identify(MMDApp& app) {
    Identity id{&app, app.MainWindow(), app.SceneGeneration()};
    if (app.CameraMode()) {
        const auto* pool = app.CameraKeys();
        id.pool = pool;
        id.poolId = mdl::KeyPoolIdentity(pool);
        if (!id.poolId) id.capacity = mdl::KeyPoolCapacity(pool);
    } else if (app.SelectedModelSlot() < kModelSlotCount) {
        const auto* model = mdl::Mdl(app.SelectedModel());
        if (model) {
            id.model = model;
            id.pool = model->boneKeys;
            id.poolId = mdl::BoneKeyPoolIdentity(model->boneKeys);
            if (!id.poolId) id.capacity = mdl::BoneKeyCapacity(*model);
        }
    }
    return id;
}

struct State {
    Mapping plot;
#if !MMD_ORIGINAL_PROFILE
    negative_frames::ValueSource incoming;
#endif
    Identity id;
    HDC painted = nullptr;
    std::uint64_t settings = 0;
    bool ready = false, drawing = false, firstInterval = false, lastInterval = false;
    bool unsupportedSelection = false;
    int lastReadFrame = 0;
    double startValue = 0, endValue = 0;
    double outWeight = 0, inWeight = 0;
    std::uint64_t serial = 0, clock = 0;
    std::uint64_t NextRevision() noexcept {
        if (!++clock) ++clock;
        return clock;
    }
    std::vector<std::uint64_t> selection, scratch;

    bool OutsideInterval(int frame) const noexcept {
        // Native selection uses lower_bound on the incoming key and clamps
        // the first and last intervals outside the keyed part of a track.
        if (!plot.valueMode || plot.preview || plot.selectedCount == 1) return false;
        if (frame < 0 && plot.xMin >= 0) return true;
        return (!firstInterval && frame <= plot.xMin) || (!lastInterval && frame > plot.xMax);
    }
    bool Editable() const noexcept { return ready && painted && !plot.step; }
};
thread_local State state;
#if !MMD_ORIGINAL_PROFILE
struct CurveGesture {
    Identity owner;
    Mapping preview;
    DraftSource journal;
    std::uint64_t source = 0;
    unsigned handle = 0;
    bool link = false;
    POINT press{};
    RECT bounds{}, client{};
    std::uint64_t sizing = 0;
    int percent = 0;
};
thread_local std::optional<CurveGesture> rate;

// The settings identity is independent of the selected keys and the bitmap.
// Native owner and pool identities stay on the host side of the service.
struct EditorStamp {
    Identity id{};
    std::uint64_t source = 0, revision = 0;
    unsigned kind = 0, slot = UINT32_MAX, bone = UINT32_MAX;
};
thread_local EditorStamp editorStamp;

std::uint64_t SettingsRevision(MMDApp& app) noexcept {
    const auto* s = curve_host::Settings(app);
    return s ? s->revision : 0;
}
bool Linked(MMDApp& app) noexcept {
    const auto* s = curve_host::Settings(app);
    return s && s->linked;
}
bool StillCurrent(MMDApp& app, const CurveGesture& drag) {
    RECT client{};
    if (state.drawing || !state.ready || state.plot.revision != drag.source ||
        !state.painted || state.painted != app.CurveDC() || state.settings != SettingsRevision(app) ||
        !(drag.owner == Identify(app)) || !drag.journal.Current(app) ||
        app.SceneMutationInProgress() || app.sceneRecoveryPending || app.PlaybackActive() ||
        !app.WindowLayoutReady() || app.FullscreenMode() || FrameEditorViewportRebuilding(&app) ||
        !GetClientRect(drag.owner.window, &client)) return false;
    return EqualRect(&client, &drag.client) && drag.sizing == app.bottomPanelSizingSerial &&
        drag.percent == ui_scale::Percent();
}
Control Position(const CurveGesture& drag, POINT point) {
    if (point.x == drag.press.x && point.y == drag.press.y)
        return state.plot.controls[drag.handle - 1];
    const auto p = BottomCurveDesignPoint(drag.bounds, point);
    return {double(p.x), double(127 - p.y), p};
}
void PaintPreview(MMDApp& app, const CurveGesture& drag) {
    const auto* grips = drag.preview.controls;
    const RECT area{0, 0, 128, 128};
    FillRect(app.CurveDC(), &area, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    DrawRateCurve(app, {int(grips[0].x), int(grips[0].y), int(grips[1].x), int(grips[1].y)});
    const POINT points[] = {{0, 127}, grips[0].design, grips[1].design, {127, 0}};
    DrawControlPair(app.CurveDC(), points);
    InvalidateRect(drag.owner.window, &drag.bounds, FALSE);
}

bool Freeze(MMDApp& app, const Mapping& current, unsigned handle, CurveGesture& drag) {
    drag.owner = state.id;
    drag.preview = current;
    drag.source = current.revision;
    drag.handle = handle;
    if (!GetClientRect(app.MainWindow(), &drag.client)) return false;
    drag.sizing = app.bottomPanelSizingSerial;
    drag.percent = ui_scale::Percent();
    if (!drag.journal.Start(app)) return false;
    if (!current.valueMode) drag.link = Linked(app);
    return StillCurrent(app, drag);
}

MmsResult WriteRate(MMDApp& app, const Mapping& source, unsigned handle, bool link, MmsUiGeometryPointV1 next) {
    const auto& old = source.controls[handle - 1];
    if (old.x == next.x && old.y == next.y) return MMS_OK;
    std::wstring error;
    if (!plugins::CommitRateHandle(app, source.camera, source.ownerSlot, source.channel,
            handle, link, unsigned(next.x), unsigned(next.y), error)) {
        runtime_log::Write("Rate handle commit refused: %ls", error.c_str());
        return MMS_E_FAILED;
    }
    return MMS_OK;
}

MmsResult CommitRate(MMDApp& app, const CurveGesture& drag, const Control& next) {
    if (Linked(app) != drag.link || rate || GetCapture() ||
        !StillCurrent(app, drag)) return MMS_E_STALE;
    return WriteRate(app, state.plot, drag.handle, drag.link, {next.x, next.y});
}

class HostCurveDraft;
thread_local HostCurveDraft* overlay = nullptr;

// The plugin sees an immutable baseline and a separate effective position.
// Only the host draws into the native plot. A normal repaint can replay the
// overlay without changing the view revision that guards this gesture.
class HostCurveDraft final : public plugins::UiCurveDraft {
    CurveGesture drag_;
    std::unique_ptr<plugins::UiCurveDraft> value_;
    bool painted_ = false;
public:
    MmsResult Start(MMDApp& app, const MmsUiCurveViewV1& view, unsigned handle) {
        const auto* source = interpolation_ui::Current(&app);
        if (rate || overlay || !source || source->revision != view.curveRevision || source->preview ||
            source->step || (!source->valueMode && !source->selectedCount) ||
            !Freeze(app, *source, handle, drag_)) return MMS_E_STALE;
        if (source->Blocked(handle)) return MMS_E_UNSUPPORTED;
        drag_.bounds = BottomCurveRect(&app, drag_.client.bottom);
        if (drag_.preview.valueMode) {
            MmsUiCurveParametersV1 parameters{};
            if (ReadCurveParameters(app, parameters, plugins::CurveRead::Published) || parameters.channel != view.channel ||
                parameters.curveRevision != view.curveRevision) return MMS_E_STALE;
            if (auto r = curve_host::CreateValueDraft(app, parameters, handle, value_)) return r;
            if (!value_) return MMS_E_FAILED;
        }
        if (rate || overlay || !StillCurrent(app, drag_)) return MMS_E_STALE;
        overlay = this;
        return MMS_OK;
    }
    bool Current() const noexcept override {
        if (overlay != this || rate || !drag_.owner.app) return false;
        auto& app = *drag_.owner.app;
        return app.CurveDC() && StillCurrent(app, drag_) && (!value_ || value_->Current());
    }
    MmsResult Update(MmsUiGeometryPointV1 next, MmsUiGeometryPointV1& effective) override {
        painted_ = true;
        if (value_) return value_->Update(next, effective);
        drag_.preview.controls[drag_.handle - 1] = {next.x, next.y, {LONG(next.x), 127 - LONG(next.y)}};
        effective = next;
        return MMS_OK;
    }
    void Paint() const noexcept override {
        if (!Current()) return;
        if (value_) {
            value_->Paint();
            InvalidateRect(drag_.owner.window, &drag_.bounds, FALSE);
        } else PaintPreview(*drag_.owner.app, drag_);
    }
    void Replay() const noexcept {
        if (painted_) Paint();
    }
    MmsResult Commit() override {
        if (!Current() || GetCapture()) return MMS_E_STALE;
        auto& app = *drag_.owner.app;
        const auto bounds = BottomCurveRect(&app, drag_.client.bottom);
        if (!EqualRect(&bounds, &drag_.bounds)) return MMS_E_STALE;
        // Re-scan once at the transaction boundary. Two distinct selections
        // can have the same channels, key count and control coordinates.
        painted_ = false;
        CurvePanelRepaint(&app);
        if (!Current() || GetCapture()) return MMS_E_STALE;
        painted_ = true;
        return value_ ? value_->Commit() : CommitRate(app, drag_, drag_.preview.controls[drag_.handle - 1]);
    }
    void Detach(MMDApp* app) noexcept {
        if (drag_.owner.app == app) {
            overlay = nullptr;
            drag_.owner.app = nullptr;
        }
    }
    ~HostCurveDraft() override {
        if (overlay != this) return;
        overlay = nullptr;
        auto* app = drag_.owner.app;
        if (!painted_ || !app || !app->CurveDC() || state.drawing || app->SceneMutationInProgress() ||
            !IsWindow(drag_.owner.window) || app->MainWindow() != drag_.owner.window) return;
        try { CurvePanelRepaint(app); }
        catch (...) { runtime_log::Write("Curve repaint failed after draft"); }
    }
};

// A panel owns its pixels and hit testing. Keep the numeric selection and
// journal independent of the native bitmap, even when that plot is hidden.
class ParameterDraft final : public plugins::UiCurveDraft {
    MMDApp& app_;
    const MmsUiCurveParametersV1 source_;
    const unsigned handle_;
    DraftSource journal_;
    std::unique_ptr<plugins::UiCurveDraft> value_;
    MmsUiGeometryPointV1 requested_{}, effective_{};
    bool sampled_ = false;

    MmsResult Revalidate() const {
        // Publication compares the selected slots and frames too. A focus
        // or capture change may replace keys with identical control points.
        auto live = source_;
        const auto result = ReadCurveParameters(app_, live, plugins::CurveRead::Selection);
        if (GetCapture() || !Current()) return MMS_E_STALE;
        if (result) return result;
        return std::memcmp(&live, &source_, sizeof(live)) ? MMS_E_STALE : MMS_OK;
    }
public:
    ParameterDraft(MMDApp& app, const MmsUiCurveParametersV1& source, unsigned handle)
        : app_(app), source_(source), handle_(handle) {}

    MmsResult Start() {
        if (GetCapture() || rate || overlay || app_.PlaybackActive()) return MMS_E_BUSY;
        if (!IsWindow(app_.MainWindow()) || !journal_.Start(app_)) return MMS_E_NOT_READY;
        if (const auto r = Revalidate()) return r;
        if (state.plot.Blocked(handle_)) return MMS_E_UNSUPPORTED;
        if (source_.mode == MMS_UI_CURVE_VALUE) {
            // Retain the full source across callbacks for the native writer's
            // neighbouring-key, other-axis and original weight checks.
            if (const auto r = curve_host::CreateValueDraft(app_, source_, handle_, value_)) return r;
            if (!value_ || GetCapture() || !Current()) return MMS_E_STALE;
        }
        return MMS_OK;
    }
    bool Current() const noexcept override {
        return !rate && !overlay && state.id.app == &app_ && state.plot.revision == source_.curveRevision &&
            !app_.PlaybackActive() && !curve_host::ValueDragActive(app_) && CurrentSelection(&app_) &&
            journal_.Current(app_) && (!value_ || value_->Current());
    }
    MmsResult Update(MmsUiGeometryPointV1 point, MmsUiGeometryPointV1& effective) override {
        sampled_ = false;
        if (!Current()) return MMS_E_STALE;
        if (const auto r = PreviewCurveParameter(source_, handle_, point, effective_)) return r;
        requested_ = point;
        effective = effective_;
        sampled_ = true;
        return MMS_OK;
    }
    void Paint() const noexcept override {}
    MmsResult Commit() override {
        if (GetCapture()) return MMS_E_BUSY;
        if (!sampled_ || !Current()) return MMS_E_STALE;
        sampled_ = false;
        if (const auto r = Revalidate()) return r;
        if (!value_) return WriteRate(app_, state.plot, handle_, state.plot.linked, effective_);
        const auto& old = source_.controls[handle_ - 1];
        if (effective_.x == old.x && effective_.y == old.y) return MMS_OK;
        // Rebuild from the original request. Re-fitting a projected point
        // loses precision at large absolute frame numbers.
        MmsUiGeometryPointV1 fitted{};
        if (const auto r = value_->Update(requested_, fitted)) return r;
        if (fitted.x != effective_.x || fitted.y != effective_.y) return MMS_E_STALE;
        return value_->Commit();
    }
};
#endif
}

Publication::Publication(MMDApp& app, HDC surface) : app_(app), serial_(++state.serial), surface_(surface) {
#if !MMD_ORIGINAL_PROFILE
    settings_ = SettingsRevision(app);
#endif
    state.drawing = true;
    selection_.swap(state.scratch);
    selection_.clear();
    plot.camera = app.CameraMode() != 0;
    if (!plot.camera) plot.ownerSlot = app.SelectedModelSlot();
}

Publication::~Publication() {
    // A nested repaint or window destruction supersedes this publication.
    if (serial_ != state.serial) return;
    const auto id = Identify(app_);
    const bool oldEditable = state.Editable();
#if !MMD_ORIGINAL_PROFILE
    if (settings_ != SettingsRevision(app_)) ready_ = false;
    plot.linked = !plot.valueMode && Linked(app_);
#endif
    if (!plot.preview) plot.selectedCount = static_cast<std::uint32_t>(selection_.size());
    state.lastReadFrame = int(app_.CurrentFrame());
    const bool ready = ready_ && !unsupportedSelection && id.pool && plot.camera == bool(app_.CameraMode()) &&
        (plot.camera || (id.model && plot.ownerSlot == app_.SelectedModelSlot()));
    const bool changed = ready != state.ready || unsupportedSelection != state.unsupportedSelection ||
        settings_ != state.settings || !(id == state.id) || !plot.SamePlot(state.plot) ||
#if !MMD_ORIGINAL_PROFILE
        !(state.incoming == incoming) ||
#endif
        (ready && (selection_ != state.selection ||
            state.startValue != startValue || state.endValue != endValue ||
            state.outWeight != outWeight || state.inWeight != inWeight ||
            state.firstInterval != firstInterval || state.lastInterval != lastInterval));
    if (changed) {
        plot.revision = state.NextRevision();
        state.plot = plot;
#if !MMD_ORIGINAL_PROFILE
        state.incoming = std::move(incoming);
#endif
        state.id = id;
        state.ready = ready;
        state.unsupportedSelection = unsupportedSelection;
        state.settings = settings_;
        state.painted = nullptr;
        state.firstInterval = firstInterval;
        state.lastInterval = lastInterval;
        state.startValue = startValue;
        state.endValue = endValue;
        state.outWeight = outWeight;
        state.inWeight = inWeight;
        state.selection.swap(selection_);
    }
    state.scratch.swap(selection_);
    // A new selection cannot be picked through pixels from a prior revision.
    // Re-reading unchanged parameters leaves an existing view usable.
    if (surface_) state.painted = surface_ == app_.CurveDC() ? surface_ : nullptr;
    state.drawing = false;
#if !MMD_ORIGINAL_PROFILE
    if (surface_ && !changed && rate && rate->preview.preview && rate->owner.app == &app_ &&
        rate->source == state.plot.revision && app_.CurveDC()) PaintPreview(app_, *rate);
    if (surface_ && !changed && overlay) overlay->Replay();
#endif
    if (changed || oldEditable != state.Editable())
        plugins::CurveMappingChanged(&app_, oldEditable != state.Editable());
}

bool OffersInput(MMDApp* app) noexcept {
    // Catalog eligibility does not depend on a transient capture. A refresh
    // between DOWN and UP must not disable an unchanged curve indefinitely.
    return app && state.Editable() && state.painted == app->CurveDC() &&
#if !MMD_ORIGINAL_PROFILE
        state.settings == SettingsRevision(*app) &&
#endif
        state.id.app == app && state.id.window == app->MainWindow() &&
        state.id.generation == app->SceneGeneration();
}

const Mapping* CurrentSelection(MMDApp* app) noexcept {
    if (!app || !state.ready || state.drawing || state.id.app != app ||
#if !MMD_ORIGINAL_PROFILE
        state.settings != SettingsRevision(*app) ||
#endif
        app->SceneMutationInProgress() || app->sceneRecoveryPending ||
        app->SelectionBoxDragging() ||
        FrameEditorViewportRebuilding(app) || state.plot.camera != bool(app->CameraMode()) ||
        state.OutsideInterval(app->CurrentFrame()) || !(state.id == Identify(*app))) return nullptr;
    const auto& p = state.plot;
#if !MMD_ORIGINAL_PROFILE
    if (p.preview && !curve_host::ValueDragActive(*app)) return nullptr;
#endif
    if (!p.camera && (p.ownerSlot != app->SelectedModelSlot() ||
        (p.valueMode && p.boneIndex != unsigned(mdl::Mdl(app->SelectedModel())->selectedBone)))) return nullptr;
    if (app->PendingTimelineSelectionRow() != TimelineSelectionRow::None) {
#if !MMD_ORIGINAL_PROFILE
        if (rate && rate->preview.preview && GetCapture() == app->MainWindow() && StillCurrent(*app, *rate))
            return &rate->preview;
#endif
        return nullptr;
    }
    return &p;
}

const Mapping* Current(MMDApp* app) noexcept {
    if (!app || !app->WindowLayoutReady() || !state.painted || state.painted != app->CurveDC()) return nullptr;
    const auto* p = CurrentSelection(app);
    return p && (p->valueMode || app->state.interpCurveUniformFound) ? p : nullptr;
}

#if !MMD_ORIGINAL_PROFILE
void LinkChanged(MMDApp& app) noexcept {
    if (editorStamp.id.app == &app) editorStamp.revision = 0;
    if (state.id.app != &app || !state.ready || state.plot.valueMode) return;
    // A link change invalidates rate commands and captures even when the
    // box is immediately toggled back. Both positions are still painted.
    state.plot.linked = Linked(app);
    state.plot.revision = state.NextRevision();
    plugins::CurveMappingChanged(&app, false);
}

bool DraftSource::Start(MMDApp& app) {
    history_ = plugins::BoneCommandHistory(&app);
    if (!history_) return false;
    binding_ = plugins::BoundNativePoseGeneration(&app);
    epoch_ = history_->NativeEpoch();
    scene_ = app.SceneRevision();
    return history_->Revision(revision_) == MMS_OK;
}
bool DraftSource::Current(MMDApp& app) const {
    std::uint64_t revision = 0;
    return history_ && scene_ == app.SceneRevision() && plugins::BoneCommandHistory(&app) == history_ &&
        plugins::BoundNativePoseGeneration(&app) == binding_ && history_->NativeEpoch() == epoch_ &&
        history_->Revision(revision) == MMS_OK && revision == revision_;
}

MmsResult ReadCurveSettings(MMDApp& app, MmsUiCurveSettingsV1& out) {
    if (state.drawing || app.SceneMutationInProgress() || app.sceneRecoveryPending ||
        FrameEditorViewportRebuilding(&app)) return MMS_E_BUSY;
    const bool camera = app.CameraMode() != 0;
    const auto* settings = curve_host::Settings(app);
    if (!settings || !settings->Valid(camera) || !app.MainWindow()) return MMS_E_NOT_READY;
    const unsigned kind = camera ? MMS_TIMELINE_CAMERA : MMS_TIMELINE_BONE;
    const auto id = Identify(app);
    unsigned slot = UINT32_MAX, bone = UINT32_MAX;
    if (!camera) {
        if (!id.model) return MMS_E_NOT_READY;
        slot = app.SelectedModelSlot();
        const auto* model = mdl::Mdl(app.SelectedModel());
        if (model->selectedBone >= 0 && unsigned(model->selectedBone) < model->boneCount)
            bone = unsigned(model->selectedBone);
    }
    const auto channel = unsigned(settings->channel);
    const auto axes = plugins::ChannelAxes(kind, channel);
    const auto axis = settings->value && settings->axis >= axes.first && settings->axis < axes.last
        ? unsigned(settings->axis) : MMS_UI_CURVE_AXIS_AUTO;
    if (!editorStamp.revision || !(editorStamp.id == id) || editorStamp.source != settings->revision ||
        editorStamp.kind != kind || editorStamp.slot != slot || editorStamp.bone != bone)
        editorStamp = {id, settings->revision, state.NextRevision(), kind, slot, bone};
    out = {out.h, out.projectEpoch, app.SceneRevision(), editorStamp.revision,
           kind, slot, bone, axes.Mask(), {settings->value ? MMS_UI_CURVE_VALUE : MMS_UI_CURVE_RATE,
           channel, axis, settings->linked ? MMS_UI_CURVE_LINKED : 0u}};
    return MMS_OK;
}

MmsResult CommitCurveSettings(MMDApp& app, const MmsUiCurveSettingsV1& source,
                              const MmsUiCurveOptionsV1& options) {
    if (GetCapture() || rate || overlay || app.SelectionBoxDragging() ||
        app.PendingTimelineSelectionRow() != TimelineSelectionRow::None || curve_host::ValueDragActive(app) ||
        app.PlaybackActive() || !IsWindowEnabled(app.MainWindow())) return MMS_E_BUSY;
    auto live = source;
    if (const auto r = ReadCurveSettings(app, live)) return r;
    if (std::memcmp(&source, &live, sizeof(live))) return MMS_E_STALE;
    if (!plugins::ValidCurveOptions(live.kind, options)) return MMS_E_ARGUMENT;
    if (!std::memcmp(&live.options, &options, sizeof(options))) return MMS_OK;
    return curve_host::ApplyEditorOptions(app, options);
}

MmsResult ReadCurveParameters(MMDApp& app, MmsUiCurveParametersV1& out, plugins::CurveRead mode) {
    if (state.drawing || overlay || rate || app.SelectionBoxDragging() ||
        app.PendingTimelineSelectionRow() != TimelineSelectionRow::None || curve_host::ValueDragActive(app) ||
        app.SceneMutationInProgress() || app.sceneRecoveryPending || FrameEditorViewportRebuilding(&app)) return MMS_E_BUSY;
    const auto* settings = curve_host::Settings(app);
    if (!settings || !settings->Valid(app.CameraMode() != 0) ||
        (!app.CameraMode() && (app.SelectedModelSlot() >= kModelSlotCount || !app.SelectedModel())))
        return MMS_E_NOT_READY;
    if (mode == plugins::CurveRead::Selection) PublishSelection(app);
    const auto* p = CurrentSelection(&app);
    if (!p && state.id.app == &app && state.unsupportedSelection) return MMS_E_UNSUPPORTED;
    if (!p) return MMS_E_NOT_READY;
    if (p->preview) return MMS_E_BUSY;
    if (p->step) return MMS_E_UNSUPPORTED;
    if (!p->valueMode && !p->selectedCount) return MMS_E_NOT_READY;
    const bool linked = !p->valueMode && Linked(app);
    MmsUiCurveParametersV1 result{};
    result.h = out.h;
    result.projectEpoch = out.projectEpoch;
    result.sceneRevision = app.SceneRevision();
    result.curveRevision = p->revision;
    result.mode = p->valueMode ? MMS_UI_CURVE_VALUE : MMS_UI_CURVE_RATE;
    result.flags = MMS_UI_CURVE_EDITABLE | MMS_UI_CURVE_CONTROLS |
        (p->linear ? MMS_UI_CURVE_LINEAR : 0u) | (linked ? MMS_UI_CURVE_LINKED : 0u) |
        (p->Blocked(1) ? MMS_UI_CURVE_FIRST_BLOCKED : 0u) |
        (p->Blocked(2) ? MMS_UI_CURVE_SECOND_BLOCKED : 0u);
    result.kind = p->camera ? MMS_TIMELINE_CAMERA : MMS_TIMELINE_BONE;
    result.ownerSlot = p->ownerSlot;
    result.channel = p->channel;
    result.axis = p->axis;
    result.boneIndex = p->boneIndex;
    result.selectedCount = p->selectedCount;
    result.xMin = p->xMin; result.xMax = p->xMax;
    result.yMin = p->yMin; result.yMax = p->yMax;
    result.startValue = p->valueMode ? state.startValue : 0.0;
    result.endValue = p->valueMode ? state.endValue : 127.0;
    if (!std::isfinite(result.startValue) || !std::isfinite(result.endValue) ||
        !std::isfinite(p->xMax - p->xMin) || !std::isfinite(p->yMax - p->yMin) ||
        p->xMax <= p->xMin || p->yMax <= p->yMin || p->channel > (p->camera ? 6u : 5u) ||
        (p->valueMode && p->axis >= (p->camera ? 8u : 9u))) return MMS_E_NOT_READY;
    for (unsigned i = 0; i < 2; ++i) {
        const auto& point = p->controls[i];
        if (!(point.x >= p->xMin && point.x <= p->xMax && point.y >= p->yMin && point.y <= p->yMax))
            return MMS_E_NOT_READY;
        result.controls[i] = {point.x, point.y};
    }
    // Do not invert the frame coordinates. A large absolute frame can
    // discard the low bits needed to constrain a neighbouring handle.
    result.weights[0] = p->valueMode ? state.outWeight : p->controls[0].x / 127.0;
    result.weights[1] = p->valueMode ? state.inWeight : (127.0 - p->controls[1].x) / 127.0;
    if (!std::isfinite(result.weights[0]) || !std::isfinite(result.weights[1])) return MMS_E_NOT_READY;
    out = result;
    return MMS_OK;
}

MmsResult PreviewCurveParameter(const MmsUiCurveParametersV1& source, unsigned handle,
                                MmsUiGeometryPointV1 requested, MmsUiGeometryPointV1& effective) {
    if ((handle != MMS_UI_CURVE_FIRST && handle != MMS_UI_CURVE_SECOND) ||
        !std::isfinite(requested.x) || !std::isfinite(requested.y)) return MMS_E_ARGUMENT;
    if (source.mode == MMS_UI_CURVE_RATE) {
        if (requested.x < 0 || requested.x > 127 || requested.y < 0 || requested.y > 127 ||
            requested.x != std::trunc(requested.x) || requested.y != std::trunc(requested.y)) return MMS_E_ARGUMENT;
        effective = requested;
        return MMS_OK;
    }
    if (source.mode != MMS_UI_CURVE_VALUE || requested.x < source.xMin || requested.x > source.xMax ||
        std::abs(requested.y) > (std::numeric_limits<float>::max)()) return MMS_E_ARGUMENT;
    const auto origin = source.controls[handle - 1];
    if (requested.x == origin.x && requested.y == origin.y) {
        effective = origin;
        return MMS_OK;
    }
    const bool outgoing = handle == MMS_UI_CURVE_FIRST;
    const double span = source.xMax - source.xMin;
    const double reach = outgoing ? requested.x - source.xMin : source.xMax - requested.x;
    const double rise = outgoing ? requested.y - source.startValue : source.endValue - requested.y;
    double weight, slope;
    if (!animation_curve::FitHandle(span, source.weights[outgoing ? 1 : 0], reach, rise, weight, slope))
        return MMS_E_ARGUMENT;
    if (source.kind == MMS_TIMELINE_CAMERA && source.xMax < 0 && (state.incoming.complete || source.axis >= 6)) {
        if (source.curveRevision != state.plot.revision) return MMS_E_STALE;
        animation_curve::Key a{}, b{};
        a.frame = state.incoming.pointFirst;
        b.frame = state.incoming.pointLast;
        a.value = source.startValue;
        b.value = source.endValue;
        a.outWeight = outgoing ? weight : source.weights[0];
        a.outSlope = outgoing ? slope : state.incoming.outSlope;
        b.inWeight = outgoing ? source.weights[1] : weight;
        b.inSlope = outgoing ? state.incoming.inSlope : slope;
        if (!negative_frames::ValidCameraValue(state.incoming, a, b)) return MMS_E_ARGUMENT;
    }
    if (source.kind == MMS_TIMELINE_BONE && !bone_curve::ValidHandle(source.axis,
            outgoing ? source.startValue : source.endValue, slope, weight, span, outgoing)) return MMS_E_ARGUMENT;
    // Match MiniControl's order of operations exactly, including overshoot.
    const double dx = weight * span, dy = weight * (slope * span);
    const MmsUiGeometryPointV1 point = outgoing
        ? MmsUiGeometryPointV1{source.xMin + dx, source.startValue + dy}
        : MmsUiGeometryPointV1{source.xMax - dx, source.endValue - dy};
    if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
        (source.xMax < 0 && source.kind == MMS_TIMELINE_CAMERA && std::abs(point.y) > 1e8)) return MMS_E_ARGUMENT;
    effective = point;
    return MMS_OK;
}

MmsResult CommitCurveParameter(MMDApp& app, const MmsUiCurveParametersV1& source, unsigned handle,
                               MmsUiGeometryPointV1 requested, MmsUiGeometryPointV1 effective) {
    if (GetCapture() || rate || overlay || app.PlaybackActive() || app.SceneMutationInProgress()) return MMS_E_BUSY;
    DraftSource journal;
    if (!IsWindow(app.MainWindow()) || !journal.Start(app)) return MMS_E_NOT_READY;
    // Republish once at the write boundary to detect changed selected slots
    // even if the selection count and both controls are indistinguishable.
    auto live = source;
    if (const auto r = ReadCurveParameters(app, live, plugins::CurveRead::Selection)) return r;
    if (GetCapture() || !journal.Current(app) || std::memcmp(&source, &live, sizeof(live))) return MMS_E_STALE;
    MmsUiGeometryPointV1 fitted{};
    if (const auto r = PreviewCurveParameter(live, handle, requested, fitted)) return r;
    if (fitted.x != effective.x || fitted.y != effective.y) return MMS_E_STALE;
    const auto& origin = live.controls[handle - 1];
    if (origin.x == fitted.x && origin.y == fitted.y) return MMS_OK;
    if (live.mode == MMS_UI_CURVE_RATE)
        return WriteRate(app, state.plot, handle, (live.flags & MMS_UI_CURVE_LINKED) != 0, fitted);

    return curve_host::CommitValueParameter(app, live, handle, requested, effective);
}

MmsResult CreateParameterDraft(MMDApp& app, const MmsUiCurveParametersV1& source, unsigned handle,
                               std::unique_ptr<plugins::UiCurveDraft>& out) {
    if (handle != MMS_UI_CURVE_FIRST && handle != MMS_UI_CURVE_SECOND) return MMS_E_ARGUMENT;
    auto draft = std::make_unique<ParameterDraft>(app, source, handle);
    if (const auto r = draft->Start()) return r;
    out = std::move(draft);
    return MMS_OK;
}

MmsResult CreateCurveDraft(MMDApp& app, const MmsUiCurveViewV1& view, unsigned handle,
                           std::unique_ptr<plugins::UiCurveDraft>& out) {
    if (handle < 1 || handle > 2) return MMS_E_ARGUMENT;
    auto draft = std::make_unique<HostCurveDraft>();
    if (auto r = draft->Start(app, view, handle)) return r;
    out = std::move(draft);
    return MMS_OK;
}

bool BeginRateDraft(MMDApp& app, unsigned handle, POINT press, RECT plot) {
    const auto* current = Current(&app);
    if (rate || !current || current->valueMode || !current->selectedCount ||
        handle < 1 || handle > 2 || current->Blocked(handle) || GetCapture() != app.MainWindow()) return false;
    CurveGesture drag;
    if (overlay || !Freeze(app, *current, handle, drag)) return false;
    drag.press = press;
    drag.bounds = plot;
    if (rate || GetCapture() != app.MainWindow()) return false;
    rate = drag;
    return true;
}

void CancelRateDraft(MMDApp& app) noexcept {
    if (!rate || rate->owner.app != &app) return;
    if (rate->preview.preview && rate->source == state.plot.revision) {
        state.plot.revision = state.NextRevision();
        state.painted = nullptr;
    }
    rate.reset();
    app.PendingTimelineSelectionRow() = TimelineSelectionRow::None;
}

bool MoveRateDraft(MMDApp& app, POINT point) {
    if (!rate || rate->owner.app != &app) return false;
    if (GetCapture() != app.MainWindow() || !app.CurveDC() || !StillCurrent(app, *rate)) {
        CancelRateDraft(app);
        if (GetCapture() == app.MainWindow()) ReleaseCapture();
        if (app.CurveDC() && !app.SceneMutationInProgress()) CurvePanelRepaint(&app);
        return true;
    }
    const auto next = Position(*rate, point);
    auto& control = rate->preview.controls[rate->handle - 1];
    if (control == next) return true;
    control = next;
    rate->preview.preview = true;
    rate->preview.revision = state.NextRevision();
    PaintPreview(app, *rate);
    return true;
}

bool ReleaseRateDraft(MMDApp& app, POINT point) {
    if (!rate || rate->owner.app != &app) return false;
    auto drag = *rate;
    const bool captured = GetCapture() == drag.owner.window;
    const bool valid = captured && StillCurrent(app, drag);
    const auto next = Position(drag, point);
    CancelRateDraft(app);
    drag.source = state.plot.revision;
    if (captured) ReleaseCapture();
    // ReleaseCapture can re-enter the window procedure. Repaint once to
    // compare every selected slot and frame, even for identical handles.
    if (!app.CurveDC() || app.SceneMutationInProgress() || !IsWindow(drag.owner.window)) return true;
    CurvePanelRepaint(&app);
    if (!valid) return true;
    const auto bounds = BottomCurveRect(&app, drag.client.bottom);
    if (!EqualRect(&bounds, &drag.bounds)) return true;
    CommitRate(app, drag, next);
    if (app.CurveDC() && !app.SceneMutationInProgress()) CurvePanelRepaint(&app);
    return true;
}
#endif

void RefreshInterval(MMDApp* app) {
    if (!app || state.id.app != app || state.drawing ||
        !app->CurveDC() || app->SelectionBoxDragging() || app->PlaybackActive() ||
        app->SceneMutationInProgress() || FrameEditorViewportRebuilding(app)) return;
    if (state.plot.preview) {
#if !MMD_ORIGINAL_PROFILE
        if (!curve_host::ValueDragActive(*app)) CurvePanelRepaint(app);
#endif
        return;
    }
    // An explicit read can advance the interval ahead of the last paint.
    // Restore a new or dirty bitmap, including an empty rate selection.
    if (state.painted != app->CurveDC()
#if !MMD_ORIGINAL_PROFILE
        || state.settings != SettingsRevision(*app)
#endif
    ) {
        CurvePanelRepaint(app);
        return;
    }
    if (!state.plot.valueMode) return;
    const auto* model = !app->CameraMode() && app->SelectedModelSlot() < kModelSlotCount
        ? mdl::Mdl(app->SelectedModel()) : nullptr;
    if (state.plot.camera != bool(app->CameraMode()) || model != state.id.model ||
        (model && (state.plot.ownerSlot != app->SelectedModelSlot() ||
                   state.plot.boneIndex != unsigned(model->selectedBone))) ||
        (state.ready ? state.OutsideInterval(app->CurrentFrame()) :
            state.lastReadFrame != int(app->CurrentFrame()) &&
            (state.lastReadFrame < 0 || int(app->CurrentFrame()) < 0))) CurvePanelRepaint(app);
}

void Forget(MMDApp* app) noexcept {
#if !MMD_ORIGINAL_PROFILE
    if (editorStamp.id.app == app) editorStamp = {};
    if (overlay) overlay->Detach(app);
    if (app) CancelRateDraft(*app);
#endif
    if (state.id.app != app && !state.drawing) return;
    const auto serial = state.serial, clock = state.clock;
    state = {};
    state.serial = serial + 1;
    state.clock = clock;
}
} // namespace interpolation_ui
} // namespace mikumikustudio
