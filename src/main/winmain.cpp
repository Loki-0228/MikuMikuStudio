#include "../physics/startup_scene.hpp"
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/plugin_menu.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/plugin_input_focus.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
// ===========================================================================
// VA 0x004C4460 - WinMain  (original: _WinMain@16)
// ===========================================================================
// Full 1:1 port.  Flow (verified against decompilation + disassembly):
//   1. operator new(0xA4530) -> ctor (0x42AE60) -> Block (0x54593C)
//      -> memset 0 -> InitDefaults (0x40A730)
//   2. command line -> ConvertAnsiToWide (0x407A70) into wchar_t[256]
//      @ this+0xA0900;  empty command line -> swprintf_s(buf, 0x100, L"%s%s")
//      with ZERO varargs (faithful to the original call site).
//   3. InitMainWindowAndD3D (0x47A5B0);  failure -> return 0.
//   4. FPS-capped PeekMessage loop; idle branch computes the frame delta
//      from timeGetTime() and calls the frame driver (0x46B090).
//   5. WM_QUIT -> ShutdownCleanup (0x462C40) -> free(Block), Block = 0.
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <timeapi.h>   // timeGetTime (excluded by WIN32_LEAN_AND_MEAN)
#include <shellapi.h>
#include <shlobj.h>
#include <cstring>
#include <string>
#include "mikumikustudio/pmm_paths.hpp"
#include "mikumikustudio/frame_sampling.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include <imm.h>
#include <new>

#include <cstdint>
#include <cwchar>
#include <cstdio>

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/isolated_test_desktop.hpp"
#include "mikumikustudio/test_window_mode.hpp"
#include "mikumikustudio/ui_metrics.hpp"
#include "../window/interpolation_curve_handles.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#endif
#include "../app/playback_wait_audit.hpp"
#include "../app/playback_message_batch.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/cache_manager.hpp"
#include "mikumikustudio/ui_scale.hpp"

// Ask hybrid graphics drivers to prefer the high-performance adapter.
// On the tested Intel/NVIDIA laptop, D3D9 exposes only the integrated GPU
// without these hints and only the discrete GPU with them. Driver/OS policy
// still determines visibility; this is not arbitrary per-device switching.
// The explicit MME Exp* ordinals (@1..@37) remain unchanged.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}

namespace {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
// Observe only the editor thread's navigation messages. Never collect text,
// key codes, contact locations or window titles in the gesture trace.
void TraceNavigationMessage(const MSG& msg) noexcept {
    using mikumikustudio::runtime_log::Trace;
    const bool pointer = msg.message == WM_POINTERDOWN || msg.message == WM_POINTERUPDATE ||
        msg.message == WM_POINTERUP || msg.message == WM_POINTERCAPTURECHANGED;
    if (!pointer && msg.message != WM_MOUSEWHEEL && msg.message != WM_MOUSEHWHEEL &&
        msg.message != WM_LBUTTONDOWN && msg.message != WM_LBUTTONUP &&
        msg.message != WM_GESTURE && msg.message != WM_POINTERWHEEL && msg.message != WM_POINTERHWHEEL) return;
    static DWORD lastMove{};
    if (msg.message == WM_POINTERUPDATE && msg.time - lastMove < 120) return;
    if (msg.message == WM_POINTERUPDATE) lastMove = msg.time;
    char dest[80]{}, target[80]{};
    GetClassNameA(msg.hwnd, dest, _countof(dest));
    if (pointer) {
        const auto id = GET_POINTERID_WPARAM(msg.wParam);
        POINTER_INFO p{};
        const BOOL ok = GetPointerInfo(id, &p);
        const auto error = ok ? 0UL : GetLastError();
        if (p.hwndTarget) GetClassNameA(p.hwndTarget, target, _countof(target));
        Trace("GESTURE queue msg=%x to=%s target=%s type=%u flags=%x history=%u err=%lu",
            msg.message, dest, target, unsigned(p.pointerType), p.pointerFlags, p.historyCount, error);
    } else {
        using Register = BOOL (WINAPI*)(BOOL);
        static const auto reg = reinterpret_cast<Register>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "RegisterTouchpadCapableThread"));
        const bool scoped = reg && reg(TRUE);
        INPUT_MESSAGE_SOURCE origin{};
        GetCurrentInputMessageSource(&origin);
        if (scoped) reg(FALSE);
        Trace("GESTURE queue msg=%x to=%s device=%u origin=%u scoped=%d",
            msg.message, dest, unsigned(origin.deviceType), unsigned(origin.originId), int(scoped));
    }
}
#endif
constexpr wchar_t testUiPrefix[] = L"--test-ui=";

