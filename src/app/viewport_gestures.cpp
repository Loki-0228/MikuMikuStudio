#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "viewport_gestures.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/camera_projection.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/ported_funcs.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace mikumikustudio {
int HitTestViewportTool(MMDApp*, int x, int y);
namespace {
constexpr float kMinAbsDistance = 0.05f;
constexpr float kMaxAbsDistance = 10000.0f;

bool Available(MMDApp* app) noexcept {
    return app && app->MainWindow() && !app->FloatingWindow() && !app->PlaybackActive() &&
        !app->RecordingWindow() && !app->ViewportLockedByPlugin() && !app->externalBonePick.active() &&
        !app->sceneRecoveryPending && !app->SceneMutationInProgress() && !app->FrameRangeDialog() &&
        !model_duplicate::IsViewportModelPickPending() && !bake::UiLocked() && !SceneSaveBlocksEdits();
}

using Camera = std::array<float, 10>;
Camera ReadCamera(MMDApp* app) noexcept {
    return {app->CameraPositionX(), app->CameraPositionY(), app->CameraPositionZ(),
            app->CameraYaw(), app->CameraPitch(), app->CameraRoll(), app->CameraDistance(),
            app->ViewOffsetX(), app->ViewOffsetY(), app->CameraFov()};
}
void WriteCamera(MMDApp* app, const Camera& c) noexcept {
    app->CameraPositionX() = c[0];
    app->CameraPositionY() = c[1];
    app->CameraPositionZ() = c[2];
    app->CameraYaw() = c[3];
    app->CameraPitch() = c[4];
    app->CameraRoll() = c[5];
    app->CameraDistance() = c[6];
    app->ViewOffsetX() = c[7];
    app->ViewOffsetY() = c[8];
    app->CameraFov() = c[9];
}

struct Sequence {
    MMDApp* app{};
    HWND window{};
    uint64_t id{}, generation{}, revision{};
    RECT rect{};
    POINT down{};
    bool cameraMode{};
    int parent{}, bone{};
    CameraAttachmentReference reference{};
    uint8_t projection{};
    Camera start{};
    Camera base{};
    MmsUiGeometryPointV1 anchor{};
    bool pair{}, checked{}, blocked{};

