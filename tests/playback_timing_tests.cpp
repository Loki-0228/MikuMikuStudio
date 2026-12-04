#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/frame_rate.hpp"
#include "mikumikustudio/globals.hpp"
#include "../src/app/playback_physics_samples.hpp"
#include "../src/physics/physics_engine_settings.hpp"
#include "../src/window/playback_timing_ui.hpp"
#include "../src/window/physics_settings_controls.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../src/animation/native_camera_sampling.hpp"
#include "../src/plugins/physics_solver_registry.hpp"
#endif

#include "mikumikustudio/system_settings.hpp"

#include <btBulletDynamicsCommon.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <string_view>

using namespace mikumikustudio;

namespace {

int failures = 0;

void Check(bool value, const char* label) {
    if (value) return;
    ++failures;
    std::printf("FAIL %s\n", label);
}

bool cancelSettings = false;
bool resetSettings = false;
int settingsDialogs = 0;
int settingsEngineCount = 1;
int pickSettingsEngine = 0;
int initialSettingsEngine = 0;
const wchar_t* settingsTitle = L"";
constexpr int kEngineControl = 3706;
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
            wchar_t title[64]{};
            GetWindowTextW(message.hwnd,title,64);
            Check(std::wstring_view(title)==settingsTitle,"physics settings dialog title matches the language");
            SetDlgItemTextW(message.hwnd,physics_settings_controls::Rate,L"960");
            Check(!GetDlgItem(message.hwnd,physics_settings_controls::Iterations) &&
                  !GetDlgItem(message.hwnd,physics_settings_controls::Erp) &&
                  !GetDlgItem(message.hwnd,physics_settings_controls::Cfm),
                  "physics frame rate dialog hides manual solver tuning");
            const auto engine = GetDlgItem(message.hwnd,kEngineControl);
            Check(engine && SendMessageW(engine,CB_GETCOUNT,0,0)==settingsEngineCount,
                  "physics engine choices are available in the physics dialog");
            Check(SendMessageW(engine,CB_GETCURSEL,0,0)==initialSettingsEngine,
                  "physics dialog preselects the active engine");
            if (settingsEngineCount==2) {
                wchar_t name[64]{};
                SendMessageW(engine,CB_GETLBTEXT,1,reinterpret_cast<LPARAM>(name));
                Check(std::wstring_view(name)==L"PPF-Bone","physics menu uses the provider display name");
            }
            if (pickSettingsEngine>=0) SendMessageW(engine,CB_SETCURSEL,pickSettingsEngine,0);
            if (resetSettings) SendMessageW(message.hwnd,WM_COMMAND,MAKEWPARAM(107,BN_CLICKED),0);
            SendMessageW(message.hwnd,WM_COMMAND,cancelSettings?IDCANCEL:IDOK,0);
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
void LiveSettingsDialog() {
    auto app=std::make_unique<MMDApp>(); app->state=MMDAppState{};
    const auto bar=CreateMenu();
    for (int i=0;i<6;++i) AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(CreatePopupMenu()),L"Menu");
    const auto physics=GetSubMenu(bar,5);
    AppendMenuW(physics,MF_STRING,268,L"Reset");
    app->MainWindow()=CreateWindowExW(0,L"STATIC",L"",WS_OVERLAPPED,0,0,100,100,nullptr,bar,GetModuleHandleW(nullptr),nullptr);
    Check(app->MainWindow()!=nullptr,"create a hidden host window with the physics menu");
    auto hide=SetWindowsHookExW(WH_CBT,HideSettings,nullptr,GetCurrentThreadId());
    auto inspect=SetWindowsHookExW(WH_CALLWNDPROCRET,SettingsHook,nullptr,GetCurrentThreadId());
    Check(hide && inspect,"install hooks on the test's own dialogs");
    for(int language:{0,1,2}) {
        constexpr const wchar_t* titles[]{L"物理演算設定",L"Physics settings",L"物理运算设置"};
        settingsTitle=titles[language];
        app->EnglishUI()=language; app->PlaybackTiming()=playback_timing::Settings{};
        const auto initialEngine=physics_backend::Engine::Bullet275;
        physics_backend::Select(initialEngine);
        playback_timing_ui::RefreshMenu(app.get());
        wchar_t caption[64]{};
        GetMenuStringW(physics,32925,caption,64,MF_BYCOMMAND);
        Check(caption==std::wstring(settingsTitle)+L"…","physics menu label matches the dialog title");
        cancelSettings=true; playback_timing_ui::HandleCommand(app.get(),32925);
        Check(app->PlaybackTiming().physics.baseRateHz==60 && app->PlaybackTiming().physics.solverIterations==10,
              "Cancel preserves live physics settings");
        Check(physics_backend::Selected()==initialEngine,"Cancel preserves the physics engine");
        app->PlaybackTiming().physics.erp=.7f;
        app->PlaybackTiming().physics.cfm=.01f;
        app->PlaybackTiming().physics.solverIterations=25;
        cancelSettings=false; playback_timing_ui::HandleCommand(app.get(),32925);
        const auto& settings=app->PlaybackTiming();
        Check(settings.physics.baseRateHz==960 && settings.physics.solverIterations==10 && !settings.followPlaybackFps &&
              settings.physics.erp==.2f && settings.physics.cfm==0 &&
              physics_backend::Selected()==physics_backend::Engine::Bullet275,
              "physics dialog applies FPS and engine with automatic solver defaults in every language");
    }
    int expectedDialogs=6;
#if !MMD_ORIGINAL_PROFILE
    const MmsPhysicsSolverV1 solver{{sizeof(solver),1,0},MMS_PHYSICS_CAP_SPHERE,nullptr,
        [](void*,const MmsPhysicsSceneV1*,MmsPhysicsWorld*) -> MmsResult { return MMS_E_FAILED; },
        [](void*,MmsPhysicsWorld,const MmsPhysicsStepV1*) -> MmsResult { return MMS_E_FAILED; },
        [](void*,MmsPhysicsWorld) {}};
    MmsHandle handle=0;
    Check(physics_solver::Register(&solver,&solver,&handle,L"PPF-Bone")==MMS_OK,"register a named physics provider");
    settingsEngineCount=2; initialSettingsEngine=0; pickSettingsEngine=1;
    cancelSettings=true; playback_timing_ui::HandleCommand(app.get(),32925);
    Check(physics_solver::Active()==0,"Cancel keeps the built-in backend active");
    cancelSettings=false; playback_timing_ui::HandleCommand(app.get(),32925);
    Check(physics_solver::Active()==handle,"OK activates the selected provider");
    initialSettingsEngine=1; pickSettingsEngine=-1;
    playback_timing_ui::HandleCommand(app.get(),32925);
    Check(physics_solver::Active()==handle,"applying only a new FPS retains the provider");
    resetSettings=true; playback_timing_ui::HandleCommand(app.get(),32925); resetSettings=false;
    Check(physics_solver::Active()==0 && physics_backend::Selected()==physics_backend::Engine::Bullet275 &&
          app->PlaybackTiming().physics.baseRateHz==60,"Restore defaults restores the default engine and FPS");
    Check(physics_solver::RevokeOwner(&solver),"revoke the physics provider");
    settingsEngineCount=1; initialSettingsEngine=0;
    cancelSettings=true; playback_timing_ui::HandleCommand(app.get(),32925);
    expectedDialogs+=5;
#endif
    UnhookWindowsHookEx(inspect); UnhookWindowsHookEx(hide);
    Check(settingsDialogs==expectedDialogs,"physics settings dialogs complete without extra prompts");
    DestroyWindow(app->MainWindow()); app->MainWindow()=nullptr;
    physics_backend::Select(physics_backend::Engine::Bullet275);
}

