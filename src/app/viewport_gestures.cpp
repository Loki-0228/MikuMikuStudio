#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "viewport_gestures.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/runtime_log.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace mikumikustudio {
int HitTestViewportTool(MMDApp*, int x, int y);
namespace {
bool Available(MMDApp* app) noexcept {
    return app && app->MainWindow() && !app->FloatingWindow() && !app->PlaybackActive() &&
        !app->RecordingWindow() && !app->ViewportLockedByPlugin() && !app->externalBonePick.active() &&
        !app->sceneRecoveryPending && !app->SceneMutationInProgress() && !app->FrameRangeDialog() &&
        !model_duplicate::IsViewportModelPickPending() && !bake::UiLocked() && !SceneSaveBlocksEdits();
}

// The camera and the model editor share their stored viewpoint. Invalidate
// the observation on a change of authoring context instead of overwriting it.
using Camera = std::array<float, 10>;
Camera Source(MMDApp* app) noexcept {
    return {app->CameraPositionX(), app->CameraPositionY(), app->CameraPositionZ(),
            app->CameraYaw(), app->CameraPitch(), app->CameraRoll(), app->CameraDistance(),
            app->ViewOffsetX(), app->ViewOffsetY(), app->CameraFov()};
}
struct Observation {
    MMDApp* app{};
    HWND window{};
    uint64_t generation{};
    bool camera{};
    int parent{}, bone{};
    CameraAttachmentReference reference{};
    uint8_t projection{};
    Camera source{};
    ViewportObservation view{};

    bool contextCurrent(MMDApp* owner) const noexcept {
        return app == owner && window == app->MainWindow() && generation == app->SceneGeneration() &&
            camera == bool(app->CameraMode()) && parent == app->CameraParentModel() && bone == app->CameraParentBone() &&
            reference == app->CameraReferenceMode() && projection == app->CameraPerspective();
    }
    bool current(MMDApp* owner) const noexcept {
        return contextCurrent(owner) && source == Source(app);
    }
};
struct Sequence {
    uint64_t id{}, revision{};
    RECT rect{};
    POINT down{};
    Observation before{};
    ViewportObservation base{};
    MmsUiGeometryPointV1 anchor{};
    bool pair{}, checked{}, blocked{};
};
thread_local Observation active;
thread_local Sequence sequence;

void Refresh(MMDApp* app) noexcept {
    app->MessageSeen() = 1;
    updates::RequestViewport(app);
}
void Rollback(MMDApp* app) noexcept {
    active = sequence.before.current(app) ? sequence.before : Observation{};
    sequence = {};
    Refresh(app);
}

// Use physical coordinates for the pair's centre. They already include the
// per-window DPI and describe the same viewport used to project HUD hits.
MmsUiGeometryPointV1 Center(const MmsUiContactV1* c, const RECT& rect) noexcept {
    return {(c[0].clientPx.x + c[1].clientPx.x - rect.left - rect.right) / (rect.right - rect.left),
            (rect.top + rect.bottom - c[0].clientPx.y - c[1].clientPx.y) / (rect.bottom - rect.top)};
}
} // namespace

bool ViewportGestureHit(MMDApp* app, int x, int y) noexcept {
    if (!Available(app)) {
        if (app) runtime_log::Trace("GESTURE viewport unavailable playing=%d recording=%d bonePick=%d recovery=%d mutation=%d dialog=%d modelPick=%d bake=%d save=%d",
            int(!!app->PlaybackActive()), int(!!app->RecordingWindow()), int(app->externalBonePick.active()),
            int(app->sceneRecoveryPending), int(app->SceneMutationInProgress()), int(!!app->FrameRangeDialog()),
            int(model_duplicate::IsViewportModelPickPending()), int(bake::UiLocked()), int(SceneSaveBlocksEdits()));
        return false;
    }
    if (GetCapture() || !PtInRect(&app->ViewportRect(), {x, y})) return false;
    const int tool = HitTestViewportTool(app, x, y);
    if (tool) runtime_log::Trace("GESTURE viewport tool=%d", tool);
    return !tool;
}

bool ReadViewportObservation(MMDApp* app, ViewportObservation& out) noexcept {
    if (!app || app != active.app || app->RecordingWindow() || app->PlaybackActive() ||
        app->FloatingWindow() || app->state.followCameraEnabled || app->SceneMutationInProgress() ||
        app->sceneRecoveryPending || !active.current(app)) return false;
    out = active.view;
    return true;
}

bool ViewportObservationCurrent(MMDApp* app) noexcept {
    return app && active.app == app && !sequence.id && active.current(app);
}

void UpdateViewportObservationSource(MMDApp* app) noexcept {
    if (!app || active.app != app || sequence.id || !active.contextCurrent(app)) return;
    active.source = Source(app);
}