LRESULT CALLBACK KeepTestWindowInactive(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}

// Resolve names in the launch directory, before window initialization changes
// the working directory. Only a leading project owns the startup document.
struct StartupFiles {
    std::wstring project;
    std::wstring imports;

    DWORD Add(const wchar_t* argument) {
        using namespace mikumikustudio;
        if (!*argument) return ERROR_SUCCESS;
        if (build_profile::original && !project.empty()) return ERROR_SUCCESS;
        wchar_t path[kPathFieldCapacity]{};
        const DWORD length = GetFullPathNameW(argument, _countof(path), path, nullptr);
        if (!length) return ERROR_INVALID_NAME;
        if (length >= _countof(path)) return ERROR_FILENAME_EXCED_RANGE;
        if (build_profile::original || (project.empty() && imports.empty() && pmm_paths::IsProject(path))) {
            project.assign(path, length);
        } else {
            imports.append(path, length + 1);
        }
        return ERROR_SUCCESS;
    }

    bool Forward(HWND window) const {
        if (imports.empty()) return true;
        if (!IsWindow(window)) return false;
        // Each entry already includes its terminator. c_str adds the final
        // empty entry expected by DragQueryFileW. The receiver owns DragFinish.
        const auto bytes = (imports.size() + 1) * sizeof(wchar_t);
        const auto storage = GlobalAlloc(GHND, sizeof(DROPFILES) + bytes);
        if (!storage) return false;
        auto* drop = static_cast<DROPFILES*>(GlobalLock(storage));
        if (!drop) { GlobalFree(storage); return false; }
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        std::memcpy(drop + 1, imports.c_str(), bytes);
        GlobalUnlock(storage);
        SendMessageW(window, WM_DROPFILES, reinterpret_cast<WPARAM>(storage), 0);
        return true;
    }
};

struct TestWindowMode {
    HHOOK hook = nullptr;
    ~TestWindowMode() { if (hook) UnhookWindowsHookEx(hook); }

