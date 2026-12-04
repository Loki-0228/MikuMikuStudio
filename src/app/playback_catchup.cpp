#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/recording_state.hpp"
#include <chrono>
#include "mikumikustudio/runtime_log.hpp"
#include "recording_ack_wait.hpp"
#include <wrl/client.h>
// ===========================================================================
// VA 0x0046EEE0..0x0046F575 - playback / frame-step catch-up section of the
// FrameDriver (original: sub_46B090)
// ===========================================================================
// Field-exact port of the timeline->physics cursor machinery.  State (all
// verified from the live disassembly):
//   app+0x9E64C  physics cursor, seconds (float).  Advanced only here, in
//                1/60 steps (dbl_52EA08 = 1/60), then clamped to the target.
//   app+0x9E654  playback start time (frameA / 30.0, dbl_52BA68 = 30.0);
//                written by the play/seek handlers (CommandDispatch 408 at
//                0x487510/0x487536, FrameDriver section 7 at 0x479CF9, loop
//                restart at 0x46F32A) - NOT advanced during playback.
//   app+0x9E658  playback end time (frameB / 30.0).
//   app+0x9EDA8/AC  T0: wall-clock anchor (64-bit timeGetTime pair) reset at
//                play start / loop restart; the playing target is
//                9E654 + (TimeNow - T0) * MilliToSec.
//   app+0x9ED94  per-pass counter N: incremented at 0x46EFB7 every
//                FrameDriver pass, reset to 0 by section 7 (0x479D5A), so
//                N >= 1 whenever the frame-step target formula runs.
//   app+0x330    "frame advanced" master gate (set by play/seek handlers).
//   app+0x9ED90  frame-step mode flag (1 = paused stepping).
//
// Flow (0x46EEE0..0x46F575):
//   1. frame counter display: " %d" or, when 0xA0B4C (English/recording
//      display) is set, " %dframe recording(until %dframe)"; the shown
//      frame is frameA + (N*30)/measuredFps (0xA0B08).  Skipped when
//      0xA0D61 is set; N += 1 either way (0x46EFB7).
//   2. 0x46EFBE: app+0xA0D6C == 0 -> skip the whole section (jump to the
//      post-physics 0x46FEC4; the same gate also covers the accessory and
//      physics blocks downstream).
//   3. 0x46EFE8: app+0x330 == 0 -> nothing to advance, jump to 0x46F575.
//   4. 0x46EFEE: frame-step mode (0x9ED90 != 0):
//        var_14C8 = 1/fps (dead bookkeeping, never read);
//        target   = (frameA + 30.0/fps) / (N*30.0)          (0x46F011..54)
//        gate     : (uint)(int)(frameA + 30.0/fps) < (uint)(frameB+1)
//                   -> BLOCK 1 (0x46F12C), else the recording wait (0x46F070).
//   5. playing (0x9ED90 == 0): target = 9E654 + elapsed (0x46F264);
//      end(0x9E658) >= target -> BLOCK 2 (0x46F3D6), else the past-end
//      stop/loop path (0x46F2AF).
//   BLOCK 1 (0x46F12C..0x46F25B): cursor += 1/60; while target > cursor:
//     sub_4175A0(app, 1) [timeline advance] - ordered per-model pass
//     [morph 0x4970B0 + SetPhysicsMode(0, models, count)] - kinematic sync
//     0x4B22F0 in REVERSE slot order - stepSimulation(1/60, 10, 1/60) -
//     cursor += 1/60.  No selection skip.  Then cursor = target.
//   BLOCK 2 (0x46F3D6..0x46F562): same, but the ordered pass and the
//     FORWARD-order kinematic sync SKIP the selected model
//     (var_14A1 && app+0x2F8 == 0 && app+0x910 == slot).  Then
//     cursor = target and sub_4175A0(app, 0) (0x46F56C).
//   Past end (0x46F2AF): cursor = target (beyond end, verbatim); audio stop
//     pair 0x4C2680/0x4C2760 when 0xA06CC; loop (0x341): reread the frame
//     edit 0x199 -> atol -> 9E654 = frame/30, count = app+0xA0670,
//     cursor = 9E654, 0x433A40, audio reseek, T0 = now, sub_4175A0(0);
//     stop: 0x330 = 0, 0x4341E0, BM_SETCHECK(0) on item 0x198, and the
//     final sub_4175A0(0) is SKIPPED (jump straight to 0x46F575).
//
// FPU condition-code translation (exact):
//   "test ah,41h / jnz skip"  = skip unless target > t1 (NaN skips too) ->
//                               plain float > in C++.
//   "test ah,5 / jp  block2"  = end >= target (NaN also jumps) ->
//                               !(end < target).
//   "test ah,5 / jnp loop"    = continue while cursor < target (NaN exits)
//                               -> plain float < in C++.
//   1/60 additions: x86 runs them in double and rounds to float on store
//   (fstp dword); the x64 twin (sub_7FF7CB4474F0 region 0x7FF7CB44BA81
//   etc.) is a plain addss against the .rdata float 0x3C888889 - the
//   port follows the x64 single-precision form (behavior basis).
//
// The var_14A1 local ("selection active") is threaded in from FrameDriver
// where the original computes it (0x46DCA6..0x46DCCD): zeroed, then filled
// by the app callback at 0xA03D4 when 0x9ED90 == 0 && byte 0xA03B8 != 0.
//
// Port scope notes (docs/ARCHITECTURE.md section 8):
//   - sub_4175A0 (PlaybackPoseAdvance) is fully ported in
//     src/app/timeline_advance.cpp (per-model AdvanceModelKeyframes + camera/clip/
//     shadow/light/accessory key tracks); verified equivalent by the
//     AllStar play/stop A/B (post-stop kinematic-pose hashes identical
//     across every model slot).
//     Its second parameter is an integer flag (push 1 / push 0, compared
//     as a byte at 0x4175D7 - IDA's float prototype is wrong: the stack
//     slot is merely reused as a double scratch later in the function).
//   - The phase-15 null guards were reclaimed in phase 19: the Bullet
//     world and the app+0xA06C0 capture object are created by the ported
//     init path (SceneConstruct at WM_CREATE / InitMainWindowAndD3D's
//     0x408EA0 zeroing of the 0x6C object) before the message loop can
//     run the FrameDriver, matching the original's direct dereferences.
//     The recording wait itself stays unreachable until the frame-range
//     dialog (0x40F2F0) arms frame-step mode.
//   - flt_52B9F0 = 4294967296.0f (2^32) used as the unsigned-int-to-double
//     fixup; dbl_52BA68 = 30.0; dbl_52EA08 = 1/60; flt_52EA00 = 1/60f.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "btBulletDynamicsCommon.h"

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"
#include "playback_physics_samples.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/recording_state.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/update_coordinator.hpp"
#endif