bool ResetViewportObservation(MMDApp* app) noexcept {
    if (!app || active.app != app) return false;
    const bool changed = active.current(app) && (active.view.x || active.view.y || active.view.yaw ||
                                                active.view.pitch || active.view.zoom != 1);
    active = {};
    sequence = {};
    if (changed) Refresh(app);
    return changed;
}

bool ViewportGesture(MMDApp* app, const MmsUiGestureEventV1& e, uint32_t dpi) noexcept {
    if (!app || !e.sequenceId) return false;
    const auto* c = static_cast<const MmsUiContactV1*>(e.contacts.data);
    const bool valid = c && e.contacts.stride == sizeof(*c) && e.contacts.count >= 1 && e.contacts.count <= 2;
    if (e.phase == MMS_UI_GESTURE_BEGIN) {
        if (!valid || sequence.id || !Available(app)) return false;
        const RECT rect = app->ViewportRect();
        for (uint64_t i = 0; i < e.contacts.count; ++i) {
            auto point = c[i].clientPx;
            if (!(rect.left <= point.x && point.x < rect.right && rect.top <= point.y && point.y < rect.bottom) ||
                !ViewportGestureHit(app, int(point.x), int(point.y))) return false;
        }
        if (!active.current(app))
            active = {app, app->MainWindow(), app->SceneGeneration(), bool(app->CameraMode()),
                      app->CameraParentModel(), app->CameraParentBone(), app->CameraReferenceMode(),
                      app->CameraPerspective(), Source(app)};
        sequence = {e.sequenceId, app->SceneRevision(), rect,
                    {LONG(c->clientPx.x), LONG(c->clientPx.y)}, active, active.view};
    } else {
        if (app != active.app || e.sequenceId != sequence.id) return false;
        if (e.phase == MMS_UI_GESTURE_CANCEL) {
            Rollback(app);
            return true;
        }
        if (!valid || !Available(app) || !active.current(app) || sequence.revision != app->SceneRevision() ||
            !EqualRect(&sequence.rect, &app->ViewportRect())) {
            Rollback(app);
            return false;
        }
    }
    const bool end = e.phase == MMS_UI_GESTURE_END;
    if (end && e.gesture == MMS_UI_GESTURE_TAP) {
        const POINT point = sequence.down;
        sequence = {};  // Reentrant selection notification must not cancel a completed tap.
        const int slot = PickViewportModel(app, point.x, point.y);
        if (slot >= 0) model_duplicate::SelectViewportModel(app, slot);
        return true;
    }
    if (e.contacts.count == 2 && !sequence.pair) {
        sequence.pair = true;
        sequence.base = active.view;
        sequence.anchor = Center(c, sequence.rect);
    }
    auto next = sequence.base;
    if (app->state.followCameraEnabled || !e.gesture) {
        if (end) sequence = {};
        return true;
    }
    if (sequence.pair && e.contacts.count == 2) {
        auto center = sequence.anchor;
        if (e.gesture & MMS_UI_GESTURE_PAN) {
            if (e.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
                // Keep the fixed cursor as the pinch anchor. The first pair
                // sample may already contain an entire short slide.
                center.x += 2 * e.translationDip.x * dpi / (96.0 * (sequence.rect.right - sequence.rect.left));
                center.y -= 2 * e.translationDip.y * dpi / (96.0 * (sequence.rect.bottom - sequence.rect.top));
            } else center = Center(c, sequence.rect);
        }
        const double ratio = e.gesture & MMS_UI_GESTURE_PINCH ? e.scale : 1;
        next.zoom = float(std::clamp(next.zoom * ratio, 1.0 / 32.0, 32.0));
        const double factor = next.zoom / double(sequence.base.zoom);
        next.x = float(center.x + (sequence.base.x - sequence.anchor.x) * factor);
        next.y = float(center.y + (sequence.base.y - sequence.anchor.y) * factor);
    } else if (!sequence.pair && e.gesture == MMS_UI_GESTURE_DRAG) {
        // Test only once, when a one-finger drag actually clears the slop.
        if (!sequence.checked) {
            sequence.checked = true;
            sequence.blocked = PickViewportModel(app, sequence.down.x, sequence.down.y) >= 0;
        }
        if (!sequence.blocked) {
            next.yaw -= float(.01 * e.translationDip.x);
            next.pitch -= float(.01 * e.translationDip.y);
        }
    }
    if (!std::isfinite(next.x) || !std::isfinite(next.y) || !std::isfinite(next.yaw) ||
        !std::isfinite(next.pitch) || !std::isfinite(next.zoom)) {
        Rollback(app);
        return false;
    }
    active.view = next;
    if (end) sequence = {};
    Refresh(app);
    return true;
}
}

