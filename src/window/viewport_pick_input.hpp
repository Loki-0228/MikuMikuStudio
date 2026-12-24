#pragma once
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "../plugins/native_viewport_history.hpp"

namespace mikumikustudio {

int HitTestViewportTool(MMDApp*, int x, int y);

// Both window procedures must arbitrate clicks before a camera gesture
// takes capture, and finish a drag transaction before editing a bone.
class ViewportPickInput {
    inline static thread_local const ViewportPickInput* reserved = nullptr;
    MMDApp* target = nullptr;
    enum class Left { Idle, Click, Drag };
    Left left = Left::Idle;
    bool rightPress = false;
    bool boundPress = false;
    bool consumeAltRelease = false;
    POINT start{};
    const mdl::ModelRecord* source = nullptr;
    bool boneMode = false;

    static bool Available(MMDApp& app, bool pickBone) {
        if (app.PlaybackActive() || app.sceneRecoveryPending ||
            app.ViewportLockedByPlugin() || app.externalBonePick.active() ||
            app.RecordingWindow() || app.SceneMutationInProgress() || bake::UiLocked() ||
            SceneSaveBlocksEdits() || model_duplicate::IsViewportModelPickPending())
            return false;
        if (!pickBone) return true;
        return !app.CameraMode() && app.SelectedModelSlot() < kModelSlotCount && app.SelectedModel();
    }
    bool CanStart(MMDApp& app, HWND owner, POINT point, unsigned button, WPARAM wp) {
        // In camera mode there is no active bone edit target; fall back to picking objects.
        boneMode = viewport_corner_settings::ShortcutViewportPickBoneEnabled() && !app.CameraMode();
        if (GetCapture() || (app.FloatingWindow() && owner != app.FloatingWindow()) ||
            !PtInRect(&app.ViewportRect(), point) || !Available(app, boneMode) ||
            !shortcut_settings::MatchesSurfacePick(button, wp)) return false;
        if (!boneMode) {
            source = nullptr;
            return true;
        }
        source = mdl::Mdl(app.SelectedModel());
        return source && source->boneTable && source->boneCount > 0;
    }
    bool Dragged(POINT point) const {
        const auto dx = std::int64_t(point.x) - start.x;
        const auto dy = std::int64_t(point.y) - start.y;
        return dx * dx + dy * dy > 16;
    }
    void Pick(MMDApp& app, HWND owner, POINT point) const {
        if (!Available(app, boneMode) || !PtInRect(&app.ViewportRect(), point)) return;
        if (boneMode) {
            if (mdl::Mdl(app.SelectedModel()) == source)
                PickBoneAtViewportPoint(&app, point.x, point.y);
            return;
        }
        model_duplicate::HandleViewportShortcutModelPick(&app, owner, point.x, point.y);
    }

public:
    static bool OwnsButton(MMDApp* app) { return reserved && reserved->target == app; }
    void ConsumeCurrentAltRelease() { consumeAltRelease = (GetKeyState(VK_MENU) & 0x8000) != 0; }