    bool Select(const wchar_t* mode, int& show) {
        if (wcscmp(mode, L"isolated") == 0) {
            show = SW_SHOWMAXIMIZED;
            return mikumikustudio::isolated_test_desktop::active;
        }
        if (wcscmp(mode, L"hidden") == 0) show = SW_HIDE;
        else if (wcscmp(mode, L"taskbar") == 0) show = SW_SHOWMINNOACTIVE;
        else return false;
        hook = SetWindowsHookExW(WH_CBT, KeepTestWindowInactive, nullptr, GetCurrentThreadId());
        mikumikustudio::test_window_mode::background = hook != nullptr;
        return hook != nullptr;
    }
};
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                   LPSTR lpCmdLine, int nShowCmd) {
    using namespace mikumikustudio;

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return ERROR_NOT_ENOUGH_MEMORY;
    TestWindowMode testWindows;
    const wchar_t* testMode = nullptr;
    const wchar_t* expectedDesktop = nullptr;
    for (int i = 1; argv && i < argc; ++i) {
        if (!wcscmp(argv[i], L"--")) break;
        constexpr size_t desktopPrefix = _countof(isolated_test_desktop::childOption) - 1;
        if (!wcsncmp(argv[i], isolated_test_desktop::childOption, desktopPrefix)) {
            if (expectedDesktop || !argv[i][desktopPrefix]) { LocalFree(argv); return ERROR_INVALID_PARAMETER; }
            expectedDesktop = argv[i] + desktopPrefix;
            continue;
        }
        constexpr size_t prefixLength = _countof(testUiPrefix) - 1;
        if (wcsncmp(argv[i], testUiPrefix, prefixLength)) continue;
        if (testMode) {
            LocalFree(argv);
            return ERROR_INVALID_PARAMETER;
        }
        testMode = argv[i] + prefixLength;
    }
    if (testMode && !wcscmp(testMode, L"isolated")) {
        try {
            const auto startup = isolated_test_desktop::Start(expectedDesktop, argc, argv);
            if (!startup.runHere) { LocalFree(argv); return static_cast<int>(startup.exitCode); }
            wchar_t disableIme[2]{};
            if (GetEnvironmentVariableW(L"MMS_TEST_DISABLE_IME", disableIme, 2) == 1 && disableIme[0] == L'1') {
                if (!ImmDisableIME(GetCurrentThreadId())) {
                    LocalFree(argv);
                    return ERROR_FUNCTION_FAILED;
                }
            }
        } catch (const std::bad_alloc&) { LocalFree(argv); return ERROR_NOT_ENOUGH_MEMORY; }
    } else if (expectedDesktop) { LocalFree(argv); return ERROR_INVALID_PARAMETER; }
    if (testMode && !testWindows.Select(testMode, nShowCmd)) { LocalFree(argv); return ERROR_INVALID_PARAMETER; }
    if (testWindows.hook) runtime_log::DisableErrorDialogs();
    runtime_log::Initialize();
    // The native command line is UTF-16. Do not pass renderer/test options
    // to file callbacks, or reinterpret a quoted multi-file list as one path.
    (void)lpCmdLine;
    StartupFiles startup;
    bool forceDx9 = false, useCpu = false, bullet275 = false, positional = false;
#if !MMD_ORIGINAL_PROFILE
    std::wstring cliExportPath;
    bool cliHasFrame = false;
    int cliFrame = 0;
#endif
    try {
        for (int i = 1; i < argc; ++i) {
            const auto* arg = argv[i];
            if (!positional && *arg == L'-') {
                if (!wcscmp(arg, L"--")) positional = true;
#if !MMD_ORIGINAL_PROFILE
                else if (!wcscmp(arg, L"--safe-ui")) plugins::RequestSafeUi();
                else if (!wcsncmp(arg, L"--export-frame=", 15)) {
                    const wchar_t* value = arg + 15;
                    if (!*value || std::wcslen(value) >= kPathFieldCapacity ||
                        image_sequence::FormatFromPath(value) < 0) {
                        LocalFree(argv);
                        return ERROR_INVALID_PARAMETER;
                    }
                    cliExportPath = value;
                } else if (!wcsncmp(arg, L"--frame=", 8)) {
                    wchar_t* end = nullptr;
                    const long parsed = std::wcstol(arg + 8, &end, 10);
                    if (!arg[8] || !end || *end || parsed < 0 || parsed > 0x7FFFFFF0L) {
                        LocalFree(argv);
                        return ERROR_INVALID_PARAMETER;
                    }
                    cliHasFrame = true;
                    cliFrame = static_cast<int>(parsed);
                }
#endif
                else if (!wcscmp(arg, L"--dx9")) forceDx9 = true;
                else if (!wcscmp(arg, L"--dx12-cpu")) useCpu = true;
                else if (!wcscmp(arg, L"--bullet275")) bullet275 = true;
                continue;
            }
            const auto error = startup.Add(arg);
            if (error) {
                runtime_log::Write("STARTUP invalid file argument index=%d error=%lu", i, error);
                LocalFree(argv);
                return static_cast<int>(error);
            }
        }
    } catch (const std::bad_alloc&) { LocalFree(argv); return ERROR_NOT_ENOUGH_MEMORY; }
    startup_scene::InstallBulletAllocator();
    if (testMode) runtime_log::Write("TEST_UI mode=%ls", testMode);
    // Read the backup directory before device/window startup can fail.
    // The logger keeps its prepared default if settings cannot be read.
    try { autosave::Current(); }
    catch (...) { runtime_log::Write("BACKUP settings unavailable during startup; using default error log folder"); }
    // Read the application scale before creating native controls.
    ui_scale::ApplyAtStartup();
    // Global processor policy (per Windows user): read and freeze once here,
    // before any device exists.  The legacy Data\skinning.ini is not read; the
    // frozen Vertices choice becomes the skinning start preference inside
    // Initialize.  Later UI edits only wait for the next launch.
    std::wstring processorError;
    if (!processor::Initialize(processorError)) {
        runtime_log::Write("PROCESSOR settings init failed: %ls",
                           processorError.c_str());
    } else if (!processorError.empty()) {
        runtime_log::Write("PROCESSOR settings warning: %ls",
                           processorError.c_str());
    }
    runtime_log::SetPhase("construct application");

    (void)hPrevInstance;

    // operator new(0xA4530) with the original's null-check (VC9 new
    // semantics), then ctor 0x42AE60 and the global Block assignment.
    MMDApp* app = new (std::nothrow) MMDApp();
    g_Block = app;
    if (app == nullptr) {
        // The original returned 0 here and vanished without a word; the
        // startup report keeps the failure visible (dialog, see runtime_log).
        runtime_log::Fatal("application allocation failed (内存不足 / out of memory)");
    }
    app->state = MMDAppState{};  // original: memset(p, 0, 0xA4530)
    app->InitDefaults();                                          // 0x40A730
    // Give the initial untitled scene an identity before plugins can observe it.
    // It is a valid save source even before File > New or Open.
    app->AdvanceSceneGeneration();
    const auto initialScene = cache_manager::AcceptScene(cache_manager::SceneOperation::Reset);
    cache_manager::FinishScene(initialScene, cache_manager::SceneOutcome::ResetComplete);

    if (bullet275) physics_backend::Select(physics_backend::Engine::Bullet275);
    runtime_log::Trace("PHYSICS startup engine=%ls",physics_backend::Name());
    EnableD3D12Cpu(useCpu && !forceDx9);
    EnableD3D12Native(!forceDx9);
    plugins::SelectMmeRenderBackend(!forceDx9);
    if (!startup.project.empty()) {
        wcscpy_s(app->EnvFileName(), kPathFieldCapacity, startup.project.c_str());
    } else {
        // Original pushes only Format/BufferCount/Buffer - no varargs
        // (verified in disassembly at 0x4C44CA..0x4C44DA).  VC9 read two
        // garbage stack "pointers" and produced a junk path that the load
        // step then failed to open.  Deterministic equivalent: two empty
        // strings, so the buffer ends up empty and the load fails the same
        // way without relying on undefined behaviour of the modern CRT.
        swprintf_s(app->EnvFileName(), 0x100, g_SourceFormat, L"", L"");
    }
    if (argv) LocalFree(argv);

    runtime_log::Write("INIT window and Direct3D begin");
    runtime_log::SetPhase("initialize window and Direct3D");
    if (!InitMainWindowAndD3D(g_Block, hInstance, nShowCmd)) {     // 0x47A5B0
        // Same deviation as above: the original left with code 0 and no
        // message, which is exactly the silent launch failure the startup
        // report now surfaces.
        runtime_log::Fatal(
            "window / Direct3D initialization failed (窗口或 Direct3D 初始化失败)");
    }
    runtime_log::Write("INIT complete; entering message loop");

    autosave::Initialize(app);
    if (!updates::Initialize(app)) runtime_log::Fatal("update coordinator initialization failed");
    const auto forwardImports = [&] {
        if (!startup.Forward(app->MainWindow()))
            runtime_log::Write("STARTUP could not deliver file arguments");
        startup = {};
    };
    if (startup.project.empty()) {
        // MME initializes its extensions in the first scene. Give it a frame
        // before a synchronous file drop changes the working directory or
        // enters a modal model dialog. Never wait for a hidden viewport.
        if (!startup.imports.empty() && LegacyMmeLoaded()) updates::SafePoint(app);
        forwardImports();
    } else if (!*app->EnvFileName()) {
        if (!startup.imports.empty()) {
            constexpr char skipped[] = "STARTUP skipped imports after failed project open";
            runtime_log::Write("%s", skipped);
            runtime_log::Trace("%s", skipped);
        }
        startup = {};
    } else {
        startup.project = app->EnvFileName();
    }

    // Scene observers consume a project open on its first full frame. Keep
    // later files out of that object list, including during background FX
    // preparation. A hidden or deferred viewport must still pump messages.
    const auto safePoint = [&] {
        if (startup.project.empty()) {
            updates::SafePoint(app);
            return;
        }
        const auto before = CompletedEditorScenes();
        updates::SafePoint(app);
        if (startup.project != app->EnvFileName()) {
            runtime_log::Write("STARTUP project changed before first frame");
            startup = {};
            return;
        }
        if (CompletedEditorScenes() == before) return;
        runtime_log::Trace("STARTUP project scene completed");
        forwardImports();
    };
    if (!startup.imports.empty()) safePoint();
    MSG msg{};
    std::uint32_t timeHigh = 0;         // v7/ebp - high 32 bits of last tick
    DWORD timeLow = timeGetTime();      // Time/ebx
    app->MilliToSec() = 0.001f;         // [Block+0xA0B70] = flt_5318D0

    PeekMessageW(&msg, nullptr, 0, 0, 0);  // PM_NOREMOVE prime, original arg set
    // DIAG(fps): once per second append loop/pump/sleep statistics to the
    // file named by MIKUMIKUSTUDIO_PUMP_STATS.  Purely observational -
    // the loop below is untouched when the variable is unset.
    char pumpStatsPath[MAX_PATH]{};
    std::FILE* pumpStats = nullptr;
    if (GetEnvironmentVariableA("MIKUMIKUSTUDIO_PUMP_STATS",
                                pumpStatsPath, MAX_PATH) > 0) {
        pumpStats = std::fopen(pumpStatsPath, "a");
    }
    DWORD statsT0 = timeGetTime();
    std::uint64_t statsLoops = 0, statsMsgs = 0, statsPumps = 0;
    double statsSleepMs = 0.0, statsPumpMs = 0.0;
    updates::MessageBatch batch;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    const bool traceNavigation = GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_GESTURE_TRACE_FILE", nullptr, 0) > 1;
    if (traceNavigation) runtime_log::Trace("GESTURE queue ready");
#endif
#if !MMD_ORIGINAL_PROFILE
    enum class CliExportState { Disabled, WaitingScene, WaitingFrame, Exporting, Done };
    CliExportState cliExportState = cliExportPath.empty() ? CliExportState::Disabled : CliExportState::WaitingScene;
    std::uint64_t cliFrameWaitBefore = 0;
    ULONGLONG cliExportStartedAt = 0;
    int cliExportExitCode = 0;
    const auto beginCliExport = [&]() -> bool {
        D3DRenderer* locale = app->Renderer();
        HWND hwnd = app->MainWindow();
        if (!locale || !hwnd) return false;
        const int format = image_sequence::FormatFromPath(cliExportPath.c_str());
        if (format < 0) return false;
        wcscpy_s(app->CaptureSavePath(), kPathFieldCapacity, cliExportPath.c_str());
        image_sequence::BeginStill(app, format, std::nullopt);
        const std::int32_t oldW = locale->screenWidth;
        const std::int32_t oldH = locale->screenHeight;
        app->state.recRTW = oldW;
        app->state.recRTH = oldH;
        const std::int32_t renderW = app->RenderWidth();
        const std::int32_t renderH = app->RenderHeight();
        if (renderW > oldW || renderH > oldH) {
            locale->presentParameters.BackBufferWidth = renderW;
            locale->presentParameters.BackBufferHeight = renderH;
            locale->screenWidth = renderW;
            locale->screenHeight = renderH;
            if (!PostDeviceReset(app)) {
                image_sequence::CancelStillCapture(app);
                return false;
            }
        }
        RECT rc{0, 0, renderW, renderH};
        AdjustWindowRect(&rc, WS_POPUP | WS_CAPTION, FALSE);
        HWND recWnd = CreateWindowExW(
            0, L"RecWindow", L"MMS CLI Export", 0x80C80000,
            app->SidebarWidth() + 0x32, 0x64,
            rc.right - rc.left, rc.bottom - rc.top, hwnd, nullptr, hInstance, nullptr);
        app->RecordingWindow() = recWnd;
        if (!recWnd) {
            image_sequence::CancelStillCapture(app);
            return false;
        }
        if (test_window_mode::background) {
            runtime_log::Trace("CLI_EXPORT still preview hidden hwnd=%p frame=%d", recWnd, app->CurrentFrame());
        } else {
            ShowWindow(recWnd, SW_SHOW);
            UpdateWindow(recWnd);
        }
        RefreshMainWindowViewport(app);
        InvalidateRect(hwnd, &app->ViewportRect(), FALSE);
        app->state.timelineAdvanceRequested = 1;
        cliExportStartedAt = GetTickCount64();
        return true;
    };
#endif
    while (msg.message != WM_QUIT) {       // 18
        runtime_log::SetPhase("message loop");
        frame_rate::audit::PlaybackWaitLog::Interruption interruption;
        // Never hold a removed input message across a render. Start timing
        // the next batch after the safe point, including its first Peek.
        if (!build_profile::original) {
            if (!batch.removed) {
                batch.Begin(app);
            } else if (batch.ShouldYield(app)) {
                interruption.Begin(batch.removed < updates::MessageBatch::limit);
                safePoint();
                batch.Begin(app);
            }
        }
        frame_rate::audit::PlaybackWaitLog::Pump pump(interruption);
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
            if (traceNavigation) TraceNavigationMessage(msg);
#endif
            pump.Removed(msg);
            if (!build_profile::original) ++batch.removed;
            runtime_log::SetPhase("dispatch window message");
            if (msg.message == WM_CLOSE || msg.message == WM_QUIT)
                runtime_log::Write("EXIT_MESSAGE message=0x%04X code=%llu", msg.message,
                    static_cast<unsigned long long>(msg.wParam));
#if !MMD_ORIGINAL_PROFILE
            // Give a captured gesture first refusal of Escape, before either
            // shortcut table. Child editors and their IME retain their keys.
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
                (msg.hwnd == app->MainWindow() || IsChild(app->MainWindow(), msg.hwnd)) &&
                curve_host::CancelNativeCurveDrag(*app) && msg.hwnd == app->MainWindow()) continue;
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && plugins::UiPointerActive(app) &&
                (msg.hwnd == app->MainWindow() || IsChild(app->MainWindow(), msg.hwnd))) {
                const bool cancelled = plugins::HandleUiPointer(app, app->MainWindow(), msg.message, msg.wParam, msg.lParam, true);
                if (cancelled && msg.hwnd == app->MainWindow()) continue;
            }
            shortcut_settings::ObserveFunctionKey(msg, false);