#if !MMD_ORIGINAL_PROFILE
// A physics solver that advertises engine-specific settings. The dialog test
// checks the rendered controls, the values sent on OK and their persistence.
struct DialogSettingsProbe {
    std::string schema;
    std::string lastJson;
    unsigned applies = 0;

    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
                MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_ENGINE_SETTINGS, this,
                [](void*, const MmsPhysicsSceneV1*, MmsPhysicsWorld*) -> MmsResult {
                    return MMS_E_FAILED;
                }, [](void*, MmsPhysicsWorld, const MmsPhysicsStepV1*) -> MmsResult {
                    return MMS_E_FAILED;
                }, [](void*, MmsPhysicsWorld) {},
                nullptr,
            [](void* user) -> const char* {
                return static_cast<DialogSettingsProbe*>(user)->schema.c_str();
            },
            [](void* user, const char* json) -> MmsResult {
                auto& probe = *static_cast<DialogSettingsProbe*>(user);
                ++probe.applies;
                probe.lastJson = json ? json : "";
                return MMS_OK;
            }};
    }
};

constexpr const char* kDialogEngineSchema = R"({
  "schemaVersion": 1,
  "items": [
    {"id": "limit", "kind": "int", "label": {"en": "Substeps"}, "default": 8, "min": 1, "max": 8},
    {"id": "device", "kind": "enum", "label": {"en": "Device"}, "default": "cpu",
     "options": [
       {"value": "cpu", "label": {"en": "CPU"}},
       {"value": "cuda", "label": {"en": "CUDA"}, "available": false}
     ]}
  ]
})";