    bool contextCurrent(MMDApp* owner) const noexcept {
        return owner && app == owner && window == owner->MainWindow() && generation == owner->SceneGeneration() &&
            cameraMode == bool(owner->CameraMode()) && parent == owner->CameraParentModel() &&
            bone == owner->CameraParentBone() && reference == owner->CameraReferenceMode() &&
            projection == owner->CameraPerspective();
    }
};
thread_local Sequence sequence;

void Refresh(MMDApp* app) noexcept {
    app->MessageSeen() = 1;
    PostViewRefresh(app);
    updates::RequestViewport(app);
}
void Rollback(MMDApp* app) noexcept {
    if (sequence.id && sequence.contextCurrent(app)) WriteCamera(app, sequence.start);
    sequence = {};
    Refresh(app);
}

// Use physical coordinates for the pair's centre. They already include the
// per-window DPI and describe the same viewport used to project HUD hits.
MmsUiGeometryPointV1 Center(const MmsUiContactV1* c, const RECT& rect) noexcept {
    return {(c[0].clientPx.x + c[1].clientPx.x - rect.left - rect.right) / (rect.right - rect.left),
            (rect.top + rect.bottom - c[0].clientPx.y - c[1].clientPx.y) / (rect.bottom - rect.top)};
}

// Transform eye-space shift (dx, dy, 0) into world CameraPosition delta via R^T
// so moving focus produces the exact same screen displacement as moving eye.
void ApplyWorldPanFromEyeDelta(MMDApp* app, const Camera& base, float dEyeX, float dEyeY, Camera& next) noexcept {
    float basis[16]{}, world[16]{};
    const float focus[3] = {base[0], base[1], base[2]};
    if (!camera_projection::OrbitWorldLH(focus, base[3], base[4], base[5], nullptr, basis, world)) {
        next[7] = base[7] + dEyeX;
        next[8] = base[8] + dEyeY;
        return;
    }
    // Row-major R^T * [dEyeX, dEyeY, 0] == [dEyeX * R[0][0] + dEyeY * R[0][1], ...]
    next[0] = base[0] + dEyeX * basis[0] + dEyeY * basis[1];
    next[1] = base[1] + dEyeX * basis[4] + dEyeY * basis[5];
    next[2] = base[2] + dEyeX * basis[8] + dEyeY * basis[9];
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

bool CancelActiveViewportGesture(MMDApp* app) noexcept {
    if (!app || !sequence.id || sequence.app != app) return false;
    Rollback(app);
    return true;
}

bool ViewportGesture(MMDApp* app, const MmsUiGestureEventV1& e, uint32_t dpi) noexcept {
    if (!app || !e.sequenceId) return false;
    const auto* c = static_cast<const MmsUiContactV1*>(e.contacts.data);
    const bool valid = c && e.contacts.stride == sizeof(*c) && e.contacts.count >= 1 && e.contacts.count <= 2;
    if (e.phase == MMS_UI_GESTURE_BEGIN) {
        if (!valid || sequence.id || !Available(app)) return false;
        const RECT rect = app->ViewportRect();
        if (rect.right <= rect.left || rect.bottom <= rect.top) return false;
        for (uint64_t i = 0; i < e.contacts.count; ++i) {
            auto point = c[i].clientPx;
            if (!(rect.left <= point.x && point.x < rect.right && rect.top <= point.y && point.y < rect.bottom) ||
                !ViewportGestureHit(app, int(point.x), int(point.y))) return false;
        }
        const Camera current = ReadCamera(app);
        sequence = {app, app->MainWindow(), e.sequenceId, app->SceneGeneration(), app->SceneRevision(),
                    rect, {LONG(c->clientPx.x), LONG(c->clientPx.y)}, bool(app->CameraMode()),
                    app->CameraParentModel(), app->CameraParentBone(), app->CameraReferenceMode(),
                    app->CameraPerspective(), current, current};
    } else {
        if (app != sequence.app || e.sequenceId != sequence.id) return false;
        if (e.phase == MMS_UI_GESTURE_CANCEL) {
            Rollback(app);
            return true;
        }
        if (!valid || !Available(app) || !sequence.contextCurrent(app) || sequence.revision != app->SceneRevision() ||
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
        sequence.base = ReadCamera(app);
        sequence.anchor = Center(c, sequence.rect);
    }
    Camera next = sequence.base;
    if (!e.gesture) {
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
        const float deltaNdcX = float(center.x - sequence.anchor.x);
        const float deltaNdcY = float(center.y - sequence.anchor.y);
        const float ratio = (e.gesture & MMS_UI_GESTURE_PINCH) ? float(e.scale) : 1.0f;
        const float width = float(sequence.rect.right - sequence.rect.left);
        const float height = float(sequence.rect.bottom - sequence.rect.top);
        const float aspect = width / height;
        const bool ortho = sequence.projection != 0;
        const bool attached = (sequence.cameraMode || app->state.followCameraEnabled) &&
            sequence.parent >= 0 && app->CameraAttachmentTransformSuppressed() == 0;
        const float baseDistance = attached ? sequence.base[2] : sequence.base[6];
        const float distInput = (baseDistance == 0.f) ? -kMinAbsDistance : baseDistance;
        float nextDist = distInput, dEyeX = 0.f, dEyeY = 0.f;
        if (!camera_projection::ApplyAnchoredPinch(
                distInput, sequence.base[9], aspect, ortho,
                float(sequence.anchor.x), float(sequence.anchor.y),
                deltaNdcX, deltaNdcY, ratio,
                kMinAbsDistance, kMaxAbsDistance,
                nextDist, dEyeX, dEyeY)) {
            Rollback(app);
            return false;
        }
        if (attached) {
            next[0] = sequence.base[0] + dEyeX;
            next[1] = sequence.base[1] + dEyeY;
            next[2] = nextDist;
        } else if (sequence.cameraMode && sequence.reference == CameraAttachmentReference::None) {
            next[6] = nextDist;
            ApplyWorldPanFromEyeDelta(app, sequence.base, dEyeX, dEyeY, next);
        } else {
            next[6] = nextDist;
            next[7] = sequence.base[7] + dEyeX;
            next[8] = sequence.base[8] + dEyeY;
        }
    } else if (!sequence.pair && e.gesture == MMS_UI_GESTURE_DRAG) {
        // Test only once, when a one-finger drag actually clears the slop.
        if (!sequence.checked) {
            sequence.checked = true;
            sequence.blocked = PickViewportModel(app, sequence.down.x, sequence.down.y) >= 0;
        }
        if (!sequence.blocked) {
            next[3] = sequence.base[3] - float(.01 * e.translationDip.x);
            next[4] = sequence.base[4] - float(.01 * e.translationDip.y);
        }
    }
    for (float v : next) {
        if (!std::isfinite(v)) {
            Rollback(app);
            return false;
        }
    }
    WriteCamera(app, next);
    if (end) sequence = {};
    Refresh(app);
    return true;
}
}