#endif
            if (!bake::UiLocked() && msg.message==WM_KEYDOWN && !(msg.lParam&(1LL<<30)) &&
                (msg.hwnd==app->MainWindow()||IsChild(app->MainWindow(),msg.hwnd)) &&
                !plugins::OwnsPropertyInput(msg.hwnd) &&
                (plugin_menu::HandleShortcut(app,unsigned(msg.wParam)) ||
                 plugins::HandleShortcut(unsigned(msg.wParam), msg.hwnd == app->MainWindow()))) {
#if !MMD_ORIGINAL_PROFILE
                shortcut_settings::ObserveFunctionKey(msg, true);
#endif
                continue;
            }
            // Forward system shortcuts from focused child/floating controls.
            if (msg.message == WM_SYSKEYDOWN && msg.wParam == VK_RETURN &&
                (msg.lParam & (LPARAM(1) << 29)) != 0 &&
                (msg.hwnd == app->MainWindow() || IsChild(app->MainWindow(), msg.hwnd) ||
                 (app->FloatingWindow() && (msg.hwnd == app->FloatingWindow() || IsChild(app->FloatingWindow(), msg.hwnd))))) {
                SendMessageW(app->MainWindow(), msg.message, msg.wParam, msg.lParam);
                continue;
            }
            if (plugins::HandleDialogMessage(&msg)) {
#if !MMD_ORIGINAL_PROFILE
                shortcut_settings::ObserveFunctionKey(msg, true);
#endif
                continue;
            }