int engineSettingsDialogs = 0;
LRESULT CALLBACK EngineSettingsHook(int code, WPARAM wp, LPARAM lp) {
    if (code < 0) return CallNextHookEx(nullptr, code, wp, lp);
    const auto& message = *reinterpret_cast<CWPRETSTRUCT*>(lp);
    if (message.message != WM_INITDIALOG || !GetDlgItem(message.hwnd, physics_settings_controls::Rate))
        return CallNextHookEx(nullptr, code, wp, lp);
    ++engineSettingsDialogs;
    constexpr int base = playback_timing_ui::kEngineSettingsControlBase;
    const auto engine = GetDlgItem(message.hwnd, kEngineControl);
    Check(SendMessageW(engine, CB_GETCOUNT, 0, 0) == 2,
          "engine settings dialog lists the settings-capable provider");
    RECT plain{};
    GetClientRect(message.hwnd, &plain);
    SendMessageW(engine, CB_SETCURSEL, 1, 0);
    SendMessageW(message.hwnd, WM_COMMAND, MAKEWPARAM(kEngineControl, CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(engine));
    const auto limitControl = GetDlgItem(message.hwnd, base);
    const auto deviceControl = GetDlgItem(message.hwnd, base + 1);
    Check(limitControl != nullptr && deviceControl != nullptr,
          "engine settings controls render for a schema-aware engine");
    Check(SendMessageW(deviceControl, CB_GETCOUNT, 0, 0) == 2 &&
          SendMessageW(deviceControl, CB_GETITEMDATA, 1, 0) == 0,
          "unavailable enum options are listed and marked unavailable");
    char seeded[16]{};
    GetDlgItemTextA(message.hwnd, base, seeded, static_cast<int>(sizeof seeded));
    Check(std::string_view(seeded) == "4", "the dialog starts from the persisted value");
    RECT expanded{};
    GetClientRect(message.hwnd, &expanded);
    Check(expanded.bottom > plain.bottom, "the dialog grows when engine settings are shown");
    SendMessageW(engine, CB_SETCURSEL, 0, 0);
    SendMessageW(message.hwnd, WM_COMMAND, MAKEWPARAM(kEngineControl, CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(engine));
    Check(GetDlgItem(message.hwnd, base) == nullptr,
          "switching to a built-in engine removes the settings controls");
    RECT restored{};
    GetClientRect(message.hwnd, &restored);
    Check(restored.bottom == plain.bottom, "the dialog height is restored for a built-in engine");
    SendMessageW(engine, CB_SETCURSEL, 1, 0);
    SendMessageW(message.hwnd, WM_COMMAND, MAKEWPARAM(kEngineControl, CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(engine));
    SetDlgItemTextA(message.hwnd, base, "6");
    SendMessageW(message.hwnd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    return CallNextHookEx(nullptr, code, wp, lp);
}

struct SettingsFileSnapshot {
    std::filesystem::path path = mikumikustudio::system_settings::Path();
    bool existed = false;
    std::string bytes;
    SettingsFileSnapshot() {
        std::error_code ignored;
        existed = std::filesystem::exists(path, ignored);
        if (!existed) return;
        std::ifstream input(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    ~SettingsFileSnapshot() {
        std::error_code ignored;
        if (!existed) {
            std::filesystem::remove(path, ignored);
            return;
        }
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
};

void EngineSettingsDialog() {
    SettingsFileSnapshot snapshot;
    DialogSettingsProbe probe;
    probe.schema = kDialogEngineSchema;
    auto api = probe.Api();
    MmsHandle handle = 0;
    Check(physics_solver::Register(&probe, &api, &handle, L"PPF-Settings") == MMS_OK,
          "register the settings-capable provider for the dialog");
    Check(physics_engine_settings::SavePersisted("PPF-Settings",
              R"({"device":"cpu","limit":4})"),
          "seed persisted settings for the dialog");
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    const auto bar = CreateMenu();
    for (int i = 0; i < 6; ++i)
        AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(CreatePopupMenu()), L"Menu");
    const auto physics = GetSubMenu(bar, 5);
    AppendMenuW(physics, MF_STRING, 268, L"Reset");
    app->MainWindow() = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 100, 100,
        nullptr, bar, GetModuleHandleW(nullptr), nullptr);
    Check(app->MainWindow() != nullptr, "create a hidden host window for the engine settings dialog");
    auto hide = SetWindowsHookExW(WH_CBT, HideSettings, nullptr, GetCurrentThreadId());
    auto inspect = SetWindowsHookExW(WH_CALLWNDPROCRET, EngineSettingsHook, nullptr,
        GetCurrentThreadId());
    Check(hide && inspect, "install hooks on the engine settings dialog");
    app->EnglishUI() = 1;
    app->PlaybackTiming() = playback_timing::Settings{};
    physics_backend::Select(physics_backend::Engine::Bullet275);
    playback_timing_ui::RefreshMenu(app.get());
    playback_timing_ui::HandleCommand(app.get(), 32925);
    Check(engineSettingsDialogs == 1, "the engine settings dialog opened once");
    Check(probe.applies == 1 && probe.lastJson == R"({"device":"cpu","limit":6})",
          "confirming the dialog applies the edited engine settings");
    Check(physics_solver::Active() == handle, "confirming the dialog activates the provider");
    Check(physics_engine_settings::LoadPersisted("PPF-Settings") ==
              R"({"device":"cpu","limit":6})",
          "confirming the dialog persists the edited engine settings");
    UnhookWindowsHookEx(inspect);
    UnhookWindowsHookEx(hide);
    DestroyWindow(app->MainWindow());
    app->MainWindow() = nullptr;
    physics_backend::Select(physics_backend::Engine::Bullet275);
    Check(physics_solver::RevokeOwner(&probe), "revoke the dialog settings provider");
}
#endif

#include "physics_preview_checks.inc"

struct Result {
    btVector3 position;
    std::uint64_t steps;
    double frame;
    btVector3 velocity;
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
                bool trackedInput = false, int physicsFps = 60, bool idlePreview = false,
                int referenceRateHz = 60) {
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
    timing.physics.baseRateHz = physicsFps;
    timing.physics.solverIterations = 23;
    timing.physics.erp = .3f;
    timing.physics.cfm = .001f;
    timing.physics.parameterReferenceRateHz = referenceRateHz;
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
    app->PlaybackActive() = idlePreview ? 0 : 1;
    app->GravityY() = -1;
    app->GravityMagnitude() = 9.8f;
    app->GravityNoiseEnabled() = noise;
    app->GravityNoise() = 1;
    app->state.messageSeen = 1;
    app->PlaybackEndSeconds() = 10;
    app->AviRecordEndFrame() = 300;
    app->AviRecordFps() = static_cast<float>(outputFps);
    app->FrameStepPlayback() = recording && !idlePreview;
    const int samples = 60 * outputFps / playbackFps;
    for (int i = 1; i <= samples; ++i) {
        app->TimeNowLow() = static_cast<unsigned>(std::lround(i * 1000.0 / outputFps));
        app->DeltaTime() = 1.f / outputFps;
        PlaybackCatchup(app.get(), trackedInput ? 1 : 0);
        PhysicsFrame(app.get(), 0);
    }
    if (!pluginOwnsPhysics && !idlePreview) {
        const auto tuned=bake::SolverSettings(timing.physics,playback_timing::SimulationRate(timing));
        Check(world.getSolverInfo().m_erp == tuned.erp && world.getSolverInfo().m_globalCfm == tuned.cfm && world.getSolverInfo().m_numIterations == 23,
              "live native physics receives independent ERP, CFM and iteration settings");
    }
    const Result result{body.getWorldTransform().getOrigin(),
        app->PlaybackPhysicsClock().step, app->PlaybackCursorSeconds() * 30, body.getLinearVelocity()};
    app->ModelSlot(0) = nullptr;
    app->Physics() = nullptr;
    world.removeRigidBody(&body);
    return result;
}

#if !MMD_ORIGINAL_PROFILE
void CheckAviPhysicsStart() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->Physics() = &scene;
    app->PlaybackActive() = 1;
    app->PlaybackPhysicsMode() = 2;
    app->FrameStepPlayback() = 1;
    app->state.recordPlaybackStartPending = 1;
    app->AviRecordFps() = 30.f;
    // The production DirectShow graph supplies this marker only for AVI.
    DShowRecorder recorder{};
    recorder.aviMux = reinterpret_cast<IBaseFilter*>(&scene);
    app->Recorder() = &recorder;
    static int ticks;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++ticks; };
    const auto checkStart = [&](int expectedTicks, const char* label) {
        auto& clock = app->PlaybackPhysicsClock();
        clock.Reset(double(app->AviRecordStartFrame()) / playback_timing::kTimelineFps);
        app->PlaybackCursorSeconds() = clock.origin;
        ticks = 0;
        PreparePlaybackPhysics(app.get(), 0);
        PreparePlaybackPhysics(app.get(), 0);
        Check(ticks == expectedTicks && clock.step == 0 && app->PlaybackCursorSeconds() == clock.origin, label);
    };
    checkStart(1, "ordinary AVI settles once at frame zero");
    app->AviRecordStartFrame() = 10;
    app->state.recordSavedFrame = 10;
    checkStart(0, "nonzero ranges keep their explicit timeline origin");
    app->AviRecordStartFrame() = 0;
    checkStart(0, "a different editing frame does not contribute its settle tick");
    app->state.recordSavedFrame = 0;
    app->AviRecordFps() = 60.f;
    checkStart(1, "60 FPS AVI uses the same starting pose");
    app->AviRecordFps() = 120.f;
    checkStart(0, "sub-tick output keeps its fixed-step origin");
    app->AviRecordFps() = 30.f;
    app->ExportPhysicsStartEnabled() = true;
    checkStart(0, "explicit physics start keeps its exact time");
    app->ExportPhysicsStartEnabled() = false;
    app->PlaybackTiming().physics.baseRateHz = 120;
    checkStart(0, "custom physics rate keeps its fixed-step origin");
    app->PlaybackTiming().physics.baseRateHz = 60;
    app->PlaybackPhysicsMode() = 3;
    checkStart(0, "trace mode keeps its exact recording start");
    app->PlaybackPhysicsMode() = 2;
    app->Recorder()->aviMux = nullptr;
    checkStart(0, "MP4, MOV and image sequences keep their exact recording start");
    app->FrameStepPlayback() = 0;
    app->state.recordPlaybackStartPending = 0;
    checkStart(0, "ordinary playback starts at its exact authored time");
    DynamicsWorld::beforeStep = nullptr;
    app->Recorder() = nullptr;
    app->Physics() = nullptr;
}

// A solver that negotiates MMS_PHYSICS_CAP_STEP_TIMING. It records the last
// extended step record and publishes the input pose unchanged, so the playback
// checks only measure what the host sends.
struct ExternalTimingProbe {
    float timelineSpeed = 0.f, seconds = 0.f, frameBudgetSeconds = 0.f;
    std::uint32_t stepRateHz = 0, referenceRateHz = 0;
    unsigned steps = 0, created = 0;
    MmsPhysicsSolverV1 Api() {
        return {{sizeof(MmsPhysicsSolverV1), 1, 0},
            MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_STEP_TIMING, this,
            [](void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& probe = *static_cast<ExternalTimingProbe*>(user);
                if (!scene || scene->h.size != sizeof(*scene) || scene->bodyCount != 1 || scene->jointCount)
                    return MMS_E_ARGUMENT;
                const auto count = new (std::nothrow) std::uint32_t(scene->bodyCount);
                if (!count) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(count);
                ++probe.created;
                return MMS_OK;
            }, [](void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                auto& probe = *static_cast<ExternalTimingProbe*>(user);
                if (step->h.size != sizeof(MmsPhysicsStepV1) || step->h.major != 1 ||
                    step->h.minor != 0 || step->stateCount != *reinterpret_cast<std::uint32_t*>(world)) {
                    Check(false, "external solver receives the unified 1.0 step record for its scene");
                    return MMS_E_FAILED;
                }
                probe.timelineSpeed = step->timelineSpeed;
                probe.stepRateHz = step->stepRateHz;
                probe.referenceRateHz = step->referenceRateHz;
                probe.frameBudgetSeconds = step->frameBudgetSeconds;
                probe.seconds = step->seconds;
                ++probe.steps;
                for (std::uint32_t i = 0; i < step->stateCount; ++i) step->output[i] = step->input[i];
                return MMS_OK;
            }, [](void*, MmsPhysicsWorld world) { delete reinterpret_cast<std::uint32_t*>(world); }};
    }
};

void CheckExternalStepTiming() {
    physics_backend::Select(physics_backend::Engine::Bullet275);
    ExternalTimingProbe probe;
    const auto api = probe.Api();
    MmsHandle handle = 0;
    Check(physics_solver::Register(&probe, &api, &handle) == MMS_OK &&
          physics_solver::Select(&probe, handle) == MMS_OK,
          "register and activate a timing-aware external solver");
    if (physics_solver::Active() == handle) {
        // Playback keeps the physics rate per playback second while the
        // authored speed follows the playback frame rate.
        for (int playbackFps : {24, 30, 60, 120}) {
            playback_timing::Settings settings;
            settings.playbackFps = playbackFps;
            probe.steps = 0;
            Simulate(playbackFps, 30, false);
            const auto expectedSpeed = static_cast<float>(playback_timing::Speed(settings));
            const auto expectedRate = static_cast<std::uint32_t>(playback_timing::PhysicsRate(settings));
            Check(probe.steps >= 1 && probe.timelineSpeed == expectedSpeed &&
                  probe.stepRateHz == expectedRate && probe.referenceRateHz == 60 &&
                  probe.frameBudgetSeconds ==
                      static_cast<float>(playback_timing::kPhysicsCatchUpBudgetSeconds),
                  "external solver receives the playback timeline attributes");
            Check(std::abs(probe.seconds / probe.timelineSpeed - 1.f / float(probe.stepRateHz)) <=
                  1e-4f * (1.f + 1.f / float(probe.stepRateHz)),
                  "external solver wall step matches the dispatched physics rate");
        }
        // Frame-step recording is a full-computation path: no per-frame budget.
        probe.steps = 0;
        Simulate(60, 30, true);
        Check(probe.steps >= 1 && probe.timelineSpeed == 2.f &&
              probe.frameBudgetSeconds == 0.f,
              "frame-step recording passes a zero frame budget for full computation");
        // The parameter calibration reference rate is forwarded unchanged.
        probe.steps = 0;
        Simulate(60, 30, false, false, false, false, false, 60, false, 48);
        Check(probe.steps >= 1 && probe.timelineSpeed == 2.f && probe.stepRateHz == 60 &&
              probe.referenceRateHz == 48 &&
              probe.frameBudgetSeconds ==
                  static_cast<float>(playback_timing::kPhysicsCatchUpBudgetSeconds),
              "external solver receives the calibrated parameter reference rate");
        // Idle preview runs at authored speed with its planned step rate.
        probe.steps = 0;
        Simulate(30, 30, false, false, false, false, false, 240, true, 48);
        Check(probe.steps >= 1 && probe.timelineSpeed == 1.f && probe.referenceRateHz == 48 &&
              probe.stepRateHz >= 60 && probe.stepRateHz <= 240 &&
              probe.frameBudgetSeconds ==
                  static_cast<float>(playback_timing::kPhysicsCatchUpBudgetSeconds),
              "idle preview forwards its planned rate at authored speed");
    }
    Check(physics_solver::RevokeOwner(&probe), "retire the external timing solver");
    physics_backend::Select(physics_backend::Engine::Bullet275);
}

void CheckRealtimePlaybackDropsSteps() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher,&broadphase,&solver,&config);
    PhysicsScene scene{};
    scene.world=&world;
    auto app=std::make_unique<MMDApp>();
    app->state=MMDAppState{};
    app->Physics()=&scene;
    app->PlaybackPhysicsMode()=1;
    app->PlaybackActive()=1;
    app->PlaybackEndSeconds()=1;
    app->TimeNowLow()=100;
    app->state.messageSeen=1;
    auto& clock=app->PlaybackPhysicsClock();
    clock.Reset(0);
    // One solver step takes longer than the whole catch-up budget: the pass
    // computes what fits and drops the rest instead of slowing the timeline.
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld&) { Sleep(25); };
    PlaybackCatchup(app.get(),0);
    DynamicsWorld::beforeStep=nullptr;
    Check(clock.step==6 && clock.visualSampleReady,
          "a slow real-time pass drops the fixed steps that do not fit the budget");
    Check(std::abs(app->PlaybackCursorSeconds()-.1)<1e-9,
          "real-time playback keeps the wall-clock target instead of slowing the timeline");
    // The dropped interval is behind the clock; the next pass must not replay it
    // and must present the same wall-clock target without stepping.
    PlaybackCatchup(app.get(),0);
    Check(clock.step==6 && std::abs(app->PlaybackCursorSeconds()-.1)<1e-9,
          "a dropped physics interval is not replayed by the next pass");
    app->Physics()=nullptr;
}

