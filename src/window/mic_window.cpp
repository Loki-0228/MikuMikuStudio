#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/ui_translation.hpp"
// ===========================================================================
// VA 0x00461E00 / 0x00461FA0 - separate ("Mic") window create / destroy pair
// ===========================================================================
// The View > "separate window" toggle (menu 0x118, command 280) moves dialog
// items 536..557 (0x218..0x22D, the left accessory/bone/morph panels) out of
// the main window into a fresh WS_POPUP "MicWindow" and back.  The placement
// dwords it persists (app+658768..658784) are the same ones mmconfig.ini
// restores, so the toggle state and geometry survive restarts.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <shellapi.h>
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/viewport_resize_preview.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/bake_ui_lock.hpp"
#include "bottom_panel_control_paint.hpp"
#include "viewport_pick_input.hpp"
#endif

#include <cstdint>
#include <cstdlib>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "../plugins/native_viewport_history.hpp"
#include "../plugins/native_camera_follow.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/recording_state.hpp"

namespace mikumikustudio {

// WM_COMMAND child dispatch (0x004620A0) - full port in wndproc_stubs.cpp.
void DispatchSeparateWindowCommand(MMDApp* app, unsigned short id);  // VA 0x004620A0, was Sub4620A0
// Viewport overlay layout (0x0040CAC0) - ported in ui_viewport_layout.cpp.
void LayoutViewportPanels(MMDApp* app);  // VA 0x0040CAC0, was Sub40CAC0

// VA 0x00428FF0 - separate-window mouse-move filter (thiscall on app).
// Tracks the cursor inside the detached panel, clears the left/top
// "auto-hide armed" bytes once the pointer crosses the hide margins, and
// raises the moved-flag for the frame driver (drag threshold 50px).
// was Sub428FF0
int FilterSeparateWindowMouseMove(MMDApp* app, int x, int y) {
    if (OwnsCenteredViewportDrag(app)) return 0;
    if (app->boneTrackballDrag) {
        // Captured trackball drags may cross the top or left client edge.
        x = static_cast<std::int16_t>(x);
        y = static_cast<std::int16_t>(y);
    }
    auto& s = *app;
    if (s.state.a06B5 != 0) {          // 0x428FF6
        // original: (int)(sub1D574+120048 /*viewScale, render scale*/ *
        // 200.0) via __ftol2_sse
        const int edgeBand = static_cast<int>(s.Renderer()->viewScale * 200.0f);
        if (x > s.ViewportRect().right - edgeBand)                  // 0x429028
            return edgeBand;
        s.state.a06B5 = 0;              // 0x42902E
    }
    int result = y;
    if (s.state.a06B4 != 0) {                                       // 0x429034
        if (y > s.ViewportRect().bottom)                            // 0x42904A
            return result;
        s.state.a06B4 = 0;                                          // 0x429050
    }
    if (s.MouseX() != x || s.MouseY() != y) {                      // 0x42906F
        const bool first = s.state.separateWindowMouseSeen == 0;
        s.MouseX() = x;                                             // 0x429077
        s.MouseY() = y;                                             // 0x42907A
        if (!first) {
            const int dy = std::abs(s.PreviousMouseY() - static_cast<int>(y));
            const int dx = std::abs(s.PreviousMouseX() - static_cast<int>(x));
            // 0x429090: OFSUB/SF/ZF flag algebra on the unsigned deltas
            // reduces to "either axis moved more than 50 px".
            if (dx > 50 || dy > 50)                                // 0x429096
                s.state.mouseJumped = 1;                              // 0x4290AC
            s.PreviousMouseX() = x;                                // 0x4290B4
            s.PreviousMouseY() = y;                                // 0x4290B7
            s.state.separateWindowMouseSeen = 0;          // 0x4290BA
        }
        if (s.ViewportToolHovered() == 1) {                      // 0x4290C6
            SetCursor(LoadCursorA(nullptr,
                                  reinterpret_cast<LPCSTR>(0x7F89))  // IDC_SIZEALL
            );                                                     // 0x4290CE
            result = 1;
        }
    }
    return result;
}

namespace {

// A PMM load that already replaced the native scene can fail its recovery
// reset; the half-loaded scene then stays quarantined (see
// MMDApp::sceneRecoveryPending) until a reset completes.  The detached panels
// must take no edits meanwhile.  Drop the input that would edit them or start
// a viewport gesture; this runs ahead of plugins::HandleBoundViewportMessage
// and of the mouse-modifier stores below, so neither can latch gesture or
// modifier state for the scene.  Close requests, the system menu
// (Alt+Space/Alt+F4), Escape, capture loss and the window-lifetime, layout
// and paint messages keep their normal path.
//
// The recovery reset drives its own child controls synchronously (BM_CLICK and
// edit notifications), so those control commands keep the ordinary dispatch
// while the reset's scene mutation is in progress, exactly like MainWndProc.
bool SceneRecoveryBlocksMicInput(const MMDApp& app, UINT msg, WPARAM wParam,
                                 LPARAM lParam) noexcept {
    if (!app.sceneRecoveryPending) return false;
    if (msg == WM_NOTIFY || msg == WM_HSCROLL || msg == WM_VSCROLL) return true;
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return true;
    if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) {
        // Alt+Space / Alt+F4 are system-window keys: DefWindowProc turns them
        // into the system menu and SC_CLOSE.
        if (msg >= WM_SYSKEYDOWN && msg <= WM_SYSDEADCHAR) return false;
        // Escape only cancels an in-flight gesture or leaves fullscreen.
        return !(msg == WM_KEYDOWN && wParam == VK_ESCAPE);
    }
    // Only a child control driven by the recovery reset's scene mutation may
    // pass through WM_COMMAND; a menu/accelerator command (lParam 0) is
    // dropped like every other edit input.
    if (msg == WM_COMMAND) return !(app.SceneMutationInProgress() && lParam != 0);
    return false;
}

}  // namespace