#if !MMD_ORIGINAL_PROFILE
            if (msg.message == WM_KEYDOWN && !bake::UiLocked() &&
                !plugins::OwnsPropertyInput(msg.hwnd) && shortcut_settings::Handle(app,msg)) {
                shortcut_settings::ObserveFunctionKey(msg, true);
                continue;
            }
#endif
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (pumpStats != nullptr) ++statsMsgs;
        } else {
            pump.Finish();
            if (!build_profile::original) {
                batch.removed = 0;
                safePoint();
#if !MMD_ORIGINAL_PROFILE
                if (cliExportState != CliExportState::Disabled && cliExportState != CliExportState::Done) {
                    const auto completed = CompletedEditorScenes();
                    if (cliExportState == CliExportState::WaitingScene && completed >= 2 && startup.imports.empty()) {
                        if (cliHasFrame) {
                            app->CurrentFrame() = cliFrame;
                            cliFrameWaitBefore = completed;
                            cliExportState = CliExportState::WaitingFrame;
                        } else {
                            if (beginCliExport()) {
                                cliExportState = CliExportState::Exporting;
                            } else {
                                runtime_log::Write("CLI_EXPORT failed to start: %ls", cliExportPath.c_str());
                                cliExportExitCode = ERROR_FUNCTION_FAILED;
                                cliExportState = CliExportState::Done;
                                PostMessageW(app->MainWindow(), WM_CLOSE, 0, 0);
                            }
                        }
                    } else if (cliExportState == CliExportState::WaitingFrame && completed > cliFrameWaitBefore) {
                        if (beginCliExport()) {
                            cliExportState = CliExportState::Exporting;
                        } else {
                            runtime_log::Write("CLI_EXPORT failed to start: %ls", cliExportPath.c_str());
                            cliExportExitCode = ERROR_FUNCTION_FAILED;
                            cliExportState = CliExportState::Done;
                            PostMessageW(app->MainWindow(), WM_CLOSE, 0, 0);
                        }
                    } else if (cliExportState == CliExportState::Exporting) {
                        if (!image_sequence::StillActive(app) && !app->RecordingWindow()) {
                            WIN32_FILE_ATTRIBUTE_DATA info{};
                            const bool ok = GetFileAttributesExW(cliExportPath.c_str(), GetFileExInfoStandard, &info) &&
                                (info.nFileSizeHigh > 0 || info.nFileSizeLow > 0);
                            runtime_log::Write("CLI_EXPORT finished ok=%d path=%ls", ok ? 1 : 0, cliExportPath.c_str());
                            cliExportExitCode = ok ? 0 : ERROR_FUNCTION_FAILED;
                            cliExportState = CliExportState::Done;
                            PostMessageW(app->MainWindow(), WM_CLOSE, 0, 0);
                        } else if (GetTickCount64() - cliExportStartedAt > 60000ULL) {
                            runtime_log::Write("CLI_EXPORT timed out: %ls", cliExportPath.c_str());
                            image_sequence::CancelStillCapture(app);
                            cliExportExitCode = ERROR_TIMEOUT;
                            cliExportState = CliExportState::Done;
                            PostMessageW(app->MainWindow(), WM_CLOSE, 0, 0);
                        }
                    }
                }
#endif
                updates::WaitForWork(app);
                continue;
            }
            const auto backupTick = GetTickCount64();
            autosave::RefreshCrashBackup(app, backupTick);
            autosave::Tick(app, backupTick);
            std::uint32_t nowLow = timeGetTime();           // v9
            std::uint32_t nowHigh = 0;                       // v10
            // v13 = (now - last) * 0.001.  x64 0x7FF7CB4FB4B0..0x7FF7CB4FB4B8:
            // the subtraction runs against the FULL 64-bit last tick
            // (sub rax, rdi), then one cvtsi2ss and a single-precision
            // mulss by the 0.001f slot (xmm7, same bits as MilliToSec).
            // The old port multiplied in double.
            const std::int64_t lastTick =
                (static_cast<std::int64_t>(timeHigh) << 32) | timeLow;
            float delta = static_cast<float>(
                static_cast<std::int64_t>(nowLow) - lastTick) * 0.001f;
            app->DeltaTime() = delta;                        // [Block+0xA077C]

            // v14 = 1/fpsLimit - delta (divss + subss, both float);
            // Sleep when cap enabled and positive.
            float sleepSec = 1.0f / app->EffectiveDisplayFps() - delta;
            if (app->RecordingWindow() == nullptr && sleepSec > 0.0f) {
                DWORD pre = timeGetTime();
                Sleep(static_cast<DWORD>(sleepSec * 1000.0f));
                // x64 0x7FF7CB4FB4FD: divss by the same 0.001f slot, then
                // cvttss2si r64.  Float division, not double: the last-ulp
                // difference is magnified by the truncation below.
                const std::uint64_t addMs = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(sleepSec / 0.001f));
                // The original keeps the tick in one 64-bit register and adds the
                // compensation with a single instruction (add rbx, rax at
                // 0x7FF7CB4FB516, on the value stored at Block+0xA1BB8), so a
                // carry out of the low word propagates to the high word. Writing
                // the two halves separately lost that carry, so the tick no longer
                // matched the value the original stores.
                // Defect AB-04.
                const std::uint64_t tick =
                    (static_cast<std::uint64_t>(nowHigh) << 32) + nowLow +
                    addMs;
                nowLow = static_cast<std::uint32_t>(tick);
                nowHigh = static_cast<std::uint32_t>(tick >> 32);
                app->DeltaTime() = sleepSec + app->DeltaTime();
                if (pumpStats != nullptr) statsSleepMs += timeGetTime() - pre;
            }
            app->TimeNowLow() = nowLow;                      // [Block+0xA0B68]
            app->TimeNowHigh() = nowHigh;                    // [Block+0xA0B6C]
            timeLow = nowLow;
            timeHigh = nowHigh;

            DWORD pumpT0 = pumpStats != nullptr ? timeGetTime() : 0;
            runtime_log::SetPhase("FrameDriver");
            FrameDriver(g_Block);                            // 0x46B090
            runtime_log::SetPhase("message loop");
            runtime_log::Heartbeat(app->CurrentFrame());
            if (pumpStats != nullptr) {
                statsPumpMs += timeGetTime() - pumpT0;
                ++statsPumps;
                ++statsLoops;
                DWORD elapsed = timeGetTime() - statsT0;
                if (elapsed >= 1000) {
                    std::fprintf(pumpStats,
                        "loops=%llu msgs=%llu pump=%llu pumpMs=%.0f "
                        "sleepMs=%.0f fpsLimit=%.2f\n",
                        (unsigned long long)statsLoops,
                        (unsigned long long)statsMsgs,
                        (unsigned long long)statsPumps,
                        statsPumpMs, statsSleepMs, app->EffectiveDisplayFps());
                    std::fflush(pumpStats);
                    statsT0 += elapsed;
                    statsLoops = statsMsgs = statsPumps = 0;
                    statsSleepMs = statsPumpMs = 0.0;
                }
            }
        }
    }
    if (pumpStats != nullptr) std::fclose(pumpStats);
    updates::Shutdown(app);

    if (g_Block != nullptr) {
        // The message loop is over: from here on a fault is a teardown fault
        // and is recorded without the modal report (the window is gone and
        // the settings are already written).
        runtime_log::BeginShutdown();
        runtime_log::SetPhase("ShutdownCleanup");
        MMDApp* victim = g_Block;
        ShutdownCleanup(g_Block);                            // 0x462C40
        cache_manager::Shutdown();
        runtime_log::Write("SHUTDOWN cleanup complete");
        runtime_log::SetPhase("delete application");
        delete victim;
        g_Block = nullptr;
    }
    ui_metrics::Write();
    runtime_log::NormalExit(static_cast<int>(msg.wParam));
#if !MMD_ORIGINAL_PROFILE
    if (cliExportExitCode != 0) return cliExportExitCode;
#endif
    return static_cast<int>(msg.wParam);
}