void CheckRealtimeBudgetDebtAndPrediction() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->Physics() = &scene;
    app->PlaybackPhysicsMode() = 1;
    app->PlaybackActive() = 1;
    app->PlaybackEndSeconds() = 2.0;
    app->state.messageSeen = 1;

    // 1. A step that exceeds the 8 ms catch-up budget incurs budget debt so the
    //    following display frames skip blocking physics while keeping the cursor
    //    locked to wall time; once debt is repaid, stepping resumes.
    static int debtStepCalls = 0;
    debtStepCalls = 0;
    auto& clock = app->PlaybackPhysicsClock();
    clock.Reset(0.0);
    app->TimeNowLow() = 100;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) {
        ++debtStepCalls;
        Sleep(25);
    };
    PlaybackCatchup(app.get(), 0);
    Check(debtStepCalls == 1 && clock.step == 6 && clock.budgetDebtSeconds > 0.008 &&
          std::abs(app->PlaybackCursorSeconds() - 0.1) < 1e-9,
          "over-budget physics step records cross-frame budget debt");

    // Next frame repays one budget slice with 0 ms physics work and stays on wall time.
    app->TimeNowLow() = 133;
    PlaybackCatchup(app.get(), 0);
    Check(debtStepCalls == 1 && clock.visualSampleReady &&
          std::abs(app->PlaybackCursorSeconds() - 0.133) < 1e-9 &&
          clock.step >= 8,
          "debt frame skips blocking physics while keeping timeline on wall clock");

    // Continue advancing frames until debt is repaid, then verify stepping resumes.
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++debtStepCalls; };
    unsigned tMs = 166;
    for (int i = 0; i < 16 && debtStepCalls == 1; ++i, tMs += 33) {
        app->TimeNowLow() = tMs;
        PlaybackCatchup(app.get(), 0);
    }
    DynamicsWorld::beforeStep = nullptr;
    Check(debtStepCalls == 2 && clock.budgetDebtSeconds == 0.0,
          "physics stepping resumes cleanly once budget debt is repaid");

    // 2. Predictive budget cutoff: when one step takes ~5.5 ms (more than half
    //    of the 8 ms budget), the loop stops after 1 step instead of launching
    //    a second step that would push the frame to ~11 ms.
    static int predictedCalls = 0;
    predictedCalls = 0;
    clock.Reset(0.0);
    app->TimeNowLow() = 100;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) {
        ++predictedCalls;
        Sleep(5);
    };
    PlaybackCatchup(app.get(), 0);
    DynamicsWorld::beforeStep = nullptr;
    Check(predictedCalls == 1 && clock.step == 6 &&
          std::abs(app->PlaybackCursorSeconds() - 0.1) < 1e-9,
          "predictive catch-up stops before starting a second over-budget step");

    // 3. PreparePlaybackPhysics pre-creates an active external solver world
    //    without advancing simulation time, avoiding first-frame stalls after audio start.
    btSphereShape shape(1);
    btTransform initial;
    initial.setIdentity();
    initial.setOrigin(btVector3(0, 10, 0));
    btDefaultMotionState motion(initial);
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    btRigidBody body(btRigidBody::btRigidBodyConstructionInfo(1, &motion, &shape, inertia));
    world.addRigidBody(&body);
    ExternalTimingProbe probe;
    const auto api = probe.Api();
    MmsHandle handle = 0;
    Check(physics_solver::Register(&probe, &api, &handle) == MMS_OK &&
          physics_solver::Select(&probe, handle) == MMS_OK,
          "register external solver for playback prewarm check");
    clock.Reset(0.0);
    app->PlaybackCursorSeconds() = 0.0;
    PreparePlaybackPhysics(app.get(), 0);
    Check(probe.created == 1 && probe.steps == 0 && !clock.initialPosePending,
          "PreparePlaybackPhysics pre-creates the external solver world before stepping");
    app->TimeNowLow() = 17;
    PlaybackCatchup(app.get(), 0);
    Check(probe.created == 1 && probe.steps >= 1,
          "first playback frame reuses the pre-created external solver world");
    Check(physics_solver::RevokeOwner(&probe), "retire playback prewarm probe");
    physics_backend::Select(physics_backend::Engine::Bullet275);
    world.removeRigidBody(&body);
    app->Physics() = nullptr;
}

