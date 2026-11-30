#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/viewport_resize_preview.hpp"
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/test_window_mode.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/menu_command_ids.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "device_lost_wait.hpp"
#include <native_ui/update.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace mikumikustudio::updates {
namespace {
constexpr UINT kWake = WM_APP + 0x73;
constexpr UINT kPlaybackViewportReady = WM_APP + 0x74;
struct State {
    MMDApp* app = nullptr;
    HWND wake = nullptr;
    // High-resolution waitable timer used for every short frame wait, not
    // just playback: a message timeout alone rounds up to the system timer
    // tick (15.6 ms by default).
    HANDLE waitTimer = nullptr;
    native_ui::UpdateCoordinator queue;
    uint64_t generation = 0, geometry = 1, nextTick = 0;
    uint64_t previousTick = 0;
    double periodRemainder = 0.0;
    unsigned messageDepth = 0;
    bool playbackViewportReady = false, legacyViewportRetry = false;
    bool deletePromptRepaint = false;
    bool draining = false, frame = false, posted = false, sizeMove = false, repaintOnly = false;
} state;

uint64_t Now() {
    // GetTickCount64 can advance in roughly 16 ms steps even when the timer
    // period is 1 ms. Using it for a 16 ms deadline can halve preview cadence.
    // QPC is monotonic on supported Windows versions and also avoids the
    // 32-bit multimedia clock wrap in playback anchors.
    struct Clock {
        LARGE_INTEGER frequency{}, origin{};
        uint64_t epoch = GetTickCount64();
        uint64_t last = epoch;
        bool precise = QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 && QueryPerformanceCounter(&origin);
    };
    static Clock clock;
    LARGE_INTEGER counter{};
    if (!clock.precise || !QueryPerformanceCounter(&counter)) return clock.last = std::max<uint64_t>(clock.last, GetTickCount64());
    const auto elapsed = uint64_t(std::max<LONGLONG>(0, counter.QuadPart - clock.origin.QuadPart));
    const auto frequency = uint64_t(clock.frequency.QuadPart);
    return clock.last = std::max(clock.last, clock.epoch + (elapsed / frequency) * 1000 + (elapsed % frequency) * 1000 / frequency);
}

bool Exporting(MMDApp* app) {
    return app->RecordingWindow() && (app->FrameStepPlayback() || app->state.recordPlaybackStartPending ||
        D3D12StillExportRequested(app) || (test_window_mode::background && image_sequence::StillActive(app)));
}
bool Displayable(MMDApp* app) {
    HWND window = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
    return window && IsWindow(window) && IsWindowVisible(window) && !IsIconic(window);
}
bool Blocked(MMDApp* app) {
    return !app || state.app != app || Running() ||
        (state.messageDepth && !(state.sizeMove && state.messageDepth == 1)) ||
        app->SceneMutationInProgress() || !app->WindowLayoutReady() ||
        bake::UiLocked() || plugins::InCallback() || device_lost_wait::Active();
}
double FramePeriod(MMDApp* app) {
    if (Exporting(app)) return 1.0;
    float fps = app->EffectiveDisplayFps();
    if (!std::isfinite(fps) || fps < 1) fps = 60;
    return 1000.0 / static_cast<double>(fps);
}
void Wake() {
    if (!state.posted && state.wake) state.posted = PostMessageW(state.wake, kWake, 0, 0) != FALSE;
}
void RepaintDeletePrompt() {
    auto* app = state.app;
    if (!state.deletePromptRepaint || !app || Running()) return;
    const HWND dialog = ActiveDeleteConfirmation(app);
    // HCBT_ACTIVATE can queue the first repaint before MessageBox shows the window.
    if (dialog && IsWindow(dialog) && (!IsWindowVisible(dialog) || !IsWindowEnabled(dialog))) return;
    state.deletePromptRepaint = false;
    if (!dialog || !IsWindow(dialog) || !Displayable(app) || !app->WindowLayoutReady() || app->RecordingWindow() ||
        app->SceneMutationInProgress() || app->sceneRecoveryPending || plugins::InCallback() ||
        device_lost_wait::Active()) return;

    // MessageBox owns the pump and disables the editor. Repaint exposed pixels
    // without advancing playback, running autosave or dispatching queued edits.
    FrameScope frame;
    if (!PresentViewportPreview(app) && (D3D12ViewportNeedsRetry() || state.legacyViewportRetry))
        state.deletePromptRepaint = true; // retry on the next timer tick
}
LRESULT CALLBACK WakeProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    if (message == kPlaybackViewportReady) {
        if (hwnd == state.wake && wp == static_cast<WPARAM>(state.generation)) {
            state.playbackViewportReady = true;
            if (state.sizeMove) SafePoint(state.app);
        }
        return 0;
    }
    if (message == kWake || message == WM_TIMER) {
        if (message == kWake) state.posted = false;
        RepaintDeletePrompt();
        // The outer pump handles ordinary wakes after processing queued input.
        // During native move/size, the OS owns the pump.
        if (state.sizeMove) SafePoint(state.app);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
}

bool Initialize(MMDApp* app) {
    if (build_profile::original) return true;
    if (!app || state.app) return state.app == app;
    WNDCLASSW wc{}; wc.lpfnWndProc = WakeProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MMS.UpdateCoordinator.V1";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    state.wake = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!state.wake) return false;
    if (!SetTimer(state.wake, 1, 16, nullptr)) { DestroyWindow(state.wake); state.wake = nullptr; return false; }
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION is hidden when compiling for
    // Windows 7. Older systems can still use the message wait timeout.
    constexpr DWORD highResolution = 0x00000002;
    state.waitTimer = CreateWaitableTimerExW(nullptr, nullptr, highResolution,
        TIMER_MODIFY_STATE | SYNCHRONIZE);
    state.app = app; ++state.generation; state.geometry = 1;
    state.previousTick = state.nextTick = Now();
    app->TimeNowLow() = DWORD(state.previousTick); app->TimeNowHigh() = DWORD(state.previousTick >> 32);
    state.queue.Request({1, state.generation, state.geometry, state.nextTick, native_ui::EvaluateDirty | native_ui::RenderDirty});
    Wake(); return true;
}
void Shutdown(MMDApp* app) {
    viewport_resize_preview::Reset(app);
    if (state.app != app || !app) return;
    state.app = nullptr; state.queue.Forget(1);
    if (state.waitTimer) CloseHandle(std::exchange(state.waitTimer, nullptr));
    HWND window = state.wake; state.wake = nullptr;
    state.posted = state.sizeMove = state.playbackViewportReady = state.legacyViewportRetry = false;
    state.deletePromptRepaint = false;
    if (window) {
        KillTimer(window, 1);
        runtime_log::Trace("UpdateCoordinator destroying wake window");
        const auto started = Now();
        const BOOL destroyed = DestroyWindow(window);
        const DWORD error = destroyed ? ERROR_SUCCESS : GetLastError();
        const auto elapsed = Now() - started;
        runtime_log::Trace("UpdateCoordinator wake window destroyed=%d elapsed_ms=%llu error=%lu",
                           destroyed, static_cast<unsigned long long>(elapsed), error);
    }
}
bool Running() { return state.frame || state.draining; }
bool RepaintOnly() { return state.repaintOnly; }
MessageScope::MessageScope() { ++state.messageDepth; }
MessageScope::~MessageScope() { --state.messageDepth; }
FrameScope::FrameScope() : entered_(!state.frame) { if (entered_) state.frame = true; }
FrameScope::~FrameScope() { if (entered_) state.frame = false; }

void RequestViewport(MMDApp* app, bool geometryChanged) {
    if (build_profile::original || !app || state.app != app) return;
    if (ActiveDeleteConfirmation(app)) state.deletePromptRepaint = true;
    if (geometryChanged) ++state.geometry;
    state.queue.Request({1, state.generation, state.geometry, state.nextTick, native_ui::RenderDirty | native_ui::PresentDirty});
    Wake();
}
void RetryLegacyViewport(MMDApp* app) noexcept {
    if (app && state.app == app) state.legacyViewportRetry = true;
}
ViewportWorkWake PlaybackViewportWake(MMDApp* app) noexcept {
    return app && state.app == app ? ViewportWorkWake{state.wake, static_cast<WPARAM>(state.generation)}
                                   : ViewportWorkWake{};
}
void ViewportWorkWake::Post() const noexcept {
    if (window) PostMessageW(window, kPlaybackViewportReady, generation, 0);
}
void Exposed(MMDApp* app, HWND window, const RECT& damaged) {
    if (!app) return;
    const HWND target = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
    if (window != target) return;
    RECT intersection{}, viewport = FramePresentationRect(app);
    if (IntersectRect(&intersection, &viewport, &damaged)) RequestViewport(app);
}
void ObserveMessage(MMDApp* app, UINT message, WPARAM wp, LPARAM lp) {
    if (build_profile::original || !app) return;
    if (message == WM_ENTERSIZEMOVE) { state.sizeMove = true; viewport_resize_preview::ObserveSizeMove(app, true); }
    if (message == WM_EXITSIZEMOVE) { state.sizeMove = false; viewport_resize_preview::ObserveSizeMove(app, false); RequestViewport(app, true); }
    if (message == WM_SIZE || message == WM_DISPLAYCHANGE || message == WM_SHOWWINDOW || message == WM_ENABLE) RequestViewport(app, message == WM_SIZE);
    // Passive paint, colour, hit-test and timer queries are not scene edits.
    // Legacy business commands still use their existing two-pass pose gate.
    bool changed = (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
        (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
        message == WM_HSCROLL || message == WM_VSCROLL || message == WM_DROPFILES ||
        (message == WM_TIMER && (wp == 100 || wp == 101));
    if (message == WM_MOUSEMOVE) {
        const HWND capture = GetCapture();
        changed = (wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) ||
            (capture && (capture == app->MainWindow() || capture == app->FloatingWindow())) ||
            app->PendingTimelineSelectionRow() != TimelineSelectionRow::None;
    }
    if (message == WM_VSCROLL && lp &&
        reinterpret_cast<HWND>(lp) == GetDlgItem(app->MainWindow(), panel::kTimelineVScroll))
        changed = false;
    if (message == WM_COMMAND) {
        const auto id = LOWORD(wp), notification = HIWORD(wp);
        // Model-file/source saving (263) and texture reload (278) do not edit
        // poses. Their consumers publish their own effects. Exclude only their
        // menu/accelerator messages (no control window, HIWORD 0 or 1); an
        // already existing MessageSeen=1 is left untouched.
        const bool resourceCommand = (id == 263 || id == 278) && !lp && notification <= 1;
        changed = !resourceCommand && !menu_command_ids::IsNativeAbi(id) &&
            (!lp || (notification != EN_SETFOCUS && notification != EN_KILLFOCUS));
    }
    // MainWndProc's HandleNotify only paints native control labels
    // (NM_CUSTOMDRAW). Trackbar edits arrive as WM_HSCROLL above.
    if (changed) app->MessageSeen() = 1;
}
void SafePoint(MMDApp* app) {
    if (!app) return;
#if !MMD_ORIGINAL_PROFILE
    RetryDeferredSceneCloses(*app);
#endif
    if (state.app != app) return;
    // WM_TIMER is the modal-loop fallback. Re-arm according to the same
    // deadline as the outer pump, including blocked/hidden backoff.
    struct TimerGuard { MMDApp* app; ~TimerGuard() {
        if (state.app == app && state.wake) SetTimer(state.wake, 1, std::max<DWORD>(10, WaitMilliseconds(app)), nullptr);
    } } timer{app};
    if (Blocked(app)) return;
    viewport_resize_preview::Refresh(app);
    if (viewport_resize_preview::Frozen(app)) { state.previousTick = Now(); return; }
    if (state.messageDepth && !(state.sizeMove && state.messageDepth == 1)) return;
    HWND main = app->MainWindow();
    if (!main || !IsWindow(main)) return;
    const bool available = (IsWindowEnabled(main) || Exporting(app)) && (Displayable(app) || Exporting(app));
    state.queue.Available(1, available);
    const auto now = Now();
    state.draining = true;
    struct Guard { ~Guard() { state.draining = false; } } guard;
    if (!available) {
        state.previousTick = now;
        if (IsWindowEnabled(main)) autosave::Tick(app, GetTickCount64());
        return;
    }
    const bool tickDue = now >= state.nextTick;
    const bool playbackReady = std::exchange(state.playbackViewportReady, false) &&
        D3D12PlaybackSampleHeld(app);
    if (playbackReady)
        state.queue.Request({1, state.generation, state.geometry, now, native_ui::RenderDirty});
    const bool legacyRetry = tickDue && std::exchange(state.legacyViewportRetry, false);
    const bool nativeRetry = tickDue && D3D12ViewportNeedsRetry();
    const bool nativeContinuation = tickDue && (nativeRetry || D3D12ViewportPassNeedsFrame()) &&
        D3D12NativeEligible(app);
    const bool viewportContinuation = legacyRetry || nativeContinuation;
    if (tickDue) {
        const uint32_t flags = native_ui::EvaluateDirty | (viewportContinuation ? native_ui::RenderDirty : 0u);
        state.queue.Request({1, state.generation, state.geometry, now, flags});
    }
    state.queue.Drain(now, 1, [app, finishingPlayback = playbackReady && !tickDue,
                              retrying = legacyRetry || (nativeRetry && nativeContinuation)](const native_ui::UpdateRequest& request) {
        // A scene rendered after Present cannot be re-presented with DISCARD.
        // Exposure requests one replacement frame, without restarting the
        // legacy two-pass edit gate when the scene is otherwise stationary.
        // A busy viewport can retry indefinitely, but ordinary input still
        // needs to be polled even when no further window messages arrive.
        state.repaintOnly = !retrying && (request.flags & native_ui::RenderDirty) && app->MessageSeen() == 0 &&
            app->FrameVolumeControlEnabled() && !app->PlaybackActive() && !app->RecordingWindow() &&
            !app->FrameRangeDialog() && !app->state.depthDeviceEnabled &&
            !app->state.timelineAdvanceRequested && !app->state.timelineAdvanceDue;
        struct RepaintGuard { ~RepaintGuard() { state.repaintOnly = false; } } repaintGuard;
        if ((request.flags & native_ui::RenderDirty) && !state.repaintOnly && app->MessageSeen() == 0) app->MessageSeen() = 1;
        const auto tick = Now();
        const auto presentedBefore = app->frameRate.presentedFrames;
        app->DeltaTime() = float(tick >= state.previousTick ? tick - state.previousTick : 0) * 0.001f;
        app->TimeNowLow() = DWORD(tick); app->TimeNowHigh() = DWORD(tick >> 32);
        state.previousTick = tick;
        runtime_log::SetPhase("FrameDriver");
        FrameDriver(app);
        runtime_log::SetPhase("message loop");
        if (state.app != app) return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
        runtime_log::Heartbeat(app->CurrentFrame());
        // The slot is fractional (30 fps = 33.33 ms). Rounding every slot up
        // to 34 ms held a 30 fps cap at 29 fps and a 60 fps cap at 59, so the
        // remainder is carried between frames: the long-run cadence equals
        // the requested rate while no single slot exceeds it by a whole tick.
        const double exactPeriod = FramePeriod(app);
        uint64_t period = static_cast<uint64_t>(exactPeriod);
        if (period < 1) {
            period = 1;
            state.periodRemainder = 0.0;
        } else {
            state.periodRemainder += exactPeriod - static_cast<double>(period);
            if (state.periodRemainder >= 1.0) {
                ++period;
                state.periodRemainder -= 1.0;
            }
        }
        // Skip missed slots without moving the cadence after a late wake.
        // Rebasing each tick on a coarse Windows timeout can alternate between
        // one and two timer quanta even when the frame itself is fast.
        const auto completed = Now();
        // A worker completion finishes an already sampled frame. Keep the
        // next evaluation deadline if it is still in the future.
        if (!finishingPlayback || completed >= state.nextTick) {
            const auto lateness = completed >= state.nextTick ? (completed - state.nextTick) % period : 0;
            state.nextTick = completed + period - lateness;
            // A completed playback frame may already have used its entire
            // display interval. Admit the next frame on the next message pump.
            if (app->PlaybackActive() && !app->FrameStepPlayback() && !app->RecordingWindow() &&
                app->frameRate.presentedFrames != presentedBefore && completed - tick >= period)
                state.nextTick = completed;
        }
        if (device_lost_wait::Pending(app) || (state.repaintOnly && app->frameRate.presentedFrames == presentedBefore))
            return native_ui::UpdateOutcome{native_ui::UpdateResult::Retry, 0, state.nextTick};
        return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
    });
    if (state.app == app) autosave::Tick(app, GetTickCount64());
}
DWORD WaitMilliseconds(MMDApp* app) {
    if (viewport_resize_preview::Frozen(app)) return 100;
    if (Blocked(app)) return 100;
    if (!IsWindowEnabled(app->MainWindow()) && !Exporting(app)) return 100;
    if (!Displayable(app) && !Exporting(app)) return 100;
    auto deadline = state.queue.Deadline();
    uint64_t next = deadline ? std::min(state.nextTick, *deadline) : state.nextTick;
    uint64_t now = Now();
    return DWORD(std::min<uint64_t>(100, next > now ? next - now : 0));
}

void WaitForWork(MMDApp* app) {
    const DWORD delay = WaitMilliseconds(app);
    // A message wait with a short timeout rounds up to the next system timer
    // tick (15.6 ms by default). That is what capped an idle viewport at one
    // third of its possible rate once a frame found its slot more than once
    // per tick. The high-resolution waitable timer wakes at the requested
    // deadline for editor frames as well as playback.
    if (delay && delay < 100 && state.waitTimer) {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(delay) * 10000;
        if (SetWaitableTimer(state.waitTimer, &due, 0, nullptr, nullptr, FALSE)) {
            MsgWaitForMultipleObjectsEx(1, &state.waitTimer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            return;
        }
    }
    MsgWaitForMultipleObjectsEx(0, nullptr, delay, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}
}
