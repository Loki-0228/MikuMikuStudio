// Opt-in production-host regression: <model.pmx> <motion.vmd> [--overload].
// Simulated 600 Hz calls through frame 660, then a forced real-time backlog.
#define NOMINMAX
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "../src/app/playback_physics_samples.hpp"
#include <MinHook.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <vector>

using namespace mikumikustudio;
namespace {
void Check(bool ok, const char* message) {
    if (!ok) { std::printf("FAIL %s\n", message); std::exit(1); }
}
LRESULT CALLBACK Hide(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) reinterpret_cast<CBT_CREATEWND*>(lp)->lpcs->style &= ~WS_VISIBLE;
    if (code == HCBT_ACTIVATE) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}
decltype(&ShowWindow) showWindow;
BOOL WINAPI KeepHidden(HWND window, int) { return showWindow(window, SW_HIDE); }
int WINAPI DialogA(HWND, LPCSTR text, LPCSTR, UINT) {
    std::printf("Unexpected dialog: %s\n", text); std::exit(2);
}
int WINAPI DialogW(HWND, LPCWSTR text, LPCWSTR title, UINT flags) {
    // The explicitly supplied motion is intentionally retargeted to this model.
    if ((flags & MB_TYPEMASK) == MB_OKCANCEL &&
        (std::wcscmp(title, L"MMS VMD") == 0 ||
         std::wcscmp(title, L"Load motion data") == 0 ||
         std::wcscmp(title, L"モーション読込") == 0 ||
         std::wcscmp(title, L"载入动作数据") == 0)) return IDOK;
    std::fwprintf(stderr, L"Unexpected dialog: %ls: %ls\n", title, text); std::exit(2);
}
template<class F> void Hook(F original, F replacement, F* trampoline) {
    Check(MH_CreateHook(reinterpret_cast<void*>(original), reinterpret_cast<void*>(replacement),
                       reinterpret_cast<void**>(trampoline)) == MH_OK, "create host visibility hook");
    Check(MH_EnableHook(reinterpret_cast<void*>(original)) == MH_OK, "enable host visibility hook");
}
void Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        Check(message.message != WM_QUIT, "host remains alive");
        if (message.message == WM_PAINT) ValidateRect(message.hwnd, nullptr);
        else { TranslateMessage(&message); DispatchMessageW(&message); }
    }
}
}
int wmain(int argc, wchar_t** argv) {
    const bool overload = argc == 4 && !std::wcscmp(argv[3], L"--overload");
    Check(argc == 3 || overload, "model and motion paths required");
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Check(MH_Initialize() == MH_OK, "initialize hooks");
    Hook(&ShowWindow, &KeepHidden, &showWindow);
    decltype(&MessageBoxA) boxA; decltype(&MessageBoxW) boxW;
    Hook(&MessageBoxA, &DialogA, &boxA); Hook(&MessageBoxW, &DialogW, &boxW);
    const auto hidden = SetWindowsHookExW(WH_CBT, Hide, nullptr, GetCurrentThreadId());
    auto app = std::make_unique<MMDApp>(); g_Block = app.get();
    app->state = MMDAppState{}; app->InitDefaults(); app->EnglishUI() = 1;
    Check(InitMainWindowAndD3D(app.get(), GetModuleHandleW(nullptr), SW_HIDE), "initialize production host");
    EnableD3D12Native(false);
    LoadModelFile(app.get(), argv[1], false);
    app->SelectedModelSlot() = 0; app->state.optflag[0] = 0;
    Check(app->SelectedModel() != nullptr, "load supplied PMX");
    Check(ImportVmdFile(app.get(), argv[2]), "load supplied VMD");
    auto& model = *mdl::Mdl(app->SelectedModel());
    Check(model.maxFrame >= 660, "motion covers the reported interval");
    app->PlaybackTiming().interpolate = true;
    app->PlaybackPhysicsMode() = 2; app->FpsLimit() = 1000;
    app->DeltaTime() = 1.f / 60; app->MessageSeen() = 10;
    FrameDriver(app.get()); Pump();
    app->PlaybackStartsAtCurrentFrame() = 0;
    app->TimeNowLow() = 100000; app->TimeNowHigh() = 0;
    SetWindowTextW(GetDlgItem(app->MainWindow(), panel::kPlayStartFrameEdit), L"0");
    SetWindowTextW(GetDlgItem(app->MainWindow(), panel::kPlayStopFrameEdit), L"700");
    CommandDispatch(GetDlgItem(app->MainWindow(), panel::kPlayButton), MAKEWPARAM(408, BN_CLICKED));
    Check(app->PlaybackActive(), "start normal playback");
    std::vector<float> previous(model.boneCount * 16);
    unsigned samples = 0, changed = 0, held = 0;
    // Use a deliberately expensive scene to exercise real budget skips.
    // Keep the regular interpolation check strict on normal scenes.
    static unsigned solverCalls = 0;
    unsigned skipped = 0, resumed = 0, checkedTransforms = 0;
    if (overload) DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++solverCalls; };
    for (unsigned sample = 0; sample <= (overload ? 600u : 13200u); ++sample) {
        Pump();
        app->TimeNowLow() = 100000 + unsigned(std::lround(sample * 1000.0 / 600));
        app->TimeNowHigh() = 0; app->DeltaTime() = 1.f / 600; app->MessageSeen() = 10;
        const auto before = app->frameRate.presentedFrames;
        auto& clock = app->PlaybackPhysicsClock();
        const auto stepBefore = clock.step;
        const auto callsBefore = solverCalls;
        const auto debtBefore = clock.budgetDebtSeconds;
        FrameDriver(app.get());
        if (overload) {
            const double target = std::lround(sample * 1000.0 / 600) * .001;
            Check(clock.visualSampleReady && clock.samples && clock.samples->Matches(*app, 60) &&
                  std::abs(app->PlaybackCursorSeconds() - target) < 1e-9 &&
                  clock.Completed(60) >= target - 1e-9 && clock.Completed(60) < target + 1.0 / 60 + 1e-9,
                  "overloaded playback keeps a valid display on wall time");
            const bool dropped = clock.step > stepBefore && solverCalls == callsBefore;
            if (dropped) {
                Check(clock.step == stepBefore + 1 && clock.budgetDebtSeconds < debtBefore,
                      "a skipped solver step repays debt");
                ++skipped;
            } else if (skipped && solverCalls > callsBefore) {
                ++resumed;
            }
            for (unsigned b = 0; b < model.boneCount; ++b) {
                const auto& bone = model.boneTable[b];
                if (!bone.hasRigidBody || bone.physicsDisabled) continue;
                float* saved = previous.data() + b * 16;
                if (dropped) {
                    Check(!std::memcmp(saved, bone.ikBackup, sizeof(bone.ikBackup)),
                          "a debt-only pass retains the displayed physics transform");
                    ++checkedTransforms;
                }
                std::memcpy(saved, bone.ikBackup, sizeof(bone.ikBackup));
                for (float value : bone.ikBackup) Check(std::isfinite(value), "held physics values are finite");
            }
            continue;
        }
        if (!clock.visualSampleReady || !clock.samples || !clock.samples->Covers(app->PlaybackCursorSeconds()))
            std::printf("sample=%u cursor=%.9f step=%llu completed=%.9f ready=%d matches=%d debt_ms=%.3f cost_ms=%.3f rate=%.3f\n",
                sample, app->PlaybackCursorSeconds(), clock.step, clock.Completed(60), int(clock.visualSampleReady),
                int(clock.samples && clock.samples->Matches(*app, 60)), clock.budgetDebtSeconds * 1000,
                clock.stepCostSeconds * 1000, playback_timing::SimulationRate(app->PlaybackTiming()));
        Check(clock.visualSampleReady && clock.samples && clock.samples->Covers(app->PlaybackCursorSeconds()),
              "every candidate is bracketed by completed physics samples");
        Check(clock.Completed(60) - app->PlaybackCursorSeconds() <= 1.0 / 60 + 1e-9,
              "physics precomputation stays within one independent tick");
        if (app->PlaybackCursorSeconds() >= 20) {
            ++samples; bool moved = false;
            for (unsigned b = 0; b < model.boneCount; ++b) for (unsigned c = 0; c < 16; ++c) {
                const float value = model.boneTable[b].matInit[c];
                Check(std::isfinite(value), "display bone matrices are finite");
                moved = moved || std::abs(previous[b * 16 + c] - value) > 1e-6f;
                previous[b * 16 + c] = value;
            }
            if (moved) ++changed;
            if (before == app->frameRate.presentedFrames) ++held;
            // Reusing the same timestamp must retain the displayed image and FPS.
            const auto presented = app->frameRate.presentedFrames;
            FrameDriver(app.get());
            Check(app->frameRate.presentedFrames == presented, "duplicate timestamp does not present or inflate FPS");
        }
        if (sample % 1200 == 0) std::printf("frame=%.3f physics_steps=%llu presented=%llu\n",
            app->PlaybackCursorSeconds() * 30, clock.step, app->frameRate.presentedFrames);
    }
    if (overload) {
        DynamicsWorld::beforeStep = nullptr;
        const bool accounted = skipped && resumed && checkedTransforms >= skipped && solverCalls + skipped == 60;
        std::printf("%s overload steps=%u skipped=%u resumed=%u transforms=%u\n",
                    accounted ? "PASS" : "FAIL", solverCalls, skipped, resumed, checkedTransforms);
        Check(accounted, "heavy scene exercises budget skips, resumes and accounts for every step");
        app->PlaybackActive() = 0; StopPlayback(app.get());
        ShutdownCleanup(app.get()); g_Block = nullptr; UnhookWindowsHookEx(hidden);
        return 0;
    }
    Check(changed > 1000 && samples >= 1200, "reported interval has intermediate moving poses above 60 Hz");
    // Jump farther than one pump can simulate even if it reaches the step
    // limit before the time budget. The motion must follow the playback clock.
    auto& clock = app->PlaybackPhysicsClock();
    const auto previousStep = clock.step;
    const auto presented = app->frameRate.presentedFrames;
    app->PlaybackEndSeconds() = 300;
    app->TimeNowLow() = 300000; app->MessageSeen() = 10;
    FrameDriver(app.get());
    Check(previousStep + 8192 < 12000 && clock.step == 12000 && !clock.Due(200, 60),
          "real-time playback drops excess backlog and re-anchors at the wall target");
    Check(clock.visualSampleReady && clock.samples->Covers(200) && !clock.samples->Covers(200 - .5 / 60),
          "the re-anchored endpoint cannot interpolate across dropped steps");
    Check(app->PlaybackCursorSeconds() == 200, "the playback cursor keeps pace with wall time");
    Check(app->frameRate.presentedFrames > presented, "physics backlog does not block presentation");
    const auto afterJump = app->frameRate.presentedFrames;
    FrameDriver(app.get());
    Check(clock.step == 12000 && app->frameRate.presentedFrames == afterJump,
          "repeating the re-anchored timestamp neither steps nor presents again");
    std::printf("PASS frames=600..660 samples=%u changed=%u held=%u bones=%u rigids=%u\n",
        samples, changed, held, model.boneCount, model.rigidCount);
    app->PlaybackActive() = 0; StopPlayback(app.get());
    ShutdownCleanup(app.get()); g_Block = nullptr; UnhookWindowsHookEx(hidden);
}