// Baking and recording must not drop steps: their schedules cover every fixed
// step at the authored rate regardless of the real-time frame budget.
void CheckRecordingPrerollKeepsSteps() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher,&broadphase,&solver,&config);
    PhysicsScene scene{};
    scene.world=&world;
    auto app=std::make_unique<MMDApp>();
    app->state=MMDAppState{};
    app->Physics()=&scene;
    app->PlaybackPhysicsMode()=1;
    app->PlaybackActive()=1;
    app->PlaybackEndSeconds()=1;
    app->state.messageSeen=1;
    auto& clock=app->PlaybackPhysicsClock();
    clock.Reset(0);
    constexpr double target=3.0/60.0;
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld&) { Sleep(25); };
    bool done=false;
    for (int pump=0;pump<8 && !done;++pump) done=AdvanceRecordingPhysicsPreroll(app.get(),target);
    DynamicsWorld::beforeStep=nullptr;
    Check(done && clock.step==3 && std::abs(app->PlaybackCursorSeconds()-target)<1e-9,
          "recording preroll computes every fixed step across pumps");
    app->Physics()=nullptr;
}

// Frame-step playback (AVI and image sequence recording) has no frame budget:
// every due fixed step is computed even when one step is slower than a frame.
void CheckFrameStepPlaybackKeepsSteps() {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher,&broadphase,&solver,&config);
    PhysicsScene scene{};
    scene.world=&world;
    auto app=std::make_unique<MMDApp>();
    app->state=MMDAppState{};
    app->Physics()=&scene;
    app->PlaybackPhysicsMode()=1;
    app->PlaybackActive()=1;
    app->FrameStepPlayback()=1;
    app->PlaybackEndSeconds()=10;
    app->AviRecordStartFrame()=0;
    app->AviRecordEndFrame()=2;
    app->AviRecordFps()=30.f;
    app->state.messageSeen=1;
    auto& clock=app->PlaybackPhysicsClock();
    clock.Reset(0);
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld&) { Sleep(25); };
    PlaybackCatchup(app.get(),0);
    PlaybackCatchup(app.get(),0);
    DynamicsWorld::beforeStep=nullptr;
    Check(clock.step==4 && std::abs(app->PlaybackCursorSeconds()-2.0/30.0)<1e-9,
          "frame-step playback computes every fixed step despite slow solver steps");
    app->Physics()=nullptr;
}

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