namespace mikumikustudio {
namespace {

inline double& Cursor(MMDApp* app) {
    return app->PlaybackCursorSeconds();
}

double PlaybackTargetSeconds(MMDApp& s, std::uint64_t now) {
    const std::uint64_t t0 =
        (static_cast<std::uint64_t>(s.PlaybackClockAnchorHigh()) << 32) |
        s.PlaybackClockAnchorLow();
    std::int64_t elapsed = static_cast<std::int64_t>(now - t0);
    if (now < t0)
        elapsed += static_cast<std::int64_t>(1) << 32;
    constexpr double milliseconds = 0.001;
    return s.PlaybackStartSeconds() + elapsed * milliseconds *
        playback_timing::Speed(s.PlaybackTiming());
}

btDiscreteDynamicsWorld* PlayWorld(MMDApp* app) {
    PhysicsScene* scene = app->Physics();
    if (scene == nullptr)
        return nullptr;
    return scene->world;   // slot 64 / 0x40
}

// Recording wait (0x46F070..0x46F127): capture one frame through the
// app+0xA06C0 +0x68 interface (vtable slot 4, E_FAIL aborts), pump messages,
// sleep 1ms, until the byte behind app+0x9EDD4 turns non-zero; then sleep
// 500ms and finish with 0x464A00.  Returns true when the section should be
// treated as finished via the 0x46F575 exit (always the case here).
void FrameStepBeyondEnd(MMDApp* app) {
    if (!app || recording_state::Stopping(app) ||
        recording_state::Guard::Active(app->Recorder(), recording_state::Operation::GraphTeardown)) return;
    auto& s = *app;
    DShowRecorder* recorder = s.Recorder();
    Microsoft::WRL::ComPtr<IPushSource> pushOwner =
        recorder != nullptr
            ? static_cast<IPushSource*>(recorder->framePush)
            : nullptr;
    IPushSource* push = pushOwner.Get();
    unsigned char* flagPtr = s.RecordingCompletionFlag();

    // The graph's end-of-stream drain handles the last downstream delivery.
    // Retain the source while message dispatch can stop or replace recording.
    if (push) {
        const auto window = s.RecordingWindow();
        const auto frameStep = s.FrameStepPlayback();
        const auto current = [&] {
            return !recording_state::Stopping(app) && s.Recorder() == recorder &&
                recorder->framePush == push && s.RecordingWindow() == window &&
                s.FrameStepPlayback() == frameStep && s.RecordingCompletionFlag() == flagPtr;
        };
        const auto result = recording_state::WaitForAck(push, flagPtr, current,
            [&] { return recording_state::PumpRecordingMessages(current); });
        if (result != recording_state::AckResult::Ready) {
            if (result != recording_state::AckResult::Cancelled && current()) {
                runtime_log::Write("RECORDING final acknowledgement failed result=%d", static_cast<int>(result));
                FinishAviRecord(app);
            }
            return;
        }
    }
    FinishAviRecord(app, true);                                    // 0x46F122
}

// Past-end path while playing (0x46F2AF..0x46F3D1).
void PlayingBeyondEnd(MMDApp* app) {
    auto& s = *app;
    WaveAudioContext* audio = s.Audio();                    // app+0xCC
    if (s.WaveEnabled() != 0) {
        CloseDataFile(audio);                                // 0x46F2C4
        WaveStartPlayback(audio);                            // 0x4C2760
    }

    if (s.PlaybackLoopEnabled() != 0) {
        char text[256]{};
        GetWindowTextA(GetDlgItem(static_cast<HWND>(s.Hwnd()), panel::kPlayStartFrameEdit),
                       text, sizeof text);
        std::int32_t frame = 0;
        if (!frame_limits::ParsePlaybackBound(text, frame)) { s.PlaybackActive() = 0; StopPlayback(app); return; }
        // x64 0x7FF7CB44BC3E..0x7FF7CB44BC4B: cvtsi2ss of the
        // zero-extended frame, then divss by the 30.0f slot.
        s.PlaybackStartSeconds() = (std::max)(frame, 0) / 30.0;
        s.PlaybackPhysicsMode() = s.SavedPlaybackPhysicsMode();
        Cursor(app) = s.PlaybackStartSeconds();
        UpdateBoneFrames(app);                              // 0x433A40
        PreparePlaybackPhysics(app, 0);
        if (s.WaveEnabled() != 0 &&
            s.AutomaticFrameAdvanceEnabled() == 0) {
            SetFrameNormalized(
                s.FrameNormalization());
            WaveSeekAndFeed(audio, s.PlaybackStartSeconds() / playback_timing::Speed(s.PlaybackTiming()));
        }
#if !MMD_ORIGINAL_PROFILE
        if (updates::IsActive(app)) {
            const std::uint64_t now = updates::CurrentTickMilliseconds();
            s.TimeNowLow() = static_cast<std::uint32_t>(now);
            s.TimeNowHigh() = static_cast<std::uint32_t>(now >> 32);
        }
#endif
        s.PlaybackClockAnchorLow() =
            s.TimeNowLow();
        s.PlaybackClockAnchorHigh() = s.TimeNowHigh();
        PlaybackPoseAdvance(app, 0);                        // 0x46F56C
        return;
    }

    // stop playback (0x46F3A5..0x46F3D1); the final 0x4175A0(0) is skipped.
    s.PlaybackActive() = 0;
    StopPlayback(app);                                         // 0x4341E0
    SendMessageA(GetDlgItem(static_cast<HWND>(s.Hwnd()), panel::kPlayButton),
                 BM_SETCHECK, 0, 0);               // 0x46F3CB
}

}  // namespace

void PreparePlaybackPhysics(MMDApp* app, unsigned char selActive) {
    auto& clock = app->PlaybackPhysicsClock();
    if (!clock.initialPosePending || app->NativePhysicsMode() <= 0 || !PlayWorld(app)) return;
    const double target = Cursor(app);
    Cursor(app) = clock.origin;
    app->PhysicsResetPending() = 1;
    app->state.gravityNoiseTimer = 0;
    AdvancePlaybackPhysicsTracks(app);
    StepPlaybackPhysics(app, selActive, 0.f);
    const auto& timing = app->PlaybackTiming();
    if (app->state.recordPlaybackStartPending && app->FrameStepPlayback() && app->Recorder() && app->Recorder()->aviMux &&
        app->NativePhysicsMode() == 2 && !app->ExportPhysicsStartEnabled() &&
        app->state.recordSavedFrame == 0 && app->AviRecordStartFrame() == 0 &&
        timing.playbackFps == playback_timing::kTimelineFps && playback_timing::PhysicsRate(timing) == 60 &&
        (app->AviRecordFps() == 30.f || app->AviRecordFps() == 60.f)) {
        // Original AVI readback from frame zero includes the final 60 Hz
        // settle tick. Its inputs still belong to the starting pose.
        StepPlaybackPhysics(app, selActive, 1.f / 60.f);
    }
    clock.initialPosePending = false;
    Cursor(app) = target;
}

namespace {
double EffectiveCatchUpBudgetSeconds(const MMDApp* app) noexcept {
    const float displayFps = app ? app->EffectiveDisplayFps() : 0.0f;
    if (!std::isfinite(displayFps) || displayFps < 1.0f || displayFps > 65.0f) {
        return playback_timing::kPhysicsCatchUpBudgetSeconds;
    }
    // At 30-60 FPS display caps, one display interval (16.7-33.3 ms) routinely
    // needs 2+ fixed physics steps (e.g. 60 Hz at 30 FPS, or 120 Hz / catch-up
    // pairs at 60 FPS). Allow up to 60% of the display period (10 ms at 60 FPS,
    // 20 ms at 30 FPS) so routine steps are not cut off at 8 ms and frozen.
    return std::clamp(0.6 / static_cast<double>(displayFps),
                      playback_timing::kPhysicsCatchUpBudgetSeconds, 0.020);
}

double AdvanceFixedPhysics(MMDApp* app, unsigned char selActive, double target, bool bounded = false,
                           double maxTarget = (std::numeric_limits<double>::infinity)()) {
    if (app->NativePhysicsMode() <= 0 || !PlayWorld(app)) return target;
    PreparePlaybackPhysics(app, selActive);
    auto& clock = app->PlaybackPhysicsClock();
    const double rate = playback_timing::SimulationRate(app->PlaybackTiming());
    const float seconds = 1.f / rate;
    const bool cached = !app->FrameStepPlayback() && selActive == 0;
    const double catchUpBudget = EffectiveCatchUpBudgetSeconds(app);
    const double previous = Cursor(app);
    const double epsilon = 4 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(target));
    clock.visualSampleReady = true;
    if (cached) {
        if (!clock.samples || !clock.samples->Matches(*app, rate)) {
            clock.samples = std::make_shared<playback_timing::PhysicsSamples>();
            clock.samples->Initialize(*app, clock.Completed(rate), rate);
        } else if (target <= clock.Completed(rate) && !clock.Due(target, rate)) {
            if (clock.samples->Apply(*app, target)) {
                // Apply restored the displayed pose. The next fixed step restores
                // the solver endpoint before evaluating its animation tracks.
                return target;
            }
            // Intermediate interpolation is unavailable (for example, right after
            // dropping overdue steps before the next bracket completes): carry
            // forward the previous completed frame's physics parameters.
            clock.visualSampleReady = clock.samples->HoldPreviousDisplay(*app);
            return clock.visualSampleReady ? target : previous;
        }
        if (clock.budgetDebtSeconds > 0.0 &&
            (clock.Due(target, rate) || clock.Completed(rate) < target - epsilon)) {
            // A previous real-time step exceeded the per-frame physics budget.
            // Repay one budget slice by skipping physics on this display frame
            // so presentation cadence and audio stay synchronized.
            clock.budgetDebtSeconds = (std::max)(0.0, clock.budgetDebtSeconds - catchUpBudget);
            const double completed = clock.Completed(rate);
            if (completed < target - epsilon) {
                const auto dropped = static_cast<std::uint64_t>(
                    std::ceil((target - completed) * rate - epsilon * rate));
                clock.step += dropped;
                clock.samples->RebaseSimulation(*app, clock.Completed(rate));
            }
            clock.visualSampleReady = clock.samples->HoldPreviousDisplay(*app);
            return clock.visualSampleReady ? target : previous;
        }
        clock.samples->RestoreSimulation();
    }
    // Recording preroll may span several pumps; keep its remaining fixed steps
    // pending instead of skipping solver input samples. Real-time playback is
    // handled after the loop by dropping the steps it cannot finish in time.
    unsigned budget = app->FrameStepPlayback() && !bounded ? UINT_MAX : 8192;
    const auto passStart = std::chrono::steady_clock::now();
    const auto deadline = passStart +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(catchUpBudget));
    bool needsCheckpoint = false;
    unsigned stepsExecuted = 0;
    while (budget-- && (clock.Due(target, rate) || (cached && clock.Completed(rate) < target - epsilon))) {
        const double next = clock.Next(rate);
        const bool displayEndpoint = cached && next >= target - epsilon;
        if (displayEndpoint) clock.samples->Checkpoint(*app, clock.Completed(rate));
        Cursor(app) = next;
        ++clock.step;
        const auto stepStart = cached ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
        AdvancePlaybackPhysicsTracks(app);
        StepPlaybackPhysics(app, selActive, seconds);
        ++stepsExecuted;
        if (displayEndpoint) clock.samples->Complete(*app, next);
        needsCheckpoint = cached && !displayEndpoint;
        if (cached || bounded) {
            const auto now = std::chrono::steady_clock::now();
            if (cached) {
                const double stepSeconds = std::chrono::duration<double>(now - stepStart).count();
                clock.stepCostSeconds = clock.stepCostSeconds > 0.0
                    ? clock.stepCostSeconds * 0.8 + stepSeconds * 0.2
                    : stepSeconds;
                const double remaining = std::chrono::duration<double>(deadline - now).count();
                const double predictedNext = (std::max)(stepSeconds, clock.stepCostSeconds);
                if (remaining <= 0.0 || remaining < predictedNext) break;
            } else if (now >= deadline) {
                break;
            }
        }
    }
    if (cached && stepsExecuted > 0) {
        const double spent = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - passStart).count();
        const double overrun = spent - catchUpBudget;
        if (overrun > playback_timing::kPhysicsBudgetOverrunGraceSeconds) {
            clock.budgetDebtSeconds = (std::min)(
                playback_timing::kMaxPhysicsBudgetDebtSeconds,
                clock.budgetDebtSeconds + overrun);
        }
    }
    if (needsCheckpoint) clock.samples->Checkpoint(*app, clock.Completed(rate));
    if (bounded) {
        // Recording preroll computes every fixed step. Return the completed time
        // so the caller keeps the remaining steps pending for the next pump
        // instead of treating the wall target as already sampled.
        return clock.Completed(rate);
    }
    if (cached) {
        double completed = clock.Completed(rate);
        if (completed < target - epsilon) {
#if !MMD_ORIGINAL_PROFILE
            if (updates::IsActive(app)) {
                const std::uint64_t liveNow = updates::CurrentTickMilliseconds();
                app->TimeNowLow() = static_cast<std::uint32_t>(liveNow);
                app->TimeNowHigh() = static_cast<std::uint32_t>(liveNow >> 32);
                const double liveTarget = (std::min)(maxTarget, PlaybackTargetSeconds(*app, liveNow));
                if (liveTarget > target) target = liveTarget;
            }
#endif
            // Real-time playback follows the wall clock. When the solver cannot
            // finish the due fixed steps inside one catch-up budget, drop them
            // so the timeline stays on time, re-anchor the simulation state, and
            // carry forward the previous completed frame's physics parameters
            // instead of displaying an unfinished intermediate state.
            const double liveEpsilon = 4 * std::numeric_limits<double>::epsilon() *
                (std::max)(1.0, std::abs(target));
            const auto dropped = static_cast<std::uint64_t>(
                std::ceil((target - completed) * rate - liveEpsilon * rate));
            clock.step += dropped;
            completed = clock.Completed(rate);
            clock.samples->RebaseSimulation(*app, completed);
            clock.visualSampleReady = clock.samples->HoldPreviousDisplay(*app);
            return clock.visualSampleReady ? target : previous;
        }
        // Evaluate animation and physics at the same presented time.
        const double sample = (std::min)(target, completed);
        if (clock.samples->Apply(*app, sample)) {
            clock.visualSampleReady = true;
            return sample;
        }
        // Intermediate interpolation failed to complete: carry forward the
        // previous completed frame's physics parameters instead of jumping ahead.
        clock.visualSampleReady = clock.samples->HoldPreviousDisplay(*app);
        return clock.visualSampleReady ? target : previous;
    }
    return app->FrameStepPlayback() && clock.Due(target, rate) ? Cursor(app) : target;
}
}

