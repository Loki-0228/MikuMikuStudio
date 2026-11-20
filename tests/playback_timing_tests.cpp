#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/frame_rate.hpp"
#include "mikumikustudio/globals.hpp"
#include "../src/window/playback_timing_ui.hpp"
#include "../src/window/physics_settings_controls.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../src/animation/native_camera_sampling.hpp"
#endif

#include <btBulletDynamicsCommon.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>

using namespace mikumikustudio;

namespace {

int failures = 0;

void Check(bool value, const char* label) {
    if (value) return;
    ++failures;
    std::printf("FAIL %s\n", label);
}

bool cancelSettings = false;
int settingsDialogs = 0;
LRESULT CALLBACK HideSettings(int code,WPARAM wp,LPARAM lp) {
    if (code==HCBT_CREATEWND) {
        auto* creation=reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
        if (!(creation->style&WS_CHILD)) creation->style&=~WS_VISIBLE;
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
LRESULT CALLBACK SettingsHook(int code,WPARAM wp,LPARAM lp) {
    if (code>=0) {
        const auto& message=*reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (message.message==WM_INITDIALOG && GetDlgItem(message.hwnd,physics_settings_controls::Rate)) {
            ++settingsDialogs;
            SetDlgItemTextW(message.hwnd,physics_settings_controls::Rate,L"960");
            SetDlgItemTextW(message.hwnd,physics_settings_controls::Iterations,L"25");
            SendMessageW(message.hwnd,WM_COMMAND,cancelSettings?IDCANCEL:IDOK,0);
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
void LiveSettingsDialog() {
    auto app=std::make_unique<MMDApp>(); app->state=MMDAppState{};
    auto hide=SetWindowsHookExW(WH_CBT,HideSettings,nullptr,GetCurrentThreadId());
    auto inspect=SetWindowsHookExW(WH_CALLWNDPROCRET,SettingsHook,nullptr,GetCurrentThreadId());
    Check(hide && inspect,"install hooks on the test's own dialogs");
    for(int language:{0,1,2}) {
        app->EnglishUI()=language; app->PlaybackTiming()=playback_timing::Settings{};
        cancelSettings=true; playback_timing_ui::HandleCommand(app.get(),32925);
        Check(app->PlaybackTiming().physics.baseRateHz==60 && app->PlaybackTiming().physics.solverIterations==10,
              "Cancel preserves live physics settings");
        cancelSettings=false; playback_timing_ui::HandleCommand(app.get(),32925);
        const auto& settings=app->PlaybackTiming();
        Check(settings.physics.baseRateHz==960 && settings.physics.solverIterations==25 && !settings.followPlaybackFps,
              "live dialog applies rate and iterations separately in every language");
    }
    UnhookWindowsHookEx(inspect); UnhookWindowsHookEx(hide);
    Check(settingsDialogs==6,"live settings dialogs complete without extra prompts");
}

#include "physics_preview_checks.inc"

struct Result {
    btVector3 position;
    std::uint64_t steps;
    double frame;
};

void CheckRecordingStartKey(std::uint32_t frame) {
    auto model = std::make_unique<mdl::ModelRecord>();
    auto* raw = reinterpret_cast<unsigned char*>(model.get());
    mdl::DisplayKey keys[3]{};
    keys[0].next = 1;
    keys[1].frame = frame;
    keys[1].next = 2;
    keys[1].visible = 1;
    keys[2].frame = frame + 1;
    keys[2].previous = 1;
    mdl::DisplayKeys(raw) = keys;

    const double start = double(frame) / playback_timing::kTimelineFps;
    InitModelTrackCursors(raw, start, 0);
    AdvanceModelKeyframes(raw, start, 0);
    Check(model->displayKeyCursor == 1 && model->loadComplete,
          "the first recorded sample evaluates the exact nonzero start key");
    AdvanceModelKeyframes(raw, (frame + 0.5) / playback_timing::kTimelineFps, 0);
    Check(model->displayKeyCursor == 2 && model->loadComplete,
          "a fractional sample stays between the start key and its successor");
}

Result Simulate(int playbackFps, int outputFps, bool recording, bool noise = false,
                bool followPlayback = false, bool pluginOwnsPhysics = false,
                bool trackedInput = false) {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    btSphereShape shape(1);
    btTransform initial;
    initial.setIdentity();
    initial.setOrigin(btVector3(0, 100, 0));
    btDefaultMotionState motion(initial);
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    btRigidBody body(btRigidBody::btRigidBodyConstructionInfo(1, &motion, &shape, inertia));
    world.addRigidBody(&body);

    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    PhysicsScene scene{};
    scene.world = &world;
    app->Physics() = &scene;
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::RigidRecord rigid{};
    rigid.mode = trackedInput ? 0 : 1;
    rigid.boneIndex = -1;
    rigid.position[1] = trackedInput ? 150.f : 100.f;
    rigid.body = &body;
    model->rigidTable = &rigid;
    model->rigidCount = 1;
    model->maxBoneLayer = -1;
    model->centerBone = -1;
    model->scenePtr = &scene;
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());

    auto& timing = app->PlaybackTiming();
    timing.playbackFps = playbackFps;
    timing.physics.solverIterations = 23;
    timing.physics.erp = .3f;
    timing.physics.cfm = .001f;
    timing.followPlaybackFps = followPlayback;
    app->PlaybackPhysicsClock().Reset(0);
    if (trackedInput) {
        // The motion state already carries the most recent live sensor input.
        body.setCollisionFlags(body.getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
        body.setActivationState(DISABLE_DEACTIVATION);
        app->PlaybackPhysicsClock().initialPosePending = false;
    }
    app->PlaybackPhysicsMode() = 1;
    app->NativePhysicsOverridden() = pluginOwnsPhysics;
    app->PlaybackActive() = 1;
    app->GravityY() = -1;
    app->GravityMagnitude() = 9.8f;
    app->GravityNoiseEnabled() = noise;
    app->GravityNoise() = 1;
    app->state.messageSeen = 1;
    app->PlaybackEndSeconds() = 10;
    app->AviRecordEndFrame() = 300;
    app->AviRecordFps() = static_cast<float>(outputFps);
    app->FrameStepPlayback() = recording;
    const int samples = 60 * outputFps / playbackFps;
    for (int i = 1; i <= samples; ++i) {
        app->TimeNowLow() = static_cast<unsigned>(std::lround(i * 1000.0 / outputFps));
        app->DeltaTime() = 1.f / outputFps;
        PlaybackCatchup(app.get(), trackedInput ? 1 : 0);
        PhysicsFrame(app.get(), 0);
    }
    if (!pluginOwnsPhysics) {
        const auto tuned=bake::SolverSettings(timing.physics,playback_timing::PhysicsRate(timing));
        Check(world.getSolverInfo().m_erp == tuned.erp && world.getSolverInfo().m_globalCfm == tuned.cfm && world.getSolverInfo().m_numIterations == 23,
              "live native physics receives independent ERP, CFM and iteration settings");
    }
    const Result result{body.getWorldTransform().getOrigin(),
        app->PlaybackPhysicsClock().step, app->PlaybackCursorSeconds() * 30};
    app->ModelSlot(0) = nullptr;
    app->Physics() = nullptr;
    world.removeRigidBody(&body);
    return result;
}

#if !MMD_ORIGINAL_PROFILE
void BridgeCaptureWindow() {
    playback_timing::PhysicsClock clock;
    clock.Reset(123.0 / playback_timing::kTimelineFps);
    Check(!clock.VisualBridgeSamples(60, false).Contains(123),
          "an initial visual draw cannot consume a stale bridge");
    clock.initialPosePending = false;
    clock.step = 1;
    Check(!clock.VisualBridgeSamples(60, false).Contains(124),
          "a display sample cannot arm a future bridge");
    clock.step = 2;
    Check(clock.VisualBridgeSamples(60, false).Contains(124),
          "an exact fixed sample in the current run qualifies");
    Check(!clock.VisualBridgeSamples(60, true).Contains(124),
          "a pending physics reset blocks visual bridge samples");
    clock.InvalidateVisualBridge(124.0 / playback_timing::kTimelineFps);
    clock.step = 4;
    const auto afterReset = clock.VisualBridgeSamples(60, false);
    Check(!afterReset.Contains(124) && afterReset.Contains(125),
          "the consumed reset rejects earlier captures but admits a new bridge");
    clock.Reset(124.5 / playback_timing::kTimelineFps);
    clock.initialPosePending = false;
    clock.step = 2;
    const auto afterSeek = clock.VisualBridgeSamples(60, false);
    Check(!afterSeek.Contains(124) && afterSeek.Contains(125),
          "a restart within an old bridge cannot reuse its captured pose");
}

void CheckCameraInterpolation() {
    curve_editor::Channel channel;
    channel.track.keys = {{4, 10}, {5, 30}};
    const auto& first = channel.track.keys[0];
    const auto& last = channel.track.keys[1];
    channel.nativeControls = {{}, {20, 20, 107, 107}};
    channel.controlGeometry = {{}, {first.outWeight, first.outSlope, last.inWeight, last.inSlope}};
    Check(native_camera_sampling::Sample(channel, 4.5).value == 10,
          "default sampling preserves the native adjacent camera hold");
    Check(native_camera_sampling::Sample(channel, 4.5, false, true).value == 20,
          "opt-in samples the authored native curve between adjacent frames");
    channel.track.keys.back().interpolation = animation_curve::Interpolation::Step;
    Check(native_camera_sampling::Sample(channel, 4.5, false, true).value == 10,
          "an explicitly authored Step segment remains discrete");
}
#endif

#include "playback_bone_interpolation_checks.inc"

void CheckCompletedPresentation() {
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->PlaybackActive() = 1;
    app->PlaybackPhysicsClock().Reset(0);
    auto& clock = app->PlaybackPhysicsClock();
    app->PlaybackCursorSeconds() = 1.0 / 60;
    Check(clock.PresentationDue(app->PlaybackCursorSeconds()), "first complete pose needs presentation");
    frame_rate::BeginScene(app.get());
    frame_rate::Presented(app.get(), true);
    Check(app->frameRate.presentedFrames == 0 && clock.PresentationDue(app->PlaybackCursorSeconds()),
          "an incomplete render neither counts FPS nor consumes the pending pose");
    frame_rate::BeginScene(app.get());
    frame_rate::CompleteScene(app.get());
    frame_rate::Presented(app.get(), false);
    Check(app->frameRate.presentedFrames == 0 && clock.PresentationDue(app->PlaybackCursorSeconds()),
          "failed presentation keeps the previous frame and permits a retry");
    frame_rate::BeginScene(app.get());
    frame_rate::CompleteScene(app.get());
    frame_rate::Presented(app.get(), true);
    Check(app->frameRate.presentedFrames == 1 && !clock.PresentationDue(1.0 / 60),
          "only successful complete scenes commit their playback timestamp");
    Check(clock.PresentationDue(2.0 / 60), "the next computed pose is eligible");
    clock.Reset(1.0 / 60);
    Check(clock.PresentationDue(1.0 / 60), "a seek or playback restart can present its initial pose");
}

}  // namespace

int main() {
    LiveSettingsDialog();
    // The conversion to seconds and back can round up at 31 and down at 123.
    CheckRecordingStartKey(31);
    CheckRecordingStartKey(123);
    CheckBonePlaybackInterpolation();
    CheckCompletedPresentation();
#if !MMD_ORIGINAL_PROFILE
    CheckPreviewBudget();
    CheckIdlePhysicsPreview();
    BridgeCaptureWindow();
    CheckCameraInterpolation();
#endif
    const auto baseline = Simulate(30, 30, true);
    Check(baseline.steps == 120 && baseline.position.y() < 99,
          "native physics advances at the independent 60 Hz rate");
    for (int playbackFps : {24, 30, 60, 120}) {
        for (int outputFps : {24, 30, 60, 120}) {
            if ((60 * outputFps) % playbackFps != 0) continue;
            for (bool recording : {false, true}) {
                const auto result = Simulate(playbackFps, outputFps, recording);
                Check(result.steps == baseline.steps, "fixed step count is independent of FPS");
                Check((result.position - baseline.position).length() < 1e-5f,
                      "native rigid body reaches the same position at the same authored frame");
                Check(std::abs(result.frame - 60) < 1e-4, "elapsed time advances the requested playback FPS");
            }
        }
    }
    const auto windy30 = Simulate(30, 30, true, true);
    const auto windy120 = Simulate(60, 120, false, true);
    Check((windy30.position - windy120.position).length() < 1e-5f,
          "wind is independent of render and playback rates");
    Check(Simulate(120, 120, true, false, true).steps == 240,
          "linked physics uses the playback FPS as its base rate");
    const auto overridden = Simulate(60, 60, true, false, false, true);
    Check(overridden.steps == 0 && overridden.position.y() == 100.f,
          "the host leaves plugin-owned physics untouched");
    const auto tracked = Simulate(60, 60, false, false, false, false, true);
    Check(tracked.steps == 120 && tracked.position.y() == 100.f,
          "fixed catch-up keeps the tracked model's live kinematic input");
    Check(recording_state::OutputFrameCount(0, 59, 60, 60) == 60 &&
          recording_state::OutputFrameCount(0, 59, 60, 30) == 120,
          "export count uses playback and output FPS independently");
    std::printf("playback timing failures=%d\n", failures);
    return failures ? 1 : 0;
}