void CheckPhysicsSampleStretch() {
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    model->boneTable = &bone;
    model->boneCount = 1;
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    app->PlaybackPhysicsMode() = 1;
    bone.hasRigidBody = 1;
    bone.ikBackup[6] = 1;
    bone.matExtra[0] = bone.matExtra[5] = bone.matExtra[10] = bone.matExtra[15] = 1;
    playback_timing::PhysicsSamples samples;
    samples.Initialize(*app, 0, 60);
    bone.matExtra[0] = 3;
    samples.Complete(*app, 1);
    Check(samples.Apply(*app, .25) && bone.matExtra[0] == 1.5f &&
          samples.Apply(*app, .75) && bone.matExtra[0] == 2.5f,
          "fractional displays reuse the captured stretch endpoints");
    bone.matExtra[0] = 7;
    samples.Complete(*app, 2);
    Check(samples.Apply(*app, 1.5) && bone.matExtra[0] == 5,
          "a completed step blends the old upper stretch with the new sample");
    bone.matExtra[0] = 9;
    samples.Checkpoint(*app, 3);
    bone.matExtra[0] = 0;
    samples.Complete(*app, 4);
    Check(!samples.Apply(*app, 3.5), "a singular replacement endpoint rejects interpolation");
    Check(samples.Apply(*app, 4) && bone.matExtra[0] == 0, "an exact endpoint restores its original matrix");
    app->ModelSlot(0) = nullptr;
}

