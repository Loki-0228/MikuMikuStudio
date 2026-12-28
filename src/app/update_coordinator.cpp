#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/ui_metrics.hpp"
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
#include "playback_sample_time.hpp"
#include "playback_message_batch.hpp"
#include "../render/playback_frame_audit.hpp"
#include "../render/playback_fence_wake.hpp"
#include <native_ui/update.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace mikumikustudio::updates {
uint64_t WaitMicroseconds(MMDApp* app);

namespace {
constexpr UINT kWake = WM_APP + 0x73;
constexpr UINT kPlaybackViewportReady = WM_APP + 0x74;
constexpr UINT kMoveDeadline = WM_APP + 0x75;

// During non-client tracking Windows owns the message pump. Forward the
// outer pump's high-resolution timer to the UI without running app code
// on a worker. Only the UI thread changes the target between waits.
struct MoveDeadline {
    PTP_WAIT wait = nullptr;
    HWND target = nullptr;
    WPARAM token = 0;

    static void CALLBACK Notify(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT) {
        const auto& self = *static_cast<MoveDeadline*>(context);
        PostMessageW(self.target, kMoveDeadline, self.token, 0);
    }
    void Begin(HWND window) noexcept {
        if (wait) return;
        target = window;
        ++token;
        wait = CreateThreadpoolWait(Notify, this, nullptr);
        if (wait) PostMessageW(target, kMoveDeadline, token, 0);
    }
    void Arm(HANDLE timer, uint64_t delayUs) noexcept {
        // Back off when blocked or frozen. A due tick still yields to
        // input rather than flooding the queue with immediate posts.
        if (delayUs >= 100000) return;
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(std::max<uint64_t>(1000, delayUs) * 10);
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            SetThreadpoolWait(wait, timer, nullptr);
    }
    void End() noexcept {
        if (!wait) return;
        SetThreadpoolWait(wait, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(wait, TRUE);
        CloseThreadpoolWait(std::exchange(wait, nullptr));
    }
};

struct State {
    MMDApp* app = nullptr;
    HWND wake = nullptr;
    // High-resolution waitable timer used for every short frame wait, not
    // just playback: a message timeout alone rounds up to the system timer
    // tick (15.6 ms by default).
    HANDLE waitTimer = nullptr;
    MoveDeadline move;
    native_ui::UpdateCoordinator queue;
    uint64_t generation = 0, geometry = 1, nextTick = 0;
    uint64_t previousTick = 0, playbackTickUs = 0, occludedRepaintUs = 0;
    playback_timing::FrameSchedule schedule;
    unsigned messageDepth = 0;
    HWND nonClientOwner = nullptr;
    bool nestedMoveCommand = false;
    unsigned menuLoopDepth = 0, menuEntryMessageDepth = 0;
    bool playbackViewportReady = false, legacyViewportRetry = false, playbackGpuPending = false;
    bool deletePromptRepaint = false, modalTimer = false;
    bool draining = false, frame = false, posted = false, sizeMove = false, repaintOnly = false, renderDeferredByGpu = false;
} state;

uint64_t NowUs() {
    // GetTickCount64 can advance in roughly 16 ms steps even when the timer
    // period is 1 ms. Using QPC in microseconds avoids both coarse tick jumps
    // and integer-millisecond deadline truncation on 30/60 FPS display caps.
    struct Clock {
        LARGE_INTEGER frequency{}, origin{};
        uint64_t epochUs = GetTickCount64() * 1000ull;
        uint64_t lastUs = epochUs;
        bool precise = QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 && QueryPerformanceCounter(&origin);
    };
    static Clock clock;
    LARGE_INTEGER counter{};
    if (!clock.precise || !QueryPerformanceCounter(&counter))
        return clock.lastUs = std::max<uint64_t>(clock.lastUs, GetTickCount64() * 1000ull);
    const auto elapsed = uint64_t(std::max<LONGLONG>(0, counter.QuadPart - clock.origin.QuadPart));
    const auto frequency = uint64_t(clock.frequency.QuadPart);
    const uint64_t sec = elapsed / frequency;
    const uint64_t rem = elapsed % frequency;
    const uint64_t us = clock.epochUs + sec * 1000000ull + (rem * 1000000ull) / frequency;
    return clock.lastUs = std::max(clock.lastUs, us);
}
uint64_t Now() { return NowUs() / 1000ull; }

bool Exporting(MMDApp* app) {
    return app->RecordingWindow() && (app->FrameStepPlayback() || app->state.recordPlaybackStartPending ||
        D3D12StillExportRequested(app) || (test_window_mode::background && image_sequence::StillActive(app)));
}
bool Displayable(MMDApp* app) {
    HWND window = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
    return window && IsWindow(window) && IsWindowVisible(window) && !IsIconic(window);
}
bool LivePlayback(MMDApp* app) noexcept {
    return app->PlaybackActive() && !app->FrameStepPlayback() && !app->RecordingWindow();
}
bool InModalPump() noexcept {
    return state.sizeMove || state.menuLoopDepth > 0;
}
// The outer message loop already waits on the precise deadline. Only an
// OS-owned loop needs a window timer to drive a repaint or SafePoint.
void ArmModalTimer(DWORD delay) noexcept {
    if (state.wake && SetTimer(state.wake, 1, delay, nullptr))
        state.modalTimer = true;
}
void StopIdleTimer() noexcept {
    if (state.modalTimer && !InModalPump() && !state.deletePromptRepaint) {
        KillTimer(state.wake, 1);
        state.modalTimer = false;
    }
}
bool ModalPumpAllowed() noexcept {
    if (state.sizeMove && (state.messageDepth == 1 ||
        (state.messageDepth == 2 && state.nestedMoveCommand))) return true;
    if (state.menuLoopDepth > 0 && state.messageDepth <= state.menuEntryMessageDepth) return true;
    return false;
}
bool Blocked(MMDApp* app) {
    return !app || state.app != app || Running() ||
        (state.messageDepth && !ModalPumpAllowed()) ||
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
void BeginModalTimer() noexcept {
    ArmModalTimer(16);
    // Retry an initial allocation failure once on the modal pump. A
    // persistent failure must not turn SafePoint into a busy message loop.
    if (!state.modalTimer) Wake();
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
    if (message == kMoveDeadline) {
        if (hwnd == state.wake && state.sizeMove && state.move.wait && wp == state.move.token)
            SafePoint(state.app);
        return 0;
    }
    if (message == kPlaybackViewportReady) {
        if (hwnd == state.wake && wp == static_cast<WPARAM>(state.generation)) {
            if (auto* e = frame_rate::audit::PlaybackWaitLog::Span{}.Current()) ++e->viewportWakes;
            state.playbackViewportReady = true;
            if (InModalPump()) SafePoint(state.app);
        }
        return 0;
    }
    if (message == kWake || message == WM_TIMER) {
        if (message == kWake) state.posted = false;
        else if (wp == 1) {
            if (auto* e = frame_rate::audit::PlaybackWaitLog::Span{}.Current()) ++e->coordinatorTimers;
        }
        RepaintDeletePrompt();
        if (state.deletePromptRepaint && !state.modalTimer) ArmModalTimer(16);
        StopIdleTimer();
        // The outer pump handles ordinary wakes after processing queued input.
        // During native move/size or Win32 menu tracking, the OS owns the pump.
        if (InModalPump()) SafePoint(state.app);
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
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION is hidden when compiling for
    // Windows 7. Older systems can still use the message wait timeout.
    constexpr DWORD highResolution = 0x00000002;
    state.waitTimer = CreateWaitableTimerExW(nullptr, nullptr, highResolution,
        TIMER_MODIFY_STATE | SYNCHRONIZE);
    state.app = app; ++state.generation; state.geometry = 1;
    state.schedule = {NowUs()};
    state.previousTick = state.nextTick = state.schedule.dueUs / 1000ull;
    app->TimeNowLow() = DWORD(state.previousTick); app->TimeNowHigh() = DWORD(state.previousTick >> 32);
    state.queue.Request({1, state.generation, state.geometry, state.nextTick, native_ui::EvaluateDirty | native_ui::RenderDirty});
    Wake(); return true;
}
void Shutdown(MMDApp* app) {
    viewport_resize_preview::Reset(app);
    if (state.app != app || !app) return;
    state.app = nullptr; state.queue.Forget(1);
    state.move.End();
    if (state.waitTimer) CloseHandle(std::exchange(state.waitTimer, nullptr));
    HWND window = state.wake; state.wake = nullptr;
    state.nextTick = state.playbackTickUs = state.occludedRepaintUs = 0;
    state.schedule = {};
    state.playbackGpuPending = false;
    state.posted = state.sizeMove = state.playbackViewportReady = state.legacyViewportRetry = false;
    state.menuLoopDepth = state.menuEntryMessageDepth = 0;
    state.deletePromptRepaint = false;
    if (window) {
        if (std::exchange(state.modalTimer, false)) KillTimer(window, 1);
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
bool RenderDeferredByGpu() noexcept { return state.renderDeferredByGpu; }
bool SystemLoopOwnsInput() noexcept { return InModalPump(); }
std::uint64_t CurrentTickMilliseconds() noexcept { return Now(); }
double PlaybackElapsedSeconds(const MMDApp* app, std::uint64_t nowMs, std::uint64_t elapsedMs) noexcept {
    if (state.app != app || !state.frame || !state.draining || !state.playbackTickUs ||
        state.playbackTickUs / 1000 != nowMs) return double(elapsedMs) * .001;
    return playback_timing::ScheduledElapsedSeconds(elapsedMs, state.playbackTickUs, state.schedule.dueUs,
        state.schedule.fractionUs, (std::max)(1000.0, FramePeriod(state.app) * 1000.0));
}
bool IsActive(const MMDApp* app) noexcept { return app != nullptr && state.app == app; }
MessageScope::MessageScope() { ++state.messageDepth; }
MessageScope::MessageScope(HWND window, UINT message, WPARAM parameter) : MessageScope() {
    // DefWindowProc can run its move/size loop inside the system command
    // sent by a non-client press. Only that pair may pump at depth two.
    if (state.messageDepth == 1 && message == WM_NCLBUTTONDOWN) {
        state.nonClientOwner = window;
    } else if (state.messageDepth == 2 && message == WM_SYSCOMMAND &&
               window && window == state.nonClientOwner) {
        const auto command = parameter & 0xfff0;
        state.nestedMoveCommand = command == SC_MOVE || command == SC_SIZE;
    }
}
MessageScope::~MessageScope() {
    if (state.messageDepth == 2) state.nestedMoveCommand = false;
    if (state.messageDepth == 1) state.nonClientOwner = nullptr;
    --state.messageDepth;
}
FrameScope::FrameScope() : entered_(!state.frame) { if (entered_) state.frame = true; }
FrameScope::~FrameScope() { if (entered_) state.frame = false; }

void RequestViewport(MMDApp* app, bool geometryChanged) {
    if (build_profile::original || !app || state.app != app) return;
    if (ActiveDeleteConfirmation(app)) {
        state.deletePromptRepaint = true;
        if (!state.modalTimer) ArmModalTimer(16);
    }
    if (geometryChanged) ++state.geometry;
    state.queue.Request({1, state.generation, state.geometry, state.nextTick, native_ui::RenderDirty | native_ui::PresentDirty});
    Wake();
}
void RetryLegacyViewport(MMDApp* app) noexcept {
    if (app && state.app == app) state.legacyViewportRetry = true;
}
void DeferOccludedRepaint(MMDApp* app) noexcept {
    // A covered DX9 viewport consumed the backbuffer without displaying it.
    // Retry on a later idle tick even if Windows sends no new exposure.
    if (app && state.app == app && state.repaintOnly) state.occludedRepaintUs = NowUs() + 100'000;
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
    if (IntersectRect(&intersection, &viewport, &damaged)) {
        ui_metrics::Add(ui_metrics::ViewportExposure);
        RequestViewport(app);
    }
}
void ObserveMessage(MMDApp* app, UINT message, WPARAM wp, LPARAM lp) {
    if (build_profile::original || !app) return;
    if (message == WM_ENTERSIZEMOVE) {
        state.sizeMove = true;
        BeginModalTimer();
        viewport_resize_preview::ObserveSizeMove(app, true);
        if (state.waitTimer && state.app == app && LivePlayback(app))
            state.move.Begin(state.wake);
    }
    if (message == WM_EXITSIZEMOVE) {
        state.sizeMove = false;
        state.move.End();
        StopIdleTimer();
        viewport_resize_preview::ObserveSizeMove(app, false);
        RequestViewport(app, true);
    }
    if (message == WM_ENTERMENULOOP) {
        if (state.menuLoopDepth == 0) state.menuEntryMessageDepth = state.messageDepth;
        ++state.menuLoopDepth;
        BeginModalTimer();
    }
    if (message == WM_EXITMENULOOP) {
        if (state.menuLoopDepth > 0) --state.menuLoopDepth;
        if (state.menuLoopDepth == 0) {
            state.menuEntryMessageDepth = 0;
            StopIdleTimer();
            RequestViewport(app);
        }
    }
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
void MessageBatch::Begin(MMDApp* app) noexcept {
    removed = 0;
    startedUs = app && state.app == app && LivePlayback(app) ? NowUs() : 0;
}
bool MessageBatch::ShouldYield(MMDApp* app) noexcept {
    if (removed >= limit) return true;
    if (!startedUs || !CheckPlayback(app && state.app == app && LivePlayback(app))) return false;
    return CrossedDeadline(NowUs(), state.schedule.dueUs, state.schedule.retryUs);
}

void SafePoint(MMDApp* app) {
    if (!app) return;
#if !MMD_ORIGINAL_PROFILE
    RetryDeferredSceneCloses(*app);
#endif
    if (state.app != app) return;
    // Keep WM_TIMER as the independent fallback if a precise timer, wait
    // or post fails. Both wake paths must pass the same frame deadline.
    struct TimerGuard { MMDApp* app; ~TimerGuard() {
        if (state.app != app || !InModalPump()) return;
        const auto delayUs = WaitMicroseconds(app);
        if (state.move.wait && LivePlayback(app))
            state.move.Arm(state.waitTimer, delayUs);
        ArmModalTimer(std::max<DWORD>(10, DWORD((delayUs + 999) / 1000)));
    } } timer{app};
    if (Blocked(app)) return;
    viewport_resize_preview::Refresh(app);
    if (viewport_resize_preview::Frozen(app)) { state.previousTick = Now(); return; }
    if (state.messageDepth && !ModalPumpAllowed()) return;
    HWND main = app->MainWindow();
    if (!main || !IsWindow(main)) return;
    const bool available = (IsWindowEnabled(main) || Exporting(app)) && (Displayable(app) || Exporting(app));
    state.queue.Available(1, available);
    const auto nowUs = NowUs();
    const auto now = nowUs / 1000ull;
    state.draining = true;
    struct Guard { ~Guard() { state.draining = false; } } guard;
    if (!state.messageDepth) autosave::RefreshCrashBackup(app, GetTickCount64());
    if (state.app != app) return;
    if (!available) {
        if (std::exchange(state.playbackGpuPending, false)) state.schedule.retryUs = 0;
        state.previousTick = now;
        if (IsWindowEnabled(main)) autosave::Tick(app, GetTickCount64());
        return;
    }
    const bool tickDue = nowUs >= state.schedule.dueUs &&
        (state.playbackGpuPending || nowUs >= state.schedule.retryUs);
    const bool playbackReady = std::exchange(state.playbackViewportReady, false) &&
        D3D12PlaybackSampleHeld(app);
    const auto eligible = [app] {
        const frame_rate::audit::PlaybackWaitLog::Span span;
        if (!span.log) return D3D12NativeEligible(app);
        LARGE_INTEGER start{}, end{};
        QueryPerformanceCounter(&start);
        const bool result = D3D12NativeEligible(app);
        QueryPerformanceCounter(&end);
        if (auto* entry = span.Current()) entry->eligibilityTicks += end.QuadPart - start.QuadPart;
        return result;
    };
    bool gpuBusyDeferred = false;
    if (tickDue && !playbackReady && app->PlaybackActive() && !app->FrameStepPlayback() &&
        !app->RecordingWindow() && !D3D12PlaybackSampleHeld(app) &&
        eligible() && DeferBusyD3D12Viewport()) {
        // Messages, a stale signal and device removal can all wake the UI.
        // Recheck the live fence above even before the watchdog expires.
        // Do NOT return early and freeze physics: allow FrameDriver to run
        // fixed-step physics catch-up while skipping GPU render/present.
        if (auto* work = frame_rate::audit::Pending()) {
            if (!work->busy++) work->firstBusyUs = nowUs;
        }
        if (!state.playbackGpuPending || nowUs >= state.schedule.retryUs) {
            state.schedule.retryUs = nowUs + (ArmPlaybackFenceWake() ? 4000ull : 1000ull);
            state.playbackGpuPending = true;
        }
        gpuBusyDeferred = true;
    } else {
        state.playbackGpuPending = false;
        if (tickDue) state.schedule.retryUs = 0;
    }
    if (playbackReady && !gpuBusyDeferred)
        state.queue.Request({1, state.generation, state.geometry, now, native_ui::RenderDirty});
    const bool legacyRetry = tickDue && !gpuBusyDeferred && std::exchange(state.legacyViewportRetry, false);
    const bool nativeRetry = tickDue && !gpuBusyDeferred && D3D12ViewportNeedsRetry();
    const bool nativeContinuation = tickDue && !gpuBusyDeferred && (nativeRetry || D3D12ViewportPassNeedsFrame()) &&
        D3D12NativeEligible(app);
    const bool viewportContinuation = legacyRetry || nativeContinuation;
    if (tickDue) {
        const bool repaintDue = !gpuBusyDeferred && state.occludedRepaintUs && nowUs >= state.occludedRepaintUs;
        const uint32_t flags = native_ui::EvaluateDirty |
            (viewportContinuation || repaintDue ? native_ui::RenderDirty : 0u);
        state.queue.Request({1, state.generation, state.geometry, now, flags});
    }
    state.queue.Drain(now, 1, [app, tickDue, playbackReady, gpuBusyDeferred,
                              retrying = legacyRetry || (nativeRetry && nativeContinuation)](const native_ui::UpdateRequest& request) {
        // A scene rendered after Present cannot be re-presented with DISCARD.
        // Exposure requests one replacement frame, without restarting the
        // legacy two-pass edit gate when the scene is otherwise stationary.
        // A busy viewport can retry indefinitely, but ordinary input still
        // needs to be polled even when no further window messages arrive.
        state.repaintOnly = !retrying && !gpuBusyDeferred && (request.flags & native_ui::RenderDirty) && app->MessageSeen() == 0 &&
            app->FrameVolumeControlEnabled() && !app->PlaybackActive() && !app->RecordingWindow() &&
            !app->FrameRangeDialog() && !app->state.depthDeviceEnabled &&
            !app->state.timelineAdvanceRequested && !app->state.timelineAdvanceDue;
        state.renderDeferredByGpu = gpuBusyDeferred;
        struct RepaintGuard {
            ~RepaintGuard() {
                state.repaintOnly = false;
                state.renderDeferredByGpu = false;
            }
        } repaintGuard;
        if ((request.flags & native_ui::RenderDirty) && !state.repaintOnly && app->MessageSeen() == 0) app->MessageSeen() = 1;
        const auto tickUs = NowUs();
        if (app->PlaybackActive() && !app->FrameStepPlayback())
            frame_rate::audit::DriverTick(tickUs, state.schedule.dueUs, playbackReady);
        const auto tick = tickUs / 1000ull;
        // Fresh damage bypasses the idle retry delay. Only this repaint's
        // own occlusion may suppress an ordinary failed-render retry.
        if (request.flags & native_ui::RenderDirty) state.occludedRepaintUs = 0;
        const auto presentedBefore = app->frameRate.presentedFrames;
        app->DeltaTime() = float(tick >= state.previousTick ? tick - state.previousTick : 0) * 0.001f;
        app->TimeNowLow() = DWORD(tick); app->TimeNowHigh() = DWORD(tick >> 32);
        state.previousTick = tick;
        // Keep real tick time for input, audio, live budget recovery and
        // deadline accounting. Only a scheduled playback evaluation can
        // use the fractional deadline for its animation and physics sample.
        state.playbackTickUs = tickDue && !playbackReady && app->PlaybackActive() &&
            !app->FrameStepPlayback() && !app->RecordingWindow() ? tickUs : 0;
        runtime_log::SetPhase("FrameDriver");
        FrameDriver(app);
        state.playbackTickUs = 0;
        runtime_log::SetPhase("message loop");
        if (state.app != app) return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
        runtime_log::Heartbeat(app->CurrentFrame());
        const double periodUs = FramePeriod(app) * 1000.0;
        const auto completedUs = NowUs();
        const bool presented = app->frameRate.presentedFrames != presentedBefore;
        // A late notification may report just one preparation stage. Only
        // a completed presentation can leave an already due tick pending.
        const bool finishingPlayback = playbackReady && !gpuBusyDeferred && (!tickDue || presented);
        const bool busyDeferredPlayback =
            app->PlaybackActive() && !app->FrameStepPlayback() && !app->RecordingWindow() && !presented &&
            (gpuBusyDeferred || D3D12ViewportNeedsRetry()) && !D3D12PlaybackSampleHeld(app);
        state.schedule.Complete(tickUs, completedUs, periodUs, finishingPlayback, busyDeferredPlayback);
        state.nextTick = state.schedule.dueUs / 1000ull;
        if (presented) state.occludedRepaintUs = 0;
        if (device_lost_wait::Pending(app) || (state.repaintOnly && !state.occludedRepaintUs && !presented))
            return native_ui::UpdateOutcome{native_ui::UpdateResult::Retry, 0, state.nextTick};
        return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, request.flags};
    });
    if (state.app == app) autosave::Tick(app, GetTickCount64());
}
uint64_t WaitMicroseconds(MMDApp* app) {
    if (viewport_resize_preview::Frozen(app)) return 100000;
    if (Blocked(app)) return 100000;
    if (!IsWindowEnabled(app->MainWindow()) && !Exporting(app)) return 100000;
    if (!Displayable(app) && !Exporting(app)) return 100000;
    uint64_t nextUs = std::max(state.schedule.dueUs, state.schedule.retryUs);
    // An exposure can queue an already due redraw while the previous
    // submission is busy. Keep it queued and merge it into the resumed tick.
    if (auto deadline = state.queue.Deadline(); deadline && !state.playbackGpuPending) {
        const uint64_t deadlineUs = *deadline * 1000ull;
        if (deadlineUs < nextUs) nextUs = deadlineUs;
    }
    const uint64_t nowUs = NowUs();
    return std::min<uint64_t>(100000, nextUs > nowUs ? nextUs - nowUs : 0);
}
DWORD WaitMilliseconds(MMDApp* app) {
    const uint64_t delayUs = WaitMicroseconds(app);
    return DWORD(std::min<uint64_t>(100, (delayUs + 999) / 1000));
}

void WaitForWork(MMDApp* app) {
    const uint64_t delayUs = WaitMicroseconds(app);
    if (delayUs == 0) {
        MsgWaitForMultipleObjectsEx(0, nullptr, 0, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        return;
    }
    // A message wait with a short timeout rounds up to the next system timer
    // tick (15.6 ms by default). Use the high-resolution waitable timer with
    // exact microsecond deadlines (zero busy-spin so PhysX/DX12 worker threads
    // are never starved).
    const frame_rate::audit::PlaybackWaitLog::Span span;
    LARGE_INTEGER begin{};
    if (span.log) QueryPerformanceCounter(&begin);
    const bool pending = state.playbackGpuPending && delayUs < 100000;
    const HANDLE fence = pending ? CurrentPlaybackFenceWake() : nullptr;
    HANDLE handles[2]{};
    DWORD count = 0;
    if (fence) handles[count++] = fence;
    DWORD timeout = DWORD((delayUs + 999) / 1000);
    LARGE_INTEGER armBegin{}, armEnd{};
    // Never race the move loop's worker for the same auto-reset signal.
    if (delayUs < 100000 && state.waitTimer && !state.move.wait) {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(delayUs) * 10;
        const bool traceArm = span.log && !pending && span.log->TraceArming();
        if (traceArm) QueryPerformanceCounter(&armBegin);
        if (SetWaitableTimer(state.waitTimer, &due, 0, nullptr, nullptr, FALSE)) {
            if (traceArm) QueryPerformanceCounter(&armEnd);
            handles[count++] = state.waitTimer;
            timeout = INFINITE;
        }
    }
    auto* work = pending ? frame_rate::audit::Pending() : nullptr;
    using Log = frame_rate::audit::PlaybackDispatchLog;
    auto* timing = span.log && !pending ? &frame_rate::audit::State().scheduling : nullptr;
    LARGE_INTEGER start{}, end{};
    if (timing) timing->Begin(Log::Wait);
    if (work || span.log) QueryPerformanceCounter(&start);
    const auto result = MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (work || span.log) QueryPerformanceCounter(&end);
    if (auto* entry = span.Current()) {
        if (timing) timing->End(Log::Wait);
        entry->Wait(pending, static_cast<unsigned>(delayUs), begin.QuadPart, start.QuadPart,
                    end.QuadPart, result, timeout == INFINITE, armBegin.QuadPart, armEnd.QuadPart);
    }
    if (result == WAIT_FAILED)
        MsgWaitForMultipleObjectsEx(0, nullptr, 1, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (work) {
        work->busyWaitTicks += end.QuadPart - start.QuadPart;
        ++work->busyWaits;
        if (fence) ++work->fenceWaits;
        if (result == WAIT_FAILED) ++work->waitFailures;
        else if (fence && result == WAIT_OBJECT_0) {
            ++work->fenceWakes;
            work->fenceWakeQpc = end.QuadPart;
        } else if (result == WAIT_OBJECT_0 + count) ++work->messageWakes;
    }
}
}