bool AdvanceRecordingPhysicsPreroll(MMDApp* app, double target) {
    Cursor(app) = AdvanceFixedPhysics(app, 0, target, true);
    return Cursor(app) >= target;
}

// Physics-cursor catch-up of the FrameDriver (0x46EEE0..0x46F575).
// selActive is the var_14A1 local computed in FrameDriver (0x46DCA6).
void PlaybackCatchup(MMDApp* app, unsigned char selActive) {
    for (int slot=0; slot<kModelSlotCount; ++slot)
        if (auto* model=app->ModelSlot(slot)) bone_scale::RestoreTransforms(model);
    auto& s = *app;

    // ---- 1. frame counter display + N++ (0x46EEE0..0x46EFB7) ------------
    // x64 0x7FF7CB44B850..0x7FF7CB44B8A4, all single precision: N*30 as an
    // INTEGER (imul eax, 1Eh) then movd/cvtdq2ss, divss by the fps float,
    // addss the zero-extended frameA, cvttss2si r32.
    const bool recording = s.RecordingWindow() != nullptr &&
        s.FrameStepPlayback() != 0 && s.PlaybackActive() != 0 &&
        s.state.recordPlaybackStartPending == 0;
    if (recording && s.state.aviStereoOutput == 0) {
        const std::int32_t n = s.state.recordedFrameCount;
        const std::int32_t frameA = s.AviRecordStartFrame();
        const float fps = s.AviRecordFps();
        const int shown = static_cast<int>(n * double(s.PlaybackTiming().playbackFps) / fps + frameA);
        wchar_t buf[0x100];
        if (image_sequence::Active(app)) {
            swprintf_s(buf, image_sequence::Text(app,
                L"正在导出图片序列：第 %d 张（时间轴 %d / %d 帧）",
                L"Exporting image %d (timeline frame %d / %d)",
                L"連番画像出力中：%d 枚（フレーム %d / %d）"),
                n + 1, shown, s.AviRecordEndFrame());
        } else if (s.state.englishUI == 2) {
            swprintf_s(buf, 0x100, L"正在录制：第 %d 帧（结束帧 %d）",
                       shown, s.AviRecordEndFrame());
        } else if (s.state.englishUI != 0) {
            swprintf_s(buf, 0x100, L" %dframe recording(until %dframe)",
                       shown, s.AviRecordEndFrame());
        } else {
            swprintf_s(buf, 0x100, L" %d", shown);
        }
        SetWindowTextW(s.RecordingWindow(), buf);
    }
    if (s.FrameStepPlayback() != 0 && s.PlaybackActive() != 0 &&
        s.state.recordPlaybackStartPending == 0)
        s.state.recordedFrameCount += 1;

    // ---- 2./3. gates (0x46EFBE..0x46EFEE) --------------------------------
    if (s.state.messageSeen == 0)
        return;                                    // -> 0x46FEC4 (post)
    // The idle physics pass still uses the wall-clock delta. Active playback
    // instead advances at the independent fixed simulation timestamps.
    g_CatchupDtBudget = s.state.deltaTime;                   // 0xA06BC
    if (s.PlaybackActive() == 0)
        return;                                    // -> 0x46F575

    if (s.FrameStepPlayback() != 0) {
        // Output samples have their own rate, independent of the rate used
        // to map elapsed seconds to authored frames.
        const std::int32_t n = s.state.recordedFrameCount;
        const std::int32_t frameA = s.AviRecordStartFrame();
        const float fps = s.AviRecordFps();
        const int playbackFps = s.PlaybackTiming().playbackFps;
        const auto samples = recording_state::OutputFrameCount(frameA, s.AviRecordEndFrame(), fps, playbackFps);
        if (std::uint64_t(n) >= samples) {
            FrameStepBeyondEnd(app);
            return;
        }
        const double frame = frameA + n * double(playbackFps) / fps;
        Cursor(app) = AdvanceFixedPhysics(app, 0, frame / playback_timing::kTimelineFps);
        PlaybackPoseAdvance(app, 0);
        return;
    }

    // ---- 5. playing (0x46F264..) ------------------------------------------
    // MIKUMIKUSTUDIO_TRACE_PLAY: per-substep bone dump for the first model, first
    // 40 catch-up substeps after play starts (diagnostic only; compiled
    // under MIKUMIKUSTUDIO_DIAG).
#ifdef MIKUMIKUSTUDIO_DIAG
    const int count = s.NativePhysicsMode();
    const bool selSkip = selActive != 0;
    static int tracePlayLeft = -1;
    static int tracePassLeft = -1;
    if (const char* tp = getenv("MIKUMIKUSTUDIO_TRACE_PLAY")) {
        if (tracePlayLeft < 0) {
            FILE* tf = fopen(tp, "a");
            if (tf) {
                fprintf(tf, "play-start end=%f cursor=%f count=%d\n",
                        s.PlaybackEndSeconds(), Cursor(app),
                        count);
                fclose(tf);
            }
            tracePlayLeft = 400;
            tracePassLeft = 100;
            unsigned char* mdl = s.ModelSlot(0);
            FILE* tf2 = fopen(tp, "a");
            if (tf2 && mdl != nullptr) {
                const std::int32_t boneCnt = mdl::Mdl(mdl)->boneCount;
                unsigned char* const active =
                    mdl::Mdl(mdl)->boneTrackActive;
                std::uint32_t* const cursors =
                    mdl::Mdl(mdl)->boneKeyCursors;
                mikumikustudio::mdl::BoneRecord* const bones = mikumikustudio::mdl::Bones(mdl);
                const mdl::BoneKey* const keyList = mdl::BoneKeys(mdl);
                fprintf(tf2, "loadstate boneCnt=%d\n", boneCnt);
                for (int b = 0; b < boneCnt && b < 12; ++b)
                    fprintf(tf2,
                            "bone%d active=%d cursor=%d quat=%08X "
                            "keyframe=%d nextframe=%d\n",
                            b, active ? active[b] : -1,
                            cursors ? cursors[b] : -1,
                            *reinterpret_cast<std::uint32_t*>(
                                &bones[b].rotQuat[0]),
                            (keyList && cursors)
                                ? static_cast<int>(keyList[cursors[b]].frame)
                                : -1,
                            (keyList && cursors &&
                             keyList[cursors[b]].next != 0)
                                ? static_cast<int>(
                                      keyList[keyList[cursors[b]].next].frame)
                                : -1);
                fclose(tf2);
            } else if (tf2) {
                fclose(tf2);
            }
        }
    }
#endif
    const std::uint64_t now =
        (static_cast<std::uint64_t>(s.TimeNowHigh()) << 32) | s.TimeNowLow();
    const double target = PlaybackTargetSeconds(s, now);
    const double end = s.PlaybackEndSeconds();

#ifdef MIKUMIKUSTUDIO_DIAG
    if (tracePassLeft > 0) {
        --tracePassLeft;
        const std::uint64_t t0 =
            (static_cast<std::uint64_t>(s.PlaybackClockAnchorHigh()) << 32) |
            s.PlaybackClockAnchorLow();
        std::int64_t elapsed = static_cast<std::int64_t>(now - t0);
        if (now < t0) elapsed += static_cast<std::int64_t>(1) << 32;
        if (FILE* tf = fopen(getenv("MIKUMIKUSTUDIO_TRACE_PLAY"), "a")) {
            fprintf(tf,
                    "pass cursor=%.5f target=%.5f end=%.5f elapsed=%.3f "
                    "b330=%d sel=%d\n",
                    Cursor(app), target, end, static_cast<double>(elapsed),
                    s.PlaybackActive(), selSkip);
            fclose(tf);
        }
    }
#endif

    const double last = (std::min)(target, end);
    Cursor(app) = AdvanceFixedPhysics(app, selActive, last, false, end);
    if (!s.PlaybackPhysicsClock().visualSampleReady) return;
    PlaybackPoseAdvance(app, 0);
    const std::uint64_t afterNow =
        (static_cast<std::uint64_t>(s.TimeNowHigh()) << 32) | s.TimeNowLow();
    const double liveTarget = afterNow == now ? target : PlaybackTargetSeconds(s, afterNow);
    if (liveTarget > end && Cursor(app) >= end) PlayingBeyondEnd(app);
    return;
}

}  // namespace mikumikustudio