void CheckIncompletePhysicsInterpolationHoldsPrevious() {
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    auto model = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 2> bones{};
    std::array<mdl::BoneKey, 4> keys{};
    std::array<unsigned, 2> cursors{0, 1};
    std::array<unsigned char, 2> active{1, 1};
    mdl::DisplayKey display{};
    mdl::BoneOrderEntry order{};
    mdl::BoneReference attachment{-1, -1};
    order.linkedModel = order.linkedBone = -1;
    display.selectorStates = &attachment;
    model->boneTable = bones.data();
    model->boneCount = 2;
    model->boneKeys = keys.data();
    model->boneKeyCursors = cursors.data();
    model->boneTrackActive = active.data();
    model->displayKeys = &display;
    model->boneOrderTable = &order;
    model->boneOrderCount = 1;
    model->centerBone = -1;
    model->physicsMode = 2;
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    app->PlaybackPhysicsMode() = 1;
    for (auto& bone : bones) {
        bone.parent = bone.tailIdx = bone.slotIndex = -1;
        bone.type = mdl::BoneType::RotateMove;
        bone.hasRigidBody = 1;
        bone.rotQuat[3] = bone.rotQuat2[3] = bone.ikBackup[6] = 1.f;
        bone.matExtra[0] = bone.matExtra[5] = bone.matExtra[10] = bone.matExtra[15] = 1.f;
    }

    // 1. Atomic Apply failure: bone[0] must not be partially blended when bone[1] is singular,
    //    and HoldPreviousDisplay must restore the last completed displayed frame.
    playback_timing::PhysicsSamples samples;
    bones[0].ikBackup[0] = 1.f; bones[0].matExtra[12] = 1.f;
    bones[1].ikBackup[0] = 2.f; bones[1].matExtra[12] = 2.f;
    samples.Initialize(*app, 0.0, 60.0);
    bones[0].ikBackup[0] = 5.f; bones[0].matExtra[12] = 5.f;
    bones[1].ikBackup[0] = 6.f; bones[1].matExtra[12] = 6.f;
    samples.Complete(*app, 1.0 / 60.0);
    Check(samples.Apply(*app, 0.5 / 60.0) &&
          std::abs(bones[0].ikBackup[0] - 3.f) < 1e-5f &&
          std::abs(bones[1].ikBackup[0] - 4.f) < 1e-5f,
          "valid intermediate interpolation updates last displayed pose");
    // Corrupt upper endpoint for bone[1] so polar decomposition fails.
    bones[0].ikBackup[0] = 9.f; bones[0].matExtra[12] = 9.f;
    bones[1].ikBackup[0] = 99.f; bones[1].matExtra[0] = 0.f; bones[1].matExtra[5] = 0.f; bones[1].matExtra[10] = 0.f;
    samples.Complete(*app, 2.0 / 60.0);
    // Apply must reject atomically without half-writing bone[0].
    bones[0].ikBackup[0] = 3.f; bones[1].ikBackup[0] = 4.f;
    Check(!samples.Apply(*app, 1.5 / 60.0), "singular upper endpoint fails interpolation");
    Check(std::abs(bones[0].ikBackup[0] - 3.f) < 1e-5f, "failed interpolation does not partially mutate earlier bones");
    Check(samples.HoldPreviousDisplay(*app) &&
          std::abs(bones[0].ikBackup[0] - 3.f) < 1e-5f &&
          std::abs(bones[1].ikBackup[0] - 4.f) < 1e-5f,
          "HoldPreviousDisplay restores the last completed display pose");

    // 2. Real-time catch-up timeout: must keep wall-clock target (not jump ahead) and
    //    carry forward the previous completed frame's physics parameters.
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    model->scenePtr = &scene;
    app->Physics() = &scene;
    app->PlaybackActive() = 1;
    app->PlaybackEndSeconds() = 2.0;
    app->state.messageSeen = 1;
    bones[0].matExtra[0] = bones[0].matExtra[5] = bones[0].matExtra[10] = bones[0].matExtra[15] = 1.f;
    bones[1].matExtra[0] = bones[1].matExtra[5] = bones[1].matExtra[10] = bones[1].matExtra[15] = 1.f;
    bones[0].ikBackup[0] = 1.25f; bones[0].matExtra[12] = 1.25f;
    auto& clock = app->PlaybackPhysicsClock();
    clock.Reset(0.0);
    clock.initialPosePending = false;
    app->TimeNowLow() = 0;
    PlaybackCatchup(app.get(), 0);
    Check(clock.visualSampleReady && std::abs(bones[0].ikBackup[0] - 1.25f) < 1e-5f,
          "initial completed display pose is captured before slow catch-up");

    // Advance to a fractional wall target (91 ms -> between step 5 and step 6 at 60 Hz).
    // Simulate a slow solver that mutates bone physics mid-catchup and exceeds the 8 ms budget.
    static mdl::BoneRecord* slowBone = nullptr;
    slowBone = &bones[0];
    app->TimeNowLow() = 91;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) {
        if (slowBone) {
            slowBone->ikBackup[0] = -777.f;
            slowBone->matExtra[12] = -777.f;
        }
        Sleep(25);
    };
    PlaybackCatchup(app.get(), 0);
    DynamicsWorld::beforeStep = nullptr;
    slowBone = nullptr;
    Check(clock.visualSampleReady, "timeout fallback still yields a valid display sample");
    Check(std::abs(app->PlaybackCursorSeconds() - 0.091) < 1e-9,
          "incomplete catch-up keeps target time instead of jumping ahead to completed step");
    Check(std::abs(bones[0].ikBackup[0] - 1.25f) < 1e-5f &&
          std::abs(bones[0].matExtra[12] - 1.25f) < 1e-5f,
          "incomplete catch-up carries forward previous completed frame physics parameters");

    // Subsequent frame inside post-drop window (95 ms < 100 ms): still no complete bracket,
    // must continue holding previous frame physics parameters instead of exposing unfinished pose.
    app->TimeNowLow() = 95;
    PlaybackCatchup(app.get(), 0);
    Check(clock.visualSampleReady && std::abs(app->PlaybackCursorSeconds() - 0.095) < 1e-9,
          "post-drop intermediate sample stays on wall-clock target");
    Check(std::abs(bones[0].ikBackup[0] - 1.25f) < 1e-5f &&
          std::abs(bones[0].matExtra[12] - 1.25f) < 1e-5f,
          "post-drop intermediate sample continues holding previous completed physics parameters");

    app->Physics() = nullptr;
    app->ModelSlot(0) = nullptr;
}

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
    CheckPhysicsSampleStretch();
    CheckIncompletePhysicsInterpolationHoldsPrevious();
    CheckCompletedPresentation();