    // Fresh left presses reach here after the plugin and curve input routers.
    bool BeginLeft(MMDApp& app, HWND owner, WPARAM wp, LPARAM lp) {
        const POINT point{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        if (!CanStart(app, owner, point, VK_LBUTTON, wp) || HitTestViewportTool(&app, point.x, point.y))
            return false;
        SetFocus(owner);
        SetCapture(owner);
        if (GetCapture() != owner) return true;
        start = point;
        ConsumeCurrentAltRelease();
        left = Left::Click;
        target = &app;
        reserved = this;
        app.LeftMouseButtonState() = 0;
        return true;
    }

    bool Route(MMDApp& app, HWND owner, UINT message, WPARAM wp, LPARAM lp) {
        const bool focusLost = message == WM_KILLFOCUS || message == WM_NCDESTROY ||
            (message == WM_ACTIVATEAPP && !wp);
        // Alt may be released before the mouse. Consume only this Alt-up,
        // never a later SC_KEYMENU from F10 or a menu mnemonic.
        if (focusLost || (message == WM_SYSKEYDOWN && wp == VK_MENU && !(lp & (LPARAM(1) << 30))))
            consumeAltRelease = false;
        if ((message == WM_SYSKEYUP || message == WM_KEYUP) && wp == VK_MENU && consumeAltRelease) {
            consumeAltRelease = false;
            return true;
        }
        const bool escape = message == WM_KEYDOWN && wp == VK_ESCAPE;
        const bool cancel = message == WM_CANCELMODE || message == WM_CAPTURECHANGED || focusLost || escape;
        const bool rightDown = message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK;
        const POINT point{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        if (left != Left::Idle) {
            if (left == Left::Click && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP) && Dragged(point)) {
                left = Left::Drag;
                // Hand a box drag back to the existing move/release handlers
                // without selecting the bone underneath the initial press.
                if (GetCapture() == owner && Available(app, false) &&
                    (app.EditMode() == ViewportEditMode::BoneBox ||
                     (app.EditMode() == ViewportEditMode::Bone && (wp & (MK_SHIFT | MK_CONTROL))))) {
                    left = Left::Idle;
                    reserved = nullptr;
                    app.BoneBoxStartX() = start.x;
                    app.BoneBoxStartY() = start.y;
                    app.BoneBoxSelectionActive() = 1;
                    app.LeftMouseButtonState() = 3;
                    return false;
                }
            }
            if (message == WM_MOUSEMOVE) return true;
            if (cancel || message == WM_LBUTTONUP || rightDown) {
                const bool click = message == WM_LBUTTONUP && left == Left::Click &&
                    target == &app && GetCapture() == owner;
                left = Left::Idle;
                reserved = nullptr;
                if (GetCapture() == owner && message != WM_CAPTURECHANGED) ReleaseCapture();
                if (click) Pick(app, owner, point);
                return message == WM_LBUTTONUP || rightDown || escape;
            }
        }
        if ((rightDown || escape) && model_duplicate::IsViewportModelPickPending()) {
            rightPress = false;
            if (reserved == this) reserved = nullptr;
            model_duplicate::CancelViewportModelPick();
            return true;
        }
        if (rightDown) {
            start = point;
            rightPress = CanStart(app, owner, point, VK_RBUTTON, wp);
            if (rightPress) {
                // CS_DBLCLKS replaces the second down. Reserve the same drag
                // as on the first click instead of toggling bone selection.
                message = WM_RBUTTONDOWN;
                ConsumeCurrentAltRelease();
            }
        } else if (cancel) {
            rightPress = false;
        }
        if (rightPress && (message == WM_MOUSEMOVE || message == WM_RBUTTONUP)) {
            if (Dragged(point)) rightPress = false;
            else if (message == WM_MOUSEMOVE) return true;
        }
        if (!rightPress && reserved == this && left == Left::Idle) reserved = nullptr;
        if (message != WM_RBUTTONUP || !rightPress) {
            const bool handled = plugins::HandleBoundViewportMessage(app, owner, message, wp, lp);
            if (message == WM_RBUTTONDOWN) {
                boundPress = handled;
                if (rightPress) {
                    if (!handled) SetCapture(owner);
                    if (GetCapture() != owner) rightPress = false;
                    else {
                        target = &app;
                        reserved = this;
                        app.RightMouseButtonState() = 0;
                    }
                    return true;
                }
            }
            return handled;
        }
        // Do not sample a small release delta as a second, unrelated orbit
        // edit. Release the reserved drag before opening the bone transaction.
        rightPress = false;
        reserved = nullptr;
        if (boundPress) {
            if (!plugins::AllowViewportModelPreview(app, WM_RBUTTONDOWN) ||
                !plugins::CancelViewportModelGesture(app)) return true;
        } else if (GetCapture() == owner) {
            ReleaseCapture();
        }
        Pick(app, owner, point);
        return true;
    }
};

}  // namespace mikumikustudio