// VA 0x00466A10 - separate ("Mic") window procedure.
LRESULT CALLBACK MicWndProc(HWND hwnd, UINT msg, WPARAM wParam,
                            LPARAM lParam) {
    updates::MessageScope dispatchScope(hwnd, msg, wParam);
    MMDApp* app = g_Block;
    if (msg == WM_CREATE) DragAcceptFiles(hwnd, TRUE);
    if (msg == WM_DROPFILES) {
        // The main window owns drop handling, including the busy guards and HDROP cleanup.
        const HWND main = app ? app->MainWindow() : nullptr;
        if (main != hwnd && IsWindow(main)) return SendMessageW(main, msg, wParam, lParam);
        DragFinish(reinterpret_cast<HDROP>(wParam));
        return 0;
    }
    updates::ObserveMessage(app, msg, wParam, lParam);
    auto& s = *app;
#if !MMD_ORIGINAL_PROFILE
    const bool replayClose = msg == kSceneCloseReplayMessage;
    const bool closeRequest = replayClose || msg == WM_CLOSE || (msg == WM_SYSCOMMAND && (wParam & 0xfff0) == SC_CLOSE);
    if (msg == WM_NCDESTROY) {
        s.deferredSceneFloatingClose = nullptr;
        s.sceneFloatingClosePosted = false;
    }
    if (replayClose) {
        if (!s.sceneFloatingClosePosted || s.deferredSceneFloatingClose != hwnd) return 0;
        s.sceneFloatingClosePosted = false;
    }
    if (closeRequest) {
        if (s.sceneFloatingCloseProcessing) return 0;
        if (SceneCloseBlocked(s)) { s.deferredSceneFloatingClose = hwnd; return 0; }
        if (!replayClose && (s.sceneFloatingClosePosted || s.deferredSceneFloatingClose)) return 0;
        s.deferredSceneFloatingClose = nullptr;
        s.sceneFloatingCloseProcessing = true;
        msg = WM_CLOSE; wParam = 0; lParam = 0;
    }
    struct CloseGuard {
        MMDApp& app; bool active;
        ~CloseGuard() { if (active) { app.sceneFloatingCloseProcessing = false; RetryDeferredSceneCloses(app); } }
    } closeGuard{s, closeRequest};
#endif
    // Startup can pump messages while a graph still owns borrowed resources.
    // Queued detached-panel commands must obey the same busy scope as main.
    if ((recording_state::Guard::Active(app, recording_state::Operation::Start) ||
         recording_state::Stopping(app) ||
         recording_state::Guard::Active(s.Recorder(), recording_state::Operation::GraphTeardown)) &&
        (msg == WM_COMMAND || msg == WM_NOTIFY || msg == WM_CLOSE ||
         msg == WM_HSCROLL || msg == WM_VSCROLL ||
         (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
         (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
         (msg == WM_SYSCOMMAND && (wParam & 0xfff0) == SC_CLOSE)))
        return 0;
    // A quarantined scene must not take an edit or start a gesture.  This runs
    // before plugins::HandleBoundViewportMessage can latch a viewport/HUD
    // gesture and write the mouse modifiers it carries, and before the
    // mouse-modifier stores in the dispatch below.  WM_CLOSE/SC_CLOSE, the
    // system menu, the remaining window-lifetime/layout/paint messages, the
    // system keys, Escape and the recovery reset's own callbacks keep their
    // normal path.
    if (SceneRecoveryBlocksMicInput(s, msg, wParam, lParam)) return 0;
#if !MMD_ORIGINAL_PROFILE
    // Disabling the detached window does not discard already queued messages.
    // A bake pumps those messages while it borrows private scene state; closing
    // here would destroy the HWND subsequently restored by that scene snapshot.
    // Keep resize/paint and capture-loss cleanup available, like the main HWND.
    if (bake::UiLocked() &&
        (msg == WM_COMMAND || msg == WM_NOTIFY || msg == WM_CLOSE ||
         msg == WM_HSCROLL || msg == WM_VSCROLL ||
         (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
         (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
         (msg == WM_SYSCOMMAND && (wParam & 0xfff0) == SC_CLOSE)))
        return 0;
    // Keyboard focus can remain here while the pointer is over a main-window slider.
    if (msg == WM_MOUSEWHEEL && ui::BlockFloatingWheel(s, hwnd, lParam)) return 0;
    static thread_local ViewportPickInput pickInput;
    if (pickInput.Route(s, hwnd, msg, wParam, lParam)) return 0;
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) &&
        pickInput.BeginLeft(s, hwnd, wParam, lParam)) return 0;
#endif
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_LBUTTONDBLCLK || msg == WM_MOUSEMOVE) {
        s.ShiftModifierState() = (wParam & MK_SHIFT) != 0 ? 3 : 0;
        s.CtrlModifierState() = (wParam & MK_CONTROL) != 0 ? 3 : 0;
    }
    switch (msg) {
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wParam) == hwnd && LOWORD(lParam) == HTCLIENT) {
#if !MMD_ORIGINAL_PROFILE
            if (model_duplicate::IsViewportModelPickPending()) {
                SetCursor(LoadCursorA(nullptr, IDC_CROSS));
                return TRUE;
            }
#endif
            SetCursor(LoadCursorA(nullptr, s.ViewportToolHovered() ? IDC_SIZEALL : IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    case WM_MOUSEMOVE:                                             // 0x466A36
        if (build_profile::original) s.MessageSeen() = 1;          // 0x466BDB
        FilterSeparateWindowMouseMove(app, LOWORD(lParam), HIWORD(lParam));  // 0x466BF6
        return 0;
    case WM_CLOSE: {                                               // 0x466B8A
        SaveFlagSubsystem(app);                                    // 0x466BBD
        return 0;
    }
    case WM_COMMAND:                                               // 0x466B91
#if !MMD_ORIGINAL_PROFILE
        if (LOWORD(wParam) == panel::kFollowCameraCheckbox &&
            plugins::TrySetBoundCameraFollow(app,
                IsDlgButtonChecked(hwnd, panel::kFollowCameraCheckbox) == BST_CHECKED)) return 0;
#endif
        DispatchSeparateWindowCommand(app, LOWORD(wParam));  // 0x466B9E
        return 0;
    case WM_PAINT: {                                               // 0x466AB7
        if (s.sceneRecoveryPending) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        RECT rc;
        GetClientRect(hwnd, &rc);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (!build_profile::original) {
            const bool retained = viewport_resize_preview::Paint(app, hwnd, hdc);
            const RECT frame = retained ? viewport_resize_preview::Target(app) : FramePresentationRect(app);
            ExcludeClipRect(hdc, frame.left, frame.top, frame.right, frame.bottom);
        }
        // Black out the four regions the detached panels no longer cover
        // (the auto-hide margins saved at app+0xA0D40..0xA0D4C).
        const RECT& viewport = s.ViewportRect();
        BitBlt(hdc, 0, 0, rc.right, viewport.top, 0, 0, 0, 0x42);
        BitBlt(hdc, 0, 0, viewport.left, rc.bottom,
               0, 0, 0, 0x42);
        BitBlt(hdc, viewport.right, 0,
               rc.right, rc.bottom, 0, 0, 0, 0x42);
        BitBlt(hdc, 0, viewport.bottom,
               rc.right, rc.bottom, 0, 0, 0, 0x42);
        HandlePaletteChanged2(hdc);                                // 0x466B60
        EndPaint(hwnd, &ps);
        if (!build_profile::original) updates::Exposed(app, hwnd, ps.rcPaint);
        return 0;
    }
    case WM_MOVE:                                                  // 0x466A96
        RefreshSeparateWindowViewport(app);                                            // 0x466A96
        return 0;
    case WM_SIZE:                                                  // 0x466A5C
        s.MessageSeen() = 1;                                      // 0x466A5C
        RefreshSeparateWindowViewport(app);                                            // 0x466A6C
        LayoutViewportPanels(app);                                 // 0x466A77
        return 0;
    case WM_MOUSEACTIVATE:                                         // 0x466C6E
        // The quarantined scene must not activate a hover/drag gesture; the
        // click is eaten rather than forwarded to HandleMouseActivate.
        if (s.sceneRecoveryPending) return MA_ACTIVATEANDEAT;
        if (LOWORD(lParam) != HTCLIENT)
            return DefWindowProcA(hwnd, msg, wParam, lParam);
        HandleMouseActivate(app);
        return MA_ACTIVATE;
    case WM_LBUTTONDOWN:                                           // 0x466C4E
    case WM_LBUTTONDBLCLK:
#if !MMD_ORIGINAL_PROFILE
        if (model_duplicate::IsViewportModelPickPending()) {
            const int x = static_cast<std::int16_t>(LOWORD(lParam));
            const int y = static_cast<std::int16_t>(HIWORD(lParam));
            model_duplicate::HandleViewportModelPickClick(app, hwnd, x, y);
            return 0;
        }
#endif
        s.MouseX() = static_cast<std::int16_t>(LOWORD(lParam));
        s.MouseY() = static_cast<std::int16_t>(HIWORD(lParam));
        SetCapture(s.FloatingWindow());
        SetFocus(hwnd);
        if (s.externalBonePick.active() || !HandleViewportToolPress(app))
            HandleViewportBonePress(app, (wParam & MK_SHIFT) != 0);
        return 0;
    case WM_RBUTTONDBLCLK:
        s.MouseX() = static_cast<std::int16_t>(LOWORD(lParam));
        s.MouseY() = static_cast<std::int16_t>(HIWORD(lParam));
        HandleViewportRightDoubleClick(app);
        return 0;
#if !MMD_ORIGINAL_PROFILE
    case WM_RBUTTONUP:
        if (GetCapture() == hwnd) ReleaseCapture();
        return DefWindowProcA(hwnd, msg, wParam, lParam);
#endif
    case WM_CAPTURECHANGED:
        HandleViewportToolRelease(app);
        return 0;
    case WM_LBUTTONUP:                                             // 0x466C27
        if (s.BoneBoxSelectionActive() != 0 || s.boneSelectionDrag.model != nullptr) {
            s.MouseX() = static_cast<std::int16_t>(LOWORD(lParam));
            s.MouseY() = static_cast<std::int16_t>(HIWORD(lParam));
        }
        HandleViewportToolRelease(app);
        // Capture may already belong to another window after cancellation.
        // A queued release from this viewport must not release that owner.
        if (GetCapture() == hwnd)
            ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL:                                            // 0x466C8C
        // x87 double math then float store: angle += wheel * 0.05.
        s.CameraDistance() = static_cast<float>(
            static_cast<double>(static_cast<short>(HIWORD(wParam))) *
                0.05000000074505806 +
            static_cast<double>(s.CameraDistance()));
        PostViewRefresh(app);                                      // 0x466D00
        return 0;
    case 792 /* WM_PRINTCLIENT */:                                   // 0x466CBC: Defect B2-12.
        if (s.sceneRecoveryPending) return 0;
        HandlePaletteChanged2(reinterpret_cast<HDC>(wParam));
        return 0;
    default:
        return DefWindowProcA(hwnd, msg, wParam, lParam);          // 0x466A51
    }
}

void InitFlagSubsystem(MMDApp* app) {
    auto& s = *app;
    HWND mic = CreateWindowExA(                                   // 0x461E3C
        8 /*WS_EX_TOPMOST*/, "MicWindow", "MMD",
        0x80CF0000u,      // WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_THICKFRAME
                          // |WS_MINIMIZEBOX|WS_MAXIMIZEBOX
        s.SeparateWindowX(), s.SeparateWindowY(),
        s.SeparateWindowWidth(), s.SeparateWindowHeight(),
        nullptr, nullptr,
        static_cast<HINSTANCE>(s.HInstance()), nullptr);
    s.FloatingWindow() = mic;                                     // 0x461E44
    if (!mic) {
        HWND main = s.MainWindow();
        if (s.EnglishUI())                                        // 0xA0B4C
            LegacyUiMessageBoxA(main, "CreateWindow failed",
                        "create separate window", 0);
        else
            LegacyUiMessageBoxA(main, "CreateWindow failed",
                        "\x95\xca\x91\x8b\x8d\xec\x90\xac", 0);  // 0x52E640 JP caption
        return;
    }

    ShowWindow(mic, s.SeparateWindowMaximized() == 1
                     ? SW_MAXIMIZE
                     : SW_SHOW);                                  // 0x461E98
    UpdateWindow(s.FloatingWindow());                              // 0x461EAD
    CheckMenuItem(GetMenu(s.MainWindow()), 0x118, 8 /*MF_CHECKED*/);  // 0x461ECA

    // Stash the main-window client width and lay the panels out against the
    // full client area while they are detached.
    HWND main = s.MainWindow();
    s.SeparateWindowSidebarWidth() = s.SidebarWidth();
    RECT rc;                                                       // 0x461EE8
    GetClientRect(main, &rc);
    s.SidebarWidth() = rc.right - 3;                              // 0x461F03
    if ((GetMenuState(GetMenu(main), 0x119, 0) & 8) == 0)         // 0x461F14
        SetWindowPos(s.FloatingWindow(),
                     reinterpret_cast<HWND>(static_cast<intptr_t>(-2)) /*HWND_TOPMOST*/,
                     0, 0, 0, 0, 0x43 /*SWP_* keep-size activate*/);  // 0x461F29
    for (int id = 536; id <= 557; ++id)                            // 0x461F3B
        SetParent(GetDlgItem(main, id),
                  s.FloatingWindow());                            // 0x461F52

    RelayoutSidebarControls(app);                                                // 0x461F61
    PanelPaint(app);                                               // 0x461F68
    InvalidateRect(main, nullptr, FALSE);                          // 0x461F7E
    InvalidateRect(s.FloatingWindow(),
                   nullptr, FALSE);                                // 0x461F8B
}

void SaveFlagSubsystem(MMDApp* app) {
    auto& s = *app;
    HWND main = s.MainWindow();
    for (int id = 536; id <= 557; ++id)                            // 0x461FB5
        SetParent(GetDlgItem(s.FloatingWindow(), id),
                  main);                                           // 0x461FD2

    WINDOWPLACEMENT wndpl;                                         // 0x461FF3
    wndpl.length = 44;
    GetWindowPlacement(s.FloatingWindow(), &wndpl);
    s.SeparateWindowX() = wndpl.rcNormalPosition.left;
    s.SeparateWindowY() = wndpl.rcNormalPosition.top;
    s.SeparateWindowWidth() = wndpl.rcNormalPosition.right - wndpl.rcNormalPosition.left;
    s.SeparateWindowHeight() = wndpl.rcNormalPosition.bottom - wndpl.rcNormalPosition.top;
    s.SeparateWindowMaximized() = wndpl.showCmd == SW_SHOWMAXIMIZED;
    DestroyWindow(s.FloatingWindow());                             // 0x46203A
    s.FloatingWindow() = nullptr;

    CheckMenuItem(GetMenu(main), 0x118, 0 /*MF_UNCHECKED*/);       // 0x46205F
    s.SidebarWidth() = s.SeparateWindowSidebarWidth();
    // Closing the detached window must still restore its controls and HWND
    // ownership when recovery failed. Its timeline paint reads model keys,
    // though, so leave that refresh to the next successful scene reset.
    if (!s.sceneRecoveryPending) PanelPaint(app);                  // 0x462073
    InvalidateRect(main, nullptr, FALSE);                          // 0x462083
    RelayoutSidebarControls(app);                                                // 0x462090
}

}  // namespace mikumikustudio