#if !MMD_ORIGINAL_PROFILE
    EngineSettingsDialog();
    CheckAviPhysicsStart();
    CheckPreviewBudget();
    CheckIdlePhysicsPreview();
    CheckRealtimePlaybackDropsSteps();
    CheckRealtimeBudgetDebtAndPrediction();
    CheckRecordingPrerollKeepsSteps();
    CheckFrameStepPlaybackKeepsSteps();
    BridgeCaptureWindow();
    CheckCameraInterpolation();
    CheckExternalStepTiming();
#endif
    const auto baseline = Simulate(30, 30, true);
    Check(baseline.steps == 120 && baseline.position.y() < 99,
          "native physics advances at the independent 60 Hz rate");
    for (int playbackFps : {24, 30, 60, 120}) {
        const auto reference=Simulate(playbackFps,30,true);
        std::printf("PHYSICS_RATE playback=%d physics=60 steps=%llu y=%.8g vy=%.8g baseline_vy=%.8g\n",
                    playbackFps,static_cast<unsigned long long>(reference.steps),reference.position.y(),reference.velocity.y(),baseline.velocity.y());
        Check((reference.velocity-baseline.velocity).length()<1e-3f,
              "physics and authored motion advance by the same simulated duration at every playback speed");
        for (int outputFps : {24, 30, 60, 120}) {
            if ((60 * outputFps) % playbackFps != 0) continue;
            for (bool recording : {false, true}) {
                const auto result = Simulate(playbackFps, outputFps, recording);
                Check(result.steps == std::uint64_t(3600/playbackFps), "physics FPS counts steps per playback second");
                Check((result.position - reference.position).length() < 1e-5f,
                      "native rigid body reaches the same position at the same authored frame");
                Check(std::abs(result.frame - 60) < 1e-4, "elapsed time advances the requested playback FPS");
            }
        }
    }
    const auto windy30 = Simulate(30, 30, true, true);
    const auto windy120 = Simulate(30, 120, false, true);
    Check((windy30.position - windy120.position).length() < 1e-5f,
          "wind is independent of display and output rates");
    Check(Simulate(120, 120, true, false, true).steps == 60,
          "linked physics uses the playback FPS as its base rate");
    for (int playbackFps : {30,60,120}) for (int outputFps : {30,60,120}) {
        for (bool recording : {false,true}) {
            const auto result=Simulate(playbackFps,outputFps,recording,false,false,false,false,120);
            Check(result.steps==std::uint64_t(7200/playbackFps),
                  "120 physics FPS uses the output/display time base independently of timeline speed");
            const double outputFrames=60.0*outputFps/playbackFps;
            Check(std::abs(result.steps/outputFrames-120.0/outputFps)<1e-10,
                  "120 physics FPS gives two steps at 60 FPS and one step at 120 FPS");
            std::printf("PHYSICS_RATE playback=%d output=%d recording=%d physics=120 steps=%llu y=%.8g vy=%.8g\n",
                        playbackFps,outputFps,recording,static_cast<unsigned long long>(result.steps),result.position.y(),result.velocity.y());
            Check((result.velocity-baseline.velocity).length()<1e-3f,
                  "higher physics FPS preserves elapsed physical time");
        }
    }
    // A non-integer ratio accumulates fixed ticks instead of rounding every frame.
    for (double outputFps : {24.0,59.94,144.0,240.0}) {
        playback_timing::Settings settings;
        settings.playbackFps=60;settings.physics.baseRateHz=120;
        playback_timing::PhysicsClock clock;clock.Reset(123.0/30);
        const double rate=playback_timing::SimulationRate(settings);
        for (int n=1;n<=1000;++n) {
            const double target=clock.origin+n*playback_timing::Speed(settings)/outputFps;
            while(clock.Due(target,rate))++clock.step;
            Check(clock.step==std::uint64_t(std::floor(n*120.0/outputFps+1e-9)),
                  "fractional output FPS retains the remaining physics time");
        }
    }
    const auto overridden = Simulate(60, 60, true, false, false, true);
    Check(overridden.steps == 0 && overridden.position.y() == 100.f,
          "the host leaves plugin-owned physics untouched");
    const auto tracked = Simulate(60, 60, false, false, false, false, true);
    Check(tracked.steps == 60 && tracked.position.y() == 100.f,
          "fixed catch-up keeps the tracked model's live kinematic input");
    Check(recording_state::OutputFrameCount(0, 59, 60, 60) == 60 &&
          recording_state::OutputFrameCount(0, 59, 60, 30) == 120,
          "export count uses playback and output FPS independently");
    std::printf("playback timing failures=%d\n", failures);
    return failures ? 1 : 0;
}
