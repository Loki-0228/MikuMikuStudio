#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/frame_rate.hpp"
#include "mikumikustudio/globals.hpp"
#include "../src/app/playback_physics_samples.hpp"
#include "../src/app/playback_step_audit.hpp"
#include "../src/physics/physics_engine_settings.hpp"
#include "../src/window/playback_timing_ui.hpp"
#include "../src/window/physics_settings_controls.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/global_key_layout.hpp"
#include "../src/animation/native_camera_sampling.hpp"
#include "../src/app/playback_sample_time.hpp"
#include "../src/app/playback_message_batch.hpp"
#include "../src/render/playback_frame_audit.hpp"
#include "../src/physics/mesh_hull_source.hpp"
#include "../src/physics/playback_constraint.hpp"
#include "../src/plugins/physics_solver_registry.hpp"
#if MMD_ENABLE_DX12
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/d3d12_views.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/model_vertex_cache.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "mikumikustudio/viewport_bounds.hpp"
#include "../src/render/dx12_render_submit_worker.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#include <wrl/client.h>
#endif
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
#include <limits>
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
void CheckPresentStatistics() {
    struct Chain {
        unsigned calls = 0;
        HRESULT count = S_OK, stats = S_OK;
        HRESULT GetLastPresentCount(UINT* value) { *value = ++calls; return count; }
        HRESULT GetFrameStatistics(DXGI_FRAME_STATISTICS* out) {
            out->PresentCount = calls - 1;
            out->PresentRefreshCount = calls * 2;
            return stats;
        }
    } chain;
    frame_rate::audit::PresentStatsLog log;
    log.Before(&chain, 1, 1);
    log.After(&chain, 1);
    log.Append(1);
    Check(!log.Enabled() && !chain.calls, "normal playback never queries DXGI statistics");

    log.Enable(3);
    log.Before(&chain, 2, 1); // Rejected, followed by another native attempt.
    chain.stats = DXGI_ERROR_FRAME_STATISTICS_DISJOINT;
    log.Before(&chain, 3, 2);
    chain.stats = S_OK;
    chain.count = E_FAIL;
    log.After(&chain, 3);
    log.Append(3);
    const auto& r = log[0];
    Check(r.serial == 3 && r.generation == 2 && r.before.submitted == 2 &&
          r.before.statsResult == DXGI_ERROR_FRAME_STATISTICS_DISJOINT && !r.before.displayed &&
          !r.before.refresh && r.after.countResult == E_FAIL && !r.after.submitted &&
          r.after.displayed == 2 && r.after.refresh == 6 &&
          r.before.begin.QuadPart > 0 && r.before.end.QuadPart <= r.after.begin.QuadPart,
          "present counters are independently valid on the successful attempt");
    log.Before(&chain, 4, 2);
    log.Append(0);
    log.Append(4);
    Check(!log[1].serial && !log[2].serial && log[1].before.countResult == E_PENDING &&
          log[2].after.statsResult == E_PENDING, "fallback cannot publish stale DXGI statistics");
    log.Before(&chain, 5, 3);
    log.After(&chain, 5);
    Check(chain.calls == 4, "stop querying when the playback log is full");
}

void CheckCarrierDispatch() {
    using Log = frame_rate::audit::PlaybackDispatchLog;
    auto& profile = playback_timing::ThreadProfile();
    const auto first = profile.sequence;
    Log ordinary;
    ordinary.Enable(1);
    ordinary.Begin(Log::Carriers);
    ordinary.End(Log::Carriers);
    Check(profile.sequence == first, "ordinary timing does not consume the carrier wait bitmap");

    Log log;
    log.Enable(5, true);
    const auto lookup = [&] {
        log.Begin(Log::Carriers);
        log.End(Log::Carriers);
    };
    log.Begin(Log::Carriers);
    Sleep(2);
    log.End(Log::Carriers);
    log.Begin(Log::Geometry);
    log.Next(Log::Finalize);
    log.End(Log::Geometry);
    log.Append();
    const auto& s = log.CarriersAt(0);
    Check(s.begin && s.end > s.begin && s.end <= log[0][Log::Geometry].begin &&
          (s.error ? !s.cycles && !s.switches && !s.reasons : s.switches && s.reasons),
          "carrier waits are independent of subsequent geometry reads");
    lookup();
    log.ResetFrom(Log::Geometry);
    log.Append();
    lookup();
    log.Append(false);
    log.Begin(Log::Carriers);
    log.Append();
    for (unsigned i = 1; i <= 3; ++i)
        Check(!log.CarriersAt(i).begin, "retries and incomplete lookups cannot publish stale carrier waits");
    log.Begin(Log::Carriers);
    PERFORMANCE_DATA other{};
    profile.Read(other);
    log.End(Log::Carriers);
    log.Append();
    Check(log.CarriersAt(4).error && !log.CarriersAt(4).reasons && !log.Detailed(),
          "interleaved reads invalidate carrier attribution and capacity stops capture");
}

void CheckGeometryDispatch() {
    using Log = frame_rate::audit::PlaybackDispatchLog;
    Log log;
    log.Enable(6, true);
    auto& profile = playback_timing::ThreadProfile();
    const unsigned first = profile.sequence;
    log.Begin(Log::Geometry);
    log.Next(Log::Bindings);
    log.Next(Log::Deformers);
    Sleep(2);
    log.Next(Log::Restore);
    log.Next(Log::Sort);
    log.Next(Log::Finalize);
    log.End(Log::Geometry);
    log.Append();
    const auto& parts = log.GeometryAt(0);
    const auto& total = log[0][Log::Geometry];
    long long ticks = 0;
    unsigned long long cycles = 0, reasons = 0;
    DWORD switches = 0;
    for (const auto& piece : parts) {
        ticks += piece.end - piece.begin - piece.margin;
        cycles += piece.cycles;
        reasons |= piece.reasons;
        switches += piece.switches;
    }
    Check(profile.sequence - first == Log::PieceCount + 1 && total.begin == parts[Log::Indices].begin &&
          total.end == parts[Log::Finalize].end && ticks == total.end - total.begin - total.margin &&
          parts[Log::Deformers].end > parts[Log::Deformers].begin,
          "geometry pieces share each boundary and charge each read once");
    Check(total.error ? !total.cycles && !total.switches && !total.reasons :
          total.cycles == cycles && total.reasons == reasons && total.switches == switches &&
          parts[Log::Deformers].switches && parts[Log::Deformers].reasons,
          "a wait inside the callback belongs to that piece and the whole geometry stage");
    log.Begin(Log::Geometry);
    log.Next(Log::Bindings);
    log.Next(Log::Deformers);
    log.ResetFrom(Log::Geometry);
    log.Begin(Log::Geometry);
    log.Next(Log::Finalize);
    log.End(Log::Geometry);
    log.Append();
    const auto& retry = log.GeometryAt(1);
    Check(retry[Log::Indices].begin && retry[Log::Finalize].end &&
          !retry[Log::Bindings].begin && !retry[Log::Deformers].begin && !retry[Log::Sort].begin,
          "retry without deformers or sorting clears old geometry pieces");
    log.Begin(Log::Geometry);
    log.Next(Log::Sort);
    PERFORMANCE_DATA other{};
    profile.Read(other);
    log.Next(Log::Finalize);
    log.End(Log::Geometry);
    log.Append();
    Check(log.GeometryAt(2)[Log::Sort].error && log[2][Log::Geometry].error &&
          !log[2][Log::Geometry].reasons, "an intervening read invalidates the piece and the aggregate");
    log.Begin(Log::Geometry);
    log.Next(Log::Sort);
    log.Append();
    log.Begin(Log::Geometry);
    log.Next(Log::Finalize);
    log.End(Log::Geometry);
    log.Append(false);
    log.Begin(Log::Geometry);
    log.Next(Log::Sort);
    log.Next(Log::Bindings);
    log.End(Log::Geometry);
    log.Append();
    for (unsigned i = 3; i < 6; ++i)
        Check(!log[i][Log::Geometry].begin && !log.GeometryAt(i)[Log::Indices].begin,
              "unfinished, unpresented or unordered pieces cannot leak into a later frame");
    Check(!log.Detailed(), "geometry profiling stops at capacity");
}

void CheckPlaybackDispatch() {
    using Log = frame_rate::audit::PlaybackDispatchLog;
    Log log;
    log.Begin(Log::Scene);
    log.End(Log::Scene);
    log.Append();
    Check(!log.Enabled(), "ordinary playback has no phase dispatch capture");
    log.Enable(3);
    Check(!log.Detailed(), "ordinary dispatch mode keeps geometry unsplit");
    log.Begin(Log::Wait);
    Sleep(2);
    log.End(Log::Wait);
    log.Begin(Log::Scene);
    log.End(Log::Scene);
    log.Begin(Log::Geometry);
    log.End(Log::Geometry);
    log.ResetFrom(Log::Geometry);
    log.Begin(Log::Present);
    log.End(Log::Present);
    log.Append();
    const auto& wait = log[0][Log::Wait];
    Check(wait.begin && wait.end > wait.begin && wait.margin >= 0 && wait.end - wait.begin >= wait.margin &&
          (wait.error ? !wait.cycles && !wait.switches && !wait.reasons : wait.switches && wait.reasons),
          "a timed wait reports switches and reasons or an explicit error");
    Check(log[0][Log::Scene].begin && !log[0][Log::Geometry].begin && log[0][Log::Present].end,
          "a native retry discards only the old native observations");
    log.Begin(Log::Scene);
    PERFORMANCE_DATA data{};
    playback_timing::ThreadProfile().Read(data);
    log.End(Log::Scene);
    log.Begin(Log::Geometry);
    log.Append();
    Check(log[1][Log::Scene].error && !log[1][Log::Scene].reasons &&
          !log[1][Log::Geometry].begin && !log[1][Log::Wait].begin,
          "an intervening read or unfinished phase cannot publish misleading reasons");
    log.End(Log::Geometry);
    log.Append();
    Check(!log.Enabled() && !log[2][Log::Geometry].end, "late phase completion cannot cross presentations");
}

void CheckPlaybackWaitLog() {
    using Log = frame_rate::audit::PlaybackWaitLog;
    Log log;
    log.Append();
    Check(!Log::Span{}.Current() && !log.TraceArming(), "ordinary playback does not time waits or arming");
    log.Enable(3, true, true);
    Check(log.TraceArming(), "timer arming timestamps are opt-in");
    log.Append();
    const Log::Span first;
    auto* e = first.Current();
    Check(e && !log[0].waits, "no interval before the first presentation");
    if (!e) return;
    e->Wait(false, 800, 10, 12, 20, WAIT_OBJECT_0 + 1, true);
    e->Peek(5);
    e->Dispatch(7, WM_TIMER, 23);
    e->Dispatch(2, WM_COMMAND, 27);
    e->Wait(false, 400, 35, 38, 60, WAIT_OBJECT_0, true, 36, 37);
    e->Wait(true, 1000, 64, 66, 80, WAIT_OBJECT_0, false);
    log.Stop();
    Check(!first.Current(), "retry cannot overwrite the first driver admission");
    log.Append();
    const auto& row = log[1];
    Check(row.waitTicks == 35 && row.gpuTicks == 16 && row.waits == 2 && row.timers == 1 &&
          row.messages == 1 && row.begin == 35 && row.enter == 38 && row.returned == 60 &&
          row.delayUs == 400 && std::string_view(row.reason) == "timer",
          "ordinary timer and message wakes are separate from fence waits");
    Check(row.armBegin == 36 && row.armEnd == 37 && row.threadId == GetCurrentThreadId(),
          "a GPU wait cannot replace the ordinary timer identity");
    Check(row.peekTicks == 5 && row.dispatchTicks == 9 && row.peakDispatch == 7 &&
          row.dispatched == 2 && row.peakMessage == WM_TIMER && row.peakTimer == 23,
          "sent messages are separate from queued dispatch and its peak timer");
    const Log::Span second;
    Check(!first.Current() && second.Current() && !second.Current()->waits,
          "a nested pump crossing a presentation cannot leak into the next interval");
    if (auto* next = second.Current()) {
        next->Wait(false, 1000, 81, 84, 90, WAIT_OBJECT_0 + 1, true, 82, 83);
        Check(next->armBegin == 82 && next->armEnd == 83, "message wake retains its own timer setup");
        next->Wait(false, 1000, 90, 91, 99, WAIT_TIMEOUT, false, 90, 91);
        Check(!next->armBegin && !next->armEnd && !next->threadId, "timeout fallback clears timer identity");
        next->Wait(false, 1000, 100, 101, 102, WAIT_FAILED, true);
        log.Append();
        Check(!second.Current() && !Log::Span{}.Current() && log[2].messages == 1 &&
              log[2].timeouts == 1 && log[2].failures == 1 && !log[2].timers,
              "timer fallback and failures are distinguished and recording stops at capacity");
    }
}

void CheckPlaybackMessageBatch() {
    updates::MessageBatch batch;
    batch.removed = 2;
    Check(!batch.CrossedDeadline(7000, 5000, 0), "an inactive batch keeps the ordinary message limit");
    batch.startedUs = 1000;
    Check(!batch.CrossedDeadline(4999, 5000, 0) && batch.CrossedDeadline(5000, 5000, 0),
          "only a due live frame splits a slow message batch");
    Check(!batch.CrossedDeadline(2999, 1500, 0) && batch.CrossedDeadline(3000, 1500, 0),
          "cheap input stays batched across a deadline");
    Check(!batch.CrossedDeadline(5000, 4000, 5001) && batch.CrossedDeadline(5001, 4000, 5001),
          "a pending retry delays the safe point");
    Check(!batch.CrossedDeadline(5000, 1000, 0) && !batch.CrossedDeadline(5000, 900, 0),
          "an already late renderer cannot monopolize input");
    batch.removed = 1;
    Check(!batch.CrossedDeadline(7000, 5000, 0), "do not render per message");
    Check(!batch.CheckPlayback(false) && !batch.startedUs && batch.removed == 1,
          "a pause on the first dispatch invalidates timing without losing the count");
    ++batch.removed;
    Check(!batch.CheckPlayback(true) && !batch.CrossedDeadline(7000, 5000, 0),
          "resuming in the same queue cannot reuse the old playback deadline");
    batch.startedUs = 4500;
    Check(batch.CheckPlayback(true) && batch.CrossedDeadline(7000, 5000, 0),
          "a new live batch can split normally");
}

void CheckPlaybackMessageResumes() {
    using Log = frame_rate::audit::PlaybackWaitLog;
    MSG msg{};
    msg.message = WM_NULL;
    Log log;
    log.Enable(5, true);
    log.Append();
    Log::Interruption deadline;
    deadline.Begin(true);
    log.Stop();
    log.Append();
    {
        Log::Pump pump(deadline);
        pump.Removed(msg);
    }
    Log::Interruption full;
    full.Begin(false);
    {
        Log::Pump pump(full);
        pump.Removed(msg);
    }
    log.Append();
    const auto& row = log[2];
    Check(!log[1].deadlineResumes && row.dispatched == 2 &&
          row.deadlineResumes == 1 && row.limitResumes == 1 && row.resumeTicks >= row.peakResume,
          "resume counts belong to the next dispatch, including a split across a present");
    Log::Interruption empty;
    empty.Begin(true);
    { Log::Pump pump(empty); }
    {
        Log::Pump stale(deadline);
        stale.Removed(msg);
    }
    {
        Log::Pump nested(empty);
        nested.Removed(msg);
        log.Append();
    }
    Check(!log[3].deadlineResumes && !log[3].limitResumes && log[3].dispatched == 1,
          "ignore empty queues, stale interruptions and dispatches crossing intervals");
    log.Append();
    Check(!log[4].deadlineResumes && !log[4].dispatched, "nested dispatch cannot leak a resume");
    Log minimal;
    minimal.Enable(2);
    minimal.Append();
    Log::Interruption off;
    off.Begin(true);
    Check(!off.log, "basic wait timing skips the interruption timestamp");
}

void CheckScheduledPlaybackTime() {
    using playback_timing::ScheduledElapsedSeconds;
    constexpr double period = 1'000'000.0 / 60;
    constexpr std::uint64_t jitter[] = {150, 500, 300};
    constexpr unsigned oldSteps[] = {60, 62, 62};
    playback_timing::FrameSchedule schedule{1'000'000};
    schedule.Complete(990'000, 995'000, period, true, false);
    Check(schedule.dueUs == 1'000'000 && schedule.fractionUs == 0 &&
          ScheduledElapsedSeconds(1000, 1'000'150, schedule.dueUs, schedule.fractionUs, period) == 1.0,
          "an early worker wake cannot nudge a sample past a physics endpoint");
    schedule.Complete(1'000'150, 1'002'000, period, false, false);
    const auto next = schedule;
    Check(next.dueUs == 1'016'666 && std::abs(next.fractionUs - 2.0 / 3) < 1e-10,
          "60 Hz carries the fractional deadline");
    // A worker wake only completes the previously held viewport sample.
    // Admission can precede the deadline even if DriverTick itself is late.
    for (const auto finish : {next.dueUs, next.dueUs + 1'000, next.dueUs + 20'000}) {
        auto held = next;
        held.Complete(next.dueUs - 1'000, finish, period, true, false);
        Check(held.dueUs == next.dueUs && held.fractionUs == next.fractionUs && !held.retryUs,
              "completing a held sample across a deadline leaves the regular tick due");
        held.Complete(finish, finish + 500, period, false, false);
        const bool rebased = finish - next.dueUs >= period;
        Check(held.dueUs == (rebased ? finish + 16'666 : 1'033'333) &&
              std::abs(held.fractionUs - (rebased ? 2.0 : 1.0) / 3) < 1e-10,
              "the regular tick alone advances or rebases the fractional deadline");
    }
    auto delayed = next;
    delayed.Complete(next.dueUs + 50, next.dueUs + 200, period, true, false);
    Check(delayed.dueUs == next.dueUs && delayed.fractionUs == next.fractionUs,
          "delayed dispatch does not turn a worker completion into an evaluation");
    delayed.Complete(next.dueUs - 20, next.dueUs + 200, period, true, true);
    Check(delayed.retryUs == next.dueUs + 1'200 && delayed.dueUs == next.dueUs &&
          delayed.fractionUs == next.fractionUs, "busy completion keeps the regular deadline and retry delay");
    schedule.Complete(1'016'800, 1'018'000, period, false, true);
    Check(schedule.dueUs == next.dueUs && schedule.fractionUs == next.fractionUs &&
          schedule.retryUs == 1'019'000, "a busy retry leaves the entire deadline intact");
    schedule.Complete(1'019'000, 1'021'000, period, false, false);
    Check(schedule.dueUs == 1'033'333 && std::abs(schedule.fractionUs - 1.0 / 3) < 1e-10 &&
          !schedule.retryUs, "retry success advances exactly one display slot");
    schedule.Complete(1'033'400, 1'061'000, period, false, false);
    Check(schedule.dueUs == 1'061'000 && !schedule.fractionUs,
          "a missed frame rebases both deadline components");
    // Exercise both the initial epoch and a playback start past DWORD wrap.
    for (const auto anchor : {0ull, 4'321'000'000'000ull}) {
        playback_timing::PhysicsClock clock;
        clock.Reset(123.0 / 30);
        clock.step = 59;
        for (std::uint64_t i = 0; i <= 3600; ++i) {
            const auto due = anchor + 1'000'000 + i * 1'000'000 / 60;
            const double fraction = (i * 1'000'000 % 60) / 60.0;
            const auto tick = due + jitter[i % 3];
            const auto elapsedMs = tick / 1000 - anchor / 1000;
            if (i < 3)
                Check((elapsedMs * 60 + 999) / 1000 == oldSteps[i],
                      "whole milliseconds reproduce the 60, 62, 62 upper endpoints");
            const double elapsed = ScheduledElapsedSeconds(elapsedMs, tick, due, fraction, period);
            if (!(std::abs(elapsed - (1.0 + i / 60.0)) < 1e-12)) {
                Check(false, "fractional 60 Hz deadlines retain phase over one minute");
                break;
            }
            // Match the completed upper bracket required for realtime interpolation.
            const double target = clock.origin + elapsed;
            const double epsilon = 4 * std::numeric_limits<double>::epsilon() * target;
            while (clock.Due(target, 60) || clock.Completed(60) < target - epsilon) ++clock.step;
            if (clock.step != 60 + i) {
                Check(false, "each scheduled 60 Hz sample needs exactly one additional physics step");
                break;
            }
        }
    }

    const auto sameTime = [](double a, double b) { return std::abs(a - b) < 1e-12; };
    Check(sameTime(ScheduledElapsedSeconds(35, 35'500, 30'000, 0, period), .0315),
          "a mildly late wake preserves at most four milliseconds of phase");
    Check(sameTime(ScheduledElapsedSeconds(34, 34'500, 30'000, 0, 5000), .032),
          "high refresh caps the adjustment at half a display period");
    Check(sameTime(ScheduledElapsedSeconds(35, 35'500, 30'500, 0, 5000), .035) &&
          sameTime(ScheduledElapsedSeconds(330, 330'500, 30'000, 0, period), .330),
          "a missed display period or long stall returns to the wall clock");
    Check(sameTime(ScheduledElapsedSeconds(1, 101'500, 99'900, 0, period), .001) &&
          sameTime(ScheduledElapsedSeconds(1, 101'500, 101'600, 0, period), .001) &&
          sameTime(ScheduledElapsedSeconds(1, 101'500, 0, 0, period), .001) &&
          sameTime(ScheduledElapsedSeconds(1, 0, 101'000, 0, period), .001),
          "pre-start, early and uncoordinated ticks keep the original elapsed time");
    const double now = ScheduledElapsedSeconds(1, 101'500, 101'500, .75, period);
    Check(now >= .001 && now <= .0015, "sub-microsecond carry never samples beyond the actual wake");
}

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
    unsigned hulls = 0, hullPoints = 0;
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
                probe.hulls = scene->hullCount;
                probe.hullPoints = scene->hullCount && scene->hulls ? scene->hulls[0].pointCount : 0;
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

struct PlaybackWorldFixture {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher{&config};
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world{&dispatcher, &broadphase, &solver, &config};
    PhysicsScene scene{};
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();

    PlaybackWorldFixture() {
        app->state = MMDAppState{};
        scene.world = &world;
        app->Physics() = &scene;
        app->PlaybackActive() = 1;
        app->PlaybackPhysicsMode() = 2;
        app->GravityY() = -1;
        app->GravityMagnitude() = 9.8f;
    }
    ~PlaybackWorldFixture() { app->Physics() = nullptr; }
};

#if MMD_ENABLE_DX12
// The ordinary timing suite needs no graphics device. This opt-in case uses
// the real preview and counts individual Bullet steps as well as clock ticks.
int FourViewStep() {
    PlaybackWorldFixture fixture;
    auto& app = *fixture.app;
    constexpr unsigned width = 800, height = 600;
    processor::ResetForTesting();
    Microsoft::WRL::ComPtr<IDirect3D9> factory;
    factory.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (!factory) {
        std::puts("SKIP hardware: D3D9 runtime unavailable");
        return 0;
    }
    std::wstring reason;
    const auto ordinal = processor::ResolveRenderer(factory.Get(), processor::Selection{}, reason);
    const auto adapter = processor::ActualRenderer().adapterId;
    const auto devices = gpu::EnumerateAdapters();
    if (!adapter || std::none_of(devices.begin(), devices.end(), [&](const auto& d) { return d.id == adapter; })) {
        std::puts("SKIP hardware: no matching D3D9 and D3D12 hardware adapter");
        return 0;
    }
    app.MainWindow() = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"MMS shared physics step",
        WS_POPUP, 0, 0, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(app.MainWindow() != nullptr, "create hidden playback host");
    if (!app.MainWindow()) return 1;
    auto renderer = std::make_unique<D3DRenderer>();
    Microsoft::WRL::ComPtr<IDirect3DDevice9> device;
    struct HostScope {
        MMDApp& app;
        MMDApp* previous = g_Block;
        ~HostScope() {
            EnableD3D12Native(false);
            app.Renderer() = nullptr;
            DestroyWindow(app.MainWindow());
            app.MainWindow() = nullptr;
            g_Block = previous;
        }
    } host{app};
    g_Block = &app;
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.hDeviceWindow = app.MainWindow();
    Check(SUCCEEDED(factory->CreateDevice(ordinal, D3DDEVTYPE_HAL, app.MainWindow(),
          D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, device.GetAddressOf())),
          "create matched D3D9 HAL device");
    if (!device) return 1;
    processor::RecordDeviceResult(true, false, L"");
    renderer->device = device.Get();
    renderer->d3d9 = factory.Get();
    renderer->hwnd = app.MainWindow();
    renderer->aspectRatio = 1;
    app.Renderer() = renderer.get();
    app.RenderWidth() = width;
    app.RenderHeight() = height;
    app.viewportRender.automatic = true;
    app.viewportRender.percent = 100;
    RECT client{};
    Check(GetClientRect(app.MainWindow(), &client) != FALSE, "read playback client");
    const auto panels = MainPanelLayout(&app, client.bottom);
    const auto rows = FitViewportToolbarRows(panels.bottomTop, ui_scale::Percent());
    FrameViewportGeometry geometry{};
    Check(CalculateFrameViewport(client, app.SidebarWidth(), 0, FrameViewportMode::Docked,
          width, height, geometry, 0, 0, 0, panels.bottomExtra, rows), "calculate playback viewport");
    app.ViewportRect() = geometry.scene;
    D3DMATRIX identity{};
    identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    for (auto transform : {D3DTS_WORLD, D3DTS_VIEW, D3DTS_PROJECTION})
        Check(SUCCEEDED(device->SetTransform(transform, &identity)), "install identity camera transform");
    Check(d3dx::Get().Load() && FrameViewportRenderable(&app), "admit the hidden editor viewport");
    if (failures) return 1;

    // A free falling sphere drives a PMD root. Initial body and bone transforms
    // coincide, so the pose must move even though the editing cursor is parked.
    btSphereShape shape(1);
    btDefaultMotionState motion(btTransform::getIdentity());
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    btRigidBody body(1, &motion, &shape, inertia);
    mdl::RigidRecord rigid{};
    rigid.mode = 1;
    rigid.mass = rigid.size[0] = 1.f;
    rigid.body = &body;
    std::memcpy(rigid.invTransform, &identity, sizeof(identity));
    mdl::BoneRecord bone{};
    bone.parent = bone.tailIdx = bone.slotIndex = -1;
    bone.type = mdl::BoneType::RotateMove;
    bone.hasRigidBody = 1;
    bone.rotQuat[3] = bone.rotQuat2[3] = bone.ikBackup[6] = 1.f;
    std::memcpy(bone.matInit, &identity, sizeof(identity));
    std::memcpy(bone.matExtra, &identity, sizeof(identity));
    mdl::BoneOrderEntry order{};
    order.linkedModel = order.linkedBone = -1;
    mdl::BoneKey key{};
    std::uint32_t cursor = 0;
    unsigned char active = 0;
    mdl::PmdVertex vertices[3]{};
    for (int i = 0; i < 3; ++i) {
        vertices[i].position[0] = .5f * (i - 1);
        vertices[i].position[1] = i == 1 ? .5f : -.5f;
        vertices[i].position[2] = .5f;
        vertices[i].normal[2] = -1.f;
        vertices[i].weightPercent = 100;
        vertices[i].edgeDisabled = 1;
    }
    WORD indices[]{0, 0, 1, 0, 2, 0};
    mdl::ModelMaterialRecord material{};
    material.faceVertexCount = 3;
    material.toonReference = 0xff;
    std::fill_n(material.diffuse, 4, 1.f);
    std::fill_n(material.ambient, 3, 1.f);
    auto model = std::make_unique<mdl::ModelRecord>();
    model->scenePtr = &fixture.scene;
    model->boneOrderTable = &order;
    model->boneTable = &bone;
    model->boneKeys = &key;
    model->boneKeyCursors = &cursor;
    model->boneTrackActive = &active;
    model->centerBone = -1;
    model->rigidTable = &rigid;
    model->boneOrderCount = model->boneCount = model->rigidCount = 1;
    model->rawVertices = vertices;
    model->indices = indices;
    model->materials = &material;
    model->indexCount = model->vertexCount = 3;
    model->materialCount = model->loadComplete = 1;
    app.ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    app.LightDirection()[2] = -1;
    app.SceneLight().Ambient = {1, 1, 1, 1};
    app.CameraDistance() = -2;
    app.CameraFov() = 30;
    app.CurrentFrame() = 71;
    app.PlaybackPhysicsMode() = 1;
    app.PlaybackTiming().physics.baseRateHz = 60;
    app.FrameStepPlayback() = 1;
    app.AviRecordFps() = 60.f;
    app.AviRecordEndFrame() = 4;
    app.PlaybackEndSeconds() = 1;
    app.state.messageSeen = 1;
    auto& clock = app.PlaybackPhysicsClock();
    clock.Reset(0);
    clock.initialPosePending = false;
    fixture.world.addRigidBody(&body);
    static unsigned steps = 0;
    steps = 0;
    const auto previousHook = DynamicsWorld::beforeStep;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++steps; };
    EnableD3D12Native(true);
    std::array<D3D12SceneView, 3> views{};
    for (unsigned i = 0; i < views.size(); ++i) {
        auto& view = views[i];
        view.id = i + 1;
        view.width = 64;
        view.height = 48;
        std::memcpy(view.world, &identity, sizeof(identity));
        std::memcpy(view.view, &identity, sizeof(identity));
        std::memcpy(view.projection, &identity, sizeof(identity));
        view.view[12] = .25f * (float(i) - 1);
        view.eye = {0.f, 0.f, -2.f, 30.f, true};
    }
    struct Observation {
        unsigned step, mask = 0;
        std::uint64_t serial = 0;
    };
    const auto inspect = [](void* context, const D3D12SceneImage& image) {
        auto& sample = *static_cast<Observation*>(context);
        if (!image.id || image.id > 3 || !image.color || !image.frameSerial) return false;
        const unsigned bit = 1u << (image.id - 1);
        if (sample.mask & bit) return false;
        if (!sample.mask) sample.serial = image.frameSerial;
        sample.mask |= bit;
        return sample.serial == image.frameSerial && sample.step == image.physicsStep &&
               steps == sample.step && std::abs(image.seconds - sample.step / 60.) < 1e-12;
    };
    float lastY = 0;
    std::uint64_t lastSerial = 0;
    for (unsigned tick : {1u, 2u}) {
        PlaybackCatchup(&app, 0);
        PhysicsFrame(&app, 0);
        const auto position = body.getWorldTransform().getOrigin();
        const auto velocity = body.getLinearVelocity();
        const auto seconds = app.PlaybackCursorSeconds();
        const auto revision = app.SceneRevision();
        float pose[16];
        std::copy_n(bone.matInit, 16, pose);
        Check(clock.visualSampleReady && clock.step == tick && steps == tick &&
              std::abs(seconds - tick / 60.) < 1e-12 && position.y() < lastY && velocity.y() < 0 &&
              std::abs(pose[13] - position.y()) < 1e-5f, "one Bullet step updates the display bone");
        lastY = position.y();
        for (int repeat = 0; repeat < 2; ++repeat) {
            Observation observed{tick};
            const bool presented = RenderD3D12SceneViews(&app, &identity._11, views.data(), views.size(),
                                                        inspect, &observed);
            if (!presented) std::printf("DX12 four-view render: %s\n", D3D12NativeStatus());
            Check(presented && WaitD3D12Native() && observed.mask == 7 && observed.serial > lastSerial,
                  "three more cameras share the primary frame and solved timestamp");
            lastSerial = observed.serial;
            Check(clock.step == tick && steps == tick && app.PlaybackCursorSeconds() == seconds &&
                  app.CurrentFrame() == 71 && app.SceneRevision() == revision &&
                  position == body.getWorldTransform().getOrigin() && velocity == body.getLinearVelocity() &&
                  std::equal(pose, pose + 16, bone.matInit), "a new draw never advances physics or the edit cursor");
        }
    }
    Check(!IsWindowVisible(app.MainWindow()), "the four-view playback host stayed hidden");
    ShutdownD3D12Native();
    DynamicsWorld::beforeStep = previousHook;
    fixture.world.removeRigidBody(&body);
    model_vertex_cache::Forget(app.ModelSlot(0));
    app.ModelSlot(0) = nullptr;
    std::printf("four views: physics steps=%u submissions=%llu failures=%d\n", steps,
                static_cast<unsigned long long>(lastSerial), failures);
    return failures ? 1 : 0;
}
#endif

void CheckLoopRestart() {
    PlaybackWorldFixture fixture;
    auto* app = fixture.app.get();
    mdl::CameraKey camera{};
    mdl::LightKey light{};
    mdl::SelfShadowKey shadow{};
    app->CameraKeys() = &camera;
    app->LightKeys() = &light;
    app->ShadowKeys() = &shadow;
    app->CurrentFrame() = 0;
    app->PlaybackLoopEnabled() = 1;
    app->state.messageSeen = 1;
    for (int mode : {2, 3}) {
        app->PlaybackPhysicsMode() = app->SavedPlaybackPhysicsMode() = mode;
        app->PlaybackCursorSeconds() = 0;
        app->PhysicsResetPending() = 0;
        app->state.gravityNoiseTimer = .33f;
        const auto before = app->PhysicsResetGeneration();
        UpdateBoneFrames(app);
        PreparePlaybackPhysics(app, 0);
        Check(app->PhysicsResetGeneration() == before && app->state.gravityNoiseTimer == .33f,
              "same-frame resume preserves live physics and wind");
        auto& clock = app->PlaybackPhysicsClock();
        clock.step = 180;
        clock.lastPresentedSeconds = 3.;
        app->PlaybackCursorSeconds() = 3.;
        playback_timing::RestartLoop(*app, 0);
        Check(app->PhysicsResetGeneration() == before + 1 && app->state.gravityNoiseTimer == 0 &&
              clock.step == 0 && !clock.initialPosePending && app->PlaybackCursorSeconds() == 0,
              "loop restart at the edit frame resets physics, time and wind exactly once");
    }
    app->CameraKeys() = nullptr;
    app->LightKeys() = nullptr;
    app->ShadowKeys() = nullptr;
}

void CheckSpringReplacement() {
    PlaybackWorldFixture fixture;
    auto& world = fixture.world;
    auto* app = fixture.app.get();
    btSphereShape shape(1);
    const auto identity = btTransform::getIdentity();
    btDefaultMotionState motionA(identity), motionB(identity);
    btRigidBody a(1, &motionA, &shape, btVector3(1, 1, 1));
    btRigidBody b(1, &motionB, &shape, btVector3(1, 1, 1));
    world.addRigidBody(&a);
    world.addRigidBody(&b);
    PlaybackSpringConstraint first(a, b, identity, identity, true), second(a, b, identity, identity, true);
    first.enableSpring(0, true);
    second.enableSpring(0, true);
    first.SetSolverParameters(.1f, 0);
    second.SetSolverParameters(.1f, 0);
    world.addConstraint(&first);
    app->PlaybackTiming().physics.erp = .31f;
    StepPlaybackPhysics(app, 0, 0.f);
    Check(first.getRotationalLimitMotor(0)->m_ERP == .31f, "initial spring receives solver settings");
    world.removeConstraint(&first);
    world.addConstraint(&second);
    StepPlaybackPhysics(app, 0, 0.f);
    Check(second.getRotationalLimitMotor(0)->m_ERP == .31f,
          "same-count constraint replacement applies unchanged solver settings");
    app->PlaybackTiming().physics.erp = .67f;
    StepPlaybackPhysics(app, 0, 0.f);
    Check(first.getRotationalLimitMotor(0)->m_ERP == .31f && second.getRotationalLimitMotor(0)->m_ERP == .67f,
          "retuning updates only attached spring constraints");
    world.removeConstraint(&second);
    world.removeRigidBody(&a);
    world.removeRigidBody(&b);
}

void CheckHullPrewarm() {
    for (bool recording : {true, false}) {
        PlaybackWorldFixture fixture;
        auto& world = fixture.world;
        auto* app = fixture.app.get();
        btSphereShape shape(1);
        btDefaultMotionState motion(btTransform::getIdentity());
        btRigidBody body(1, &motion, &shape, btVector3(1, 1, 1));
        world.addRigidBody(&body);
        std::array<mdl::PmdVertex, 8> vertices{};
        for (int i = 0; i < 8; ++i) {
            auto& vertex = vertices[i];
            for (int axis = 0; axis < 3; ++axis) vertex.position[axis] = (i & (1 << axis)) ? 1.f : -1.f;
            vertex.bone[0] = 0;
            vertex.bone[1] = -1;
            vertex.weightPercent = 100;
        }
        mdl::RigidRecord rigid{};
        rigid.body = &body;
        rigid.boneIndex = 0;
        for (int i = 0; i < 16; i += 5) rigid.invTransform[i] = 1.f;
        auto model = std::make_unique<mdl::ModelRecord>();
        model->rigidTable = &rigid;
        model->rigidCount = model->boneCount = 1;
        model->rawVertices = vertices.data();
        model->vertexCount = 8;
        app->ModelSlot(3) = reinterpret_cast<unsigned char*>(model.get());
        app->FrameStepPlayback() = recording;
        app->PlaybackPhysicsClock().initialPosePending = false;
        ExternalTimingProbe probe;
        auto api = probe.Api();
        api.capabilities |= MMS_PHYSICS_CAP_MESH_HULLS;
        MmsHandle handle = 0;
        Check(physics_solver::Register(&probe, &api, &handle) == MMS_OK &&
              physics_solver::Select(&probe, handle) == MMS_OK, "activate a mesh hull solver");
        PreparePlaybackPhysics(app, 0);
        Check(probe.created == (recording ? 0u : 1u) && probe.steps == 0,
              "only real-time playback prewarms the solver on resume");
        {
            const mdl::ModelRecord* records[] = {model.get()};
            mesh_hull_source::Scope scope(records, 1);
            world.stepSimulation(1.f / 60, 1, 1.f / 60);
        }
        Check(probe.created == 1 && probe.hulls == 1 && probe.hullPoints == 8 && probe.steps == 1,
              "recording and live playback create exactly one world with the complete hull");
        Check(physics_solver::RevokeOwner(&probe), "retire mesh hull solver");
        physics_backend::Select(physics_backend::Engine::Bullet275);
        app->ModelSlot(3) = nullptr;
        mesh_hull_source::InvalidateModel(model.get());
        world.removeRigidBody(&body);
    }
}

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

void CheckPredictiveEndpoint() {
    using namespace playback_timing;
    PhysicsClock clock;
    clock.Reset(0);
    clock.step = 1493;
    const StepForecast stop{.0013173, .0015252, .0005867};
    const auto keep = [&](StepForecast forecast, double live) {
        return DropSampleTarget(clock, forecast, 60, 1, 24.893, 24.893, live, .010) == 24.893;
    };
    Check(keep(stop, 24.903), "a predictive cutoff need not drop the next fractional endpoint");
    Check(!keep(stop, 24.899) && !keep(stop, 24.900) &&
          !keep(stop, std::nextafter(24.900, 25.0)) && !keep(stop, 24.904),
          "stay live within the same tick or after a delay longer than the display budget");
    Check(!keep({.002, .001, 0}, 24.903) && !keep({.002, .001, -.0001}, 24.903) &&
          !keep({.002, .001, .003}, 24.903),
          "deadline and step-count stops still refresh the clock");
    clock.budgetDebtSeconds = .0001;
    Check(!keep(stop, 24.903), "outstanding debt cannot defer an endpoint");

    clock.Reset(2.125);
    clock.step = 8;
    const double target = clock.origin + 9.5 / 120;
    const double next = clock.origin + 11.0 / 120;
    const auto at120 = [&](double live) {
        return DropSampleTarget(clock, stop, 120, 2, target, target, live, .020);
    };
    Check(at120(next - .001) == target && at120(next) == next && at120(next + .001) == next + .001,
          "respect a nonzero origin, multiple planned skips and an already due next step");

    clock.Reset(0);
    clock.step = 1494;
    Check(clock.Completed(60) >= 24.893 && clock.Next(60) > 24.910485,
          "one skipped step covers the original target and leaves a future endpoint");

    clock.step = 1285;
    const auto sample = ScheduledElapsedSeconds(21545, 45009694423, 45009691925, 0, 1e6 / 60);
    const StepForecast predicted{.0019693, .001748095913, .0017633};
    const auto choose = [&](double wall, double live, StepForecast forecast) {
        return DropSampleTarget(clock, forecast, 60, 8, sample, wall, live, .010);
    };
    Check(choose(21.545, 21.553, predicted) == 21.545 && choose(21.545, 21.555, predicted) == 21.545,
          "the entry wall sample is in budget even when the fractional deadline is too old");
    Check(choose(21.545, 21.552, predicted) == sample && choose(21.545, 21.555001, predicted) == 21.555001,
          "prefer the scheduled sample and never extend the wall-clock budget");
    Check(choose(21.550, 21.553, predicted) == 21.553 &&
          choose(std::nextafter(21.550, 21.0), 21.553, predicted) == 21.553 &&
          choose(21.551, 21.553, predicted) == 21.553 && choose(21.542, 21.553, predicted) == 21.553,
          "entry wall fallback must precede the skipped endpoint and advance the sample");
    Check(choose(21.545, 21.553, {.002, .002, 0}) == 21.553 &&
          choose(21.545, 21.553, {.002, .002, .003}) == 21.553,
          "entry wall fallback requires a predictive stop with budget left");
    clock.budgetDebtSeconds = .0001;
    Check(choose(21.545, 21.553, predicted) == 21.553, "debt still forces the live target");
    clock.Reset(2.125);
    clock.step = 8;
    const double wall = target + .002;
    Check(DropSampleTarget(clock, stop, 120, 2, target, wall, wall + .005, .005) == wall &&
          DropSampleTarget(clock, stop, 120, 2, target, wall, next, .011) == next,
          "scaled budget and the next tick also bound entry wall recovery");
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

    // 3. Exercise the 60 Hz budget boundary independently of timer precision.
    using playback_timing::NextBudgetDebt;
    constexpr double budget = 0.6 / 60.0;
    const double partial = NextBudgetDebt(0, 0.017, budget);
    Check(std::abs(partial - 0.007) < 1e-12 &&
          std::abs(NextBudgetDebt(partial, 0.005, budget) - 0.002) < 1e-12 &&
          NextBudgetDebt(partial, 0.002, budget) == 0.0,
          "unused physics budget pays down an isolated overrun without a negative balance");
    Check(NextBudgetDebt(partial, budget + 0.00025, budget) == partial &&
          NextBudgetDebt(partial, 1.0, budget) == playback_timing::kMaxPhysicsBudgetDebtSeconds,
          "positive timing noise is ignored and sustained debt remains capped");
    double sustained = 0;
    for (int pass = 0; pass < 3; ++pass) sustained = NextBudgetDebt(sustained, 0.014, budget);
    Check(std::abs(sustained - 0.012) < 1e-12,
          "repeated smaller overruns accumulate past a full budget");

    using playback_timing::StepForecast;
    StepForecast forecast{0.004, 0.005, 0.005};
    Check(!forecast.Stop(), "exactly enough budget admits the predicted next step");
    forecast.remaining = std::nextafter(forecast.remaining, 0.0);
    Check(forecast.Stop() && forecast.Next() == forecast.average,
          "a short last step cannot hide a slower average");
    frame_rate::audit::PlaybackWork work;
    work.RecordMiss(forecast, 1, 1.01, 1.05, 1, 3);
    Check(work.forecastDrops == 1 && work.emaOnlyDrops == 1 && work.extensionDrops == 2 && work.dropped == 3 &&
          work.stopCompleted == 1 && work.stopTarget == 1.01 && work.stopLiveTarget == 1.05,
          "advancing wall time does not inflate drops attributed to the forecast");
    forecast = {0.006, 0.004, 0.004};
    Check(forecast.Stop() && forecast.Next() == forecast.last,
          "a slow last step dominates a cheaper average");
    work.RecordMiss({0.001, 0.001, 0.009}, 2, 2.03, 2.03, 2, 2);
    work.RecordMiss({0.010, 0.004, 0}, 3, 3.01, 3.01, 1, 1);
    Check(work.dropped == 6 && work.forecastDrops == 1 && work.deadlineDrops == 1 &&
          work.limitDrops == 2 && work.extensionDrops == 2 && work.lastStop.last == 0.010 &&
          work.stopCompleted == 3, "retries accumulate misses but retain only the latest decision");

    work.RecordMiss(forecast, 4, 4.01, 4.01, 1, 1);
    Check(work.forecastDrops == 2 && work.emaOnlyDrops == 1 && work.dropped == 7,
          "a miss caused by the last step must not count again as an average-only miss");
    frame_rate::audit::PlaybackWork admitted;
    admitted.RecordExtraStep({0.003, 0.004, 0.007}, 0.003);
    admitted.RecordExtraStep({0.002, 0.003, 0.003}, 0.0);
    Check(admitted.extraSteps == 2 && !admitted.lateExtraSteps && !admitted.worstOverrun,
          "finishing an admitted step exactly on deadline is on time");
    admitted.RecordExtraStep({0.003, 0.002, 0.004}, -0.002);
    Check(admitted.extraSteps == 3 && admitted.lateExtraSteps == 1 && admitted.dropped == 0 &&
          std::abs(admitted.extraSeconds - 0.013) < 1e-12 &&
          std::abs(admitted.worstUnderestimate - 0.003) < 1e-12 &&
          std::abs(admitted.worstOverrun - 0.002) < 1e-12,
          "a late final step that covers its target records time without inventing a drop");

    const float previousLimit = app->FpsLimit();
    app->FpsLimit() = 60.f;
    debtStepCalls = 0;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++debtStepCalls; };
    const auto advance = [&](unsigned ms) {
        app->TimeNowLow() = ms;
        PlaybackCatchup(app.get(), 0);
        Check(clock.visualSampleReady && std::abs(app->PlaybackCursorSeconds() - ms * 0.001) < 1e-9,
              "budget decisions keep the presented cursor on wall time");
    };
    clock.Reset(0);
    app->PlaybackCursorSeconds() = 0;
    clock.budgetDebtSeconds = std::nextafter(budget, 0.0);
    advance(16);
    Check(debtStepCalls == 1 && clock.step == 1 && clock.samples && clock.samples->Covers(0.016),
          "even just under one budget of debt allows the next fixed step");
    clock.budgetDebtSeconds = budget;
    advance(32);
    Check(debtStepCalls == 1 && clock.step == 2 && clock.budgetDebtSeconds == 0.0 &&
          clock.samples && !clock.samples->Covers(0.032),
          "exactly one budget skips the due step and holds the previous display");
    clock.budgetDebtSeconds = sustained;
    advance(48);
    Check(debtStepCalls == 1 && clock.step == 3 && std::abs(clock.budgetDebtSeconds - 0.002) < 1e-12,
          "sustained overload repays one budget and preserves the remainder");
    advance(64);
    Check(debtStepCalls == 2 && clock.step == 4 && clock.samples && clock.samples->Covers(0.064),
          "fractional debt resumes simulation without replaying skipped steps");

    // Even with a partial balance, the current pass must stop when the
    // estimated cost of a second step exceeds the entire available budget.
    clock.Reset(0);
    app->PlaybackCursorSeconds() = 0;
    clock.budgetDebtSeconds = partial;
    clock.stepCostSeconds = 2 * budget;
    debtStepCalls = 0;
    advance(91);
    advance(95);
    Check(debtStepCalls == 1 && clock.step == 6 && clock.samples && !clock.samples->Covers(0.095),
          "predictive cutoff with fractional debt holds an uncovered sample without replay");

    // Exercise the accepted display timestamps through the real solver,
    // including a retry before the next interpolation bracket is available.
    app->PlaybackEndSeconds() = 30;
    const auto recover = [&](unsigned initialStep, unsigned heldStep, unsigned heldMs, unsigned nextMs) {
        clock.Reset(0);
        clock.initialPosePending = false;
        clock.step = initialStep;
        app->PlaybackCursorSeconds() = clock.Completed(60);
        clock.stepCostSeconds = 2 * budget;
        debtStepCalls = 0;
        advance(heldMs);
        advance(heldMs);
        Check(debtStepCalls == 1 && clock.step == heldStep && !clock.samples->Covers(heldMs * .001),
              "retry the held display without advancing the reserved future endpoint");
        advance(nextMs);
        Check(debtStepCalls == 2 && clock.step == heldStep + 1 && clock.samples->Covers(nextMs * .001),
              "the next display solves the retained endpoint and restores coverage");
    };
    recover(1492, 1494, 24893, 24910);
    recover(1284, 1293, 21545, 21559);
    recover(1243, 1248, 20792, 20816);
    app->PlaybackEndSeconds() = 2;
    DynamicsWorld::beforeStep = nullptr;
    app->FpsLimit() = previousLimit;

    // 4. PreparePlaybackPhysics pre-creates an active external solver world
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
    static unsigned prerollSteps = 0;
    prerollSteps = 0;
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld&) { ++prerollSteps; Sleep(25); };
    bool done=false;
    for (int pump=0;pump<8 && !done;++pump) {
        done=AdvanceRecordingPhysicsPreroll(app.get(),target);
        Check(clock.step == prerollSteps && clock.budgetDebtSeconds == 0.0,
              "bounded preroll advances only executed solver steps and never incurs real-time debt");
    }
    DynamicsWorld::beforeStep=nullptr;
    Check(done && prerollSteps==3 && clock.step==3 && std::abs(app->PlaybackCursorSeconds()-target)<1e-9,
          "recording preroll computes every fixed step across pumps");

    app->FrameStepPlayback() = 1;
    app->PlaybackTiming().playbackFps = 24;
    app->PlaybackTiming().followPlaybackFps = false;
    clock.Reset(0);
    app->PlaybackCursorSeconds() = 0;
    constexpr double between = 1.0 / 30.0; // 2.5 authored ticks at 24 FPS and 60 Hz
    prerollSteps = 0;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld&) { ++prerollSteps; };
    done = false;
    for (int pump = 0; pump < 8 && !done; ++pump)
        done = AdvanceRecordingPhysicsPreroll(app.get(), between);
    Check(done && clock.step == 2 && prerollSteps == 2 && clock.Completed(75) < between &&
          !clock.Due(between, 75) && app->PlaybackCursorSeconds() == between,
          "preroll finishes at a fractional start after all due whole steps");
    Check(AdvanceRecordingPhysicsPreroll(app.get(), between) && prerollSteps == 2 &&
          AdvanceRecordingPhysicsPreroll(app.get(), 3.0 / 75) && prerollSteps == 3 && clock.step == 3,
          "replaying a fractional start never advances the solver twice");

    playback_timing::FixedStepAudit detail;
    app->PhysicsResetPending() = 1;
    prerollSteps = 0;
    detail.Begin();
    playback_timing::StepWithAudit(app.get(), 0, 1.f / 75, detail, true);
    DynamicsWorld::beforeStep = nullptr;
    Check(detail.valid && detail.worldCalls == 4 && detail.worldCalls == prerollSteps &&
          detail.totals[playback_timing::FixedStepAudit::World].ticks > 0,
          "fixed timing counts the main world call and all three reset steps");
    long long nestedTicks = 0;
    unsigned long long nestedCycles = 0;
    for (const auto& stage : detail.world) {
        nestedTicks += stage.ticks;
        nestedCycles += stage.cycles;
    }
    const auto& total = detail.totals[playback_timing::FixedStepAudit::World];
    Check(nestedTicks > 0 && nestedTicks <= total.ticks && nestedCycles <= total.cycles &&
          !detail.constraints && !detail.probes && !detail.rigidExternal && !detail.hybrid,
          "empty Bullet world phases fit inside the outer time and thread cycle budget");

    using playback_timing::PlaybackWorldScope;
    playback_timing::FixedStepAudit phases;
    app->PhysicsResetPending() = 1;
    prerollSteps = 0;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld& stepping) {
        if (!PlaybackWorldScope::For(&stepping) && !PlaybackWorldScope::ForDispatcher(stepping.getDispatcher()))
            ++prerollSteps;
    };
    {
        PlaybackWorldScope outer(&world, detail);
        phases.Begin();
        playback_timing::StepWithAudit(app.get(), 0, 1.f / 75, phases, false);
        Check(PlaybackWorldScope::For(&world) == &detail && PlaybackWorldScope::ForDispatcher(&dispatcher) == &detail,
              "phase-only timing restores the caller's world and dispatcher diagnostics");
    }
    DynamicsWorld::beforeStep = nullptr;
    Check(phases.valid && phases.worldCalls == 4 && prerollSteps == phases.worldCalls &&
          phases.totals[playback_timing::FixedStepAudit::World].ticks > 0 && !phases.probes &&
          !PlaybackWorldScope::For(&world) && !PlaybackWorldScope::ForDispatcher(&dispatcher),
          "phase-only timing counts each reset step without entering the outer diagnostic scope");
    for (const auto& stage : phases.world)
        Check(!stage.ticks && !stage.cycles, "phase-only timing leaves Bullet instrumentation off");

    playback_timing::WorldDispatchLog dispatch;
    Check(!dispatch.Enabled() && !phases.scheduling, "world dispatch sampling is opt-in");
    dispatch.Enable(3, true);
    playback_timing::FixedStepAudit timed;
    timed.scheduling = &dispatch;
    app->PhysicsResetPending() = 1;
    timed.Begin();
    playback_timing::StepWithAudit(app.get(), 0, 1.f / 75, timed, false);
    dispatch.Append();
    const auto& slowest = dispatch.At(0);
    const auto& worldTime = timed.totals[playback_timing::FixedStepAudit::World];
    Check(timed.valid && timed.worldCalls == 4 && slowest.call > 0 && slowest.call <= timed.worldCalls &&
          slowest.end > slowest.begin && slowest.end - slowest.begin <= worldTime.ticks &&
          slowest.threadCycles <= worldTime.cycles && slowest.marginTicks >= 0 &&
          (!slowest.profileError || (!slowest.switches && !slowest.waitReasons)) &&
          (!slowest.processValid || slowest.processCycles >= slowest.threadCycles),
          "dispatch log brackets one actual world call including reset passes");
    dispatch.Append();
    Check(!dispatch.At(1).call && !dispatch.At(1).begin && !dispatch.At(1).end,
          "a presentation without world work must not inherit a prior sample");
    playback_timing::WorldDispatchLog lightweight;
    lightweight.Enable(1);
    playback_timing::FixedStepAudit sleeping;
    sleeping.scheduling = &lightweight;
    sleeping.Begin();
    sleeping.BeginWorld();
    Sleep(2);
    sleeping.EndWorld();
    lightweight.Append();
    const auto& delayed = lightweight.At(0);
    Check(!delayed.processValid && !delayed.processCycles && delayed.call == 1 &&
          delayed.end > delayed.begin && (delayed.profileError || delayed.switches),
          "a voluntary wait is visible when thread dispatch profiling is available");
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

void CheckFrameStepPlaybackInterpolation() {
    PlaybackWorldFixture fixture;
    auto& app = *fixture.app;
    app.PlaybackPhysicsMode() = 1;
    app.FrameStepPlayback() = 1;
    app.PlaybackTiming().physics.baseRateHz = 30;
    app.AviRecordStartFrame() = 0;
    app.AviRecordEndFrame() = 4;
    app.AviRecordFps() = 120.f;
    app.PlaybackEndSeconds() = 1;
    app.state.messageSeen = 1;

    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    mdl::BoneKey key{};
    std::uint32_t cursor = 0;
    unsigned char active = 0;
    // Root transforms consult the global parent entry even without a slot.
    mdl::BoneOrderEntry order{};
    order.linkedModel = order.linkedBone = -1;
    model->boneOrderTable = &order;
    model->boneOrderCount = 1;
    model->scenePtr = &fixture.scene;
    model->boneTable = &bone;
    model->boneCount = 1;
    model->boneKeys = &key;
    model->boneKeyCursors = &cursor;
    model->boneTrackActive = &active;
    model->centerBone = -1;
    bone.parent = bone.tailIdx = bone.slotIndex = -1;
    bone.type = mdl::BoneType::RotateMove;
    bone.hasRigidBody = 1;
    bone.rotQuat[3] = bone.rotQuat2[3] = bone.ikBackup[6] = 1.f;
    bone.matExtra[0] = bone.matExtra[5] = bone.matExtra[10] = bone.matExtra[15] = 1.f;
    app.ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    auto& clock = app.PlaybackPhysicsClock();
    clock.Reset(0);
    clock.initialPosePending = false;

    // One accepted fixed step moves the bone by four units. Each output
    // advances by one unit, even when its upper endpoint is already solved.
    static mdl::BoneRecord* dynamicBone = nullptr;
    static unsigned steps = 0;
    dynamicBone = &bone;
    steps = 0;
    const auto previousHook = DynamicsWorld::beforeStep;
    DynamicsWorld::beforeStep = [](btDiscreteDynamicsWorld& world) {
        const auto timing = static_cast<DynamicsWorld&>(world).StepTiming();
        Check(timing.stepRateHz == 30 && timing.frameBudgetSeconds == 0.f,
              "frame-step output passes the full fixed step without a real-time budget");
        Check(dynamicBone->ikBackup[0] == 4.f * steps && dynamicBone->matExtra[12] == 4.f * steps,
              "recording resumes the solver endpoint after a fractional display");
        dynamicBone->ikBackup[0] = dynamicBone->matExtra[12] = 4.f * ++steps;
        Sleep(25);
    };
    // Retry a blend and an exact endpoint, then require two new slow steps
    // in one pass after the last displayed blend.
    for (int n : {1, 2, 2, 3, 4, 4, 5, 13}) {
        app.state.recordedFrameCount = n - 1;
        PlaybackCatchup(&app, 0);
        const unsigned expectedSteps = (n + 3) / 4;
        Check(steps == expectedSteps && clock.step == expectedSteps && clock.budgetDebtSeconds == 0.0,
              "recording computes each upper endpoint once without debt or dropped steps");
        Check(clock.visualSampleReady && std::abs(app.PlaybackCursorSeconds() - n / 120.0) < 1e-9 &&
              std::abs(bone.ikBackup[0] - n) < 1e-5f && std::abs(bone.matExtra[12] - n) < 1e-5f,
              "recording presents the interpolated dynamic bone and matrix at the output timestamp");
    }
    DynamicsWorld::beforeStep = previousHook;
    dynamicBone = nullptr;
    app.ModelSlot(0) = nullptr;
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

void CheckDeferredPhysicsDisplay() {
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    app->PlaybackPhysicsMode() = 1;
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    mdl::BoneOrderEntry link{};
    model->boneTable = &bone;
    model->boneCount = 1;
    model->boneOrderCount = 1;
    model->boneOrderTable = &link;
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    bone.hasRigidBody = 1;
    bone.matExtra[5] = bone.matExtra[10] = bone.matExtra[15] = 1;
    const auto pose = [&](unsigned n) {
        bone.matExtra[0] = float(n);
        bone.matExtra[12] = bone.ikBackup[0] = float(2 * n);
        bone.ikBackup[3] = n == 1 ? 0.f : 1.f;
        bone.ikBackup[6] = n == 1 ? 1.f : 0.f;
        link = {0, n, n + 1, int(n + 2), int(n + 3)};
    };
    const auto selector = [&](unsigned n) {
        return link.windowStart == n && link.windowEnd == n + 1 &&
            link.linkedModel == int(n + 2) && link.linkedBone == int(n + 3);
    };
    playback_timing::PhysicsSamples samples;
    pose(1);
    constexpr double origin = 67108864.0, rate = 268435456.0;
    samples.Initialize(*app, origin, rate);
    pose(9);
    samples.CaptureCheckpoint(*app, origin + 1.0 / rate);
    samples.SkipTo(origin + 0.1);
    Check(samples.HoldPreviousDisplay(*app) && selector(1) &&
          samples.RestoreSimulation(*app) && selector(9) && bone.matExtra[0] == 9,
          "equal rounded timestamps still capture the solver step before a skip");

#if !MMD_ORIGINAL_PROFILE
    // Two captured predictive stops. The extra skip would put the following
    // display just before the checkpoint, leaving no interpolation bracket.
    const auto recover = [&](unsigned step, unsigned planned, double target, double wall, double live,
                             playback_timing::StepForecast stop, double following) {
        playback_timing::PhysicsClock clock;
        clock.Reset(0);
        clock.step = step;
        const auto selected = playback_timing::DropSampleTarget(clock, stop, 60, planned, target, wall, live, .010);
        Check(selected == wall && live - target > .010, "late wake selects the original tick time");
        pose(1);
        samples.Initialize(*app, clock.Completed(60) - .05, 60);
        pose(5);
        samples.CaptureCheckpoint(*app, clock.Completed(60));
        clock.step += planned;
        samples.SkipTo(clock.Completed(60));
        Check(!samples.Covers(selected) && samples.HoldPreviousDisplay(*app) && selector(1) &&
              samples.RestoreSimulation(*app) && selector(5), "a skipped tick retains separate display and solver poses");
        const double alpha = (following - clock.Completed(60)) * 60;
        pose(9);
        samples.Complete(*app, clock.Next(60));
        Check(alpha > 0 && alpha < 1 && samples.Apply(*app, following) &&
              std::abs(bone.ikBackup[0] - (10 + 8 * alpha)) < 1e-4,
              "a subsequent completed sample restores interpolation after a predictive cutoff");
    };
    recover(1285, 8, playback_timing::ScheduledElapsedSeconds(21545, 45009694423, 45009691925, 0, 1e6 / 60),
            21.545, 21.553, {.0019693, .001748095913, .0017633}, 21.559591667);
    recover(1244, 4, playback_timing::ScheduledElapsedSeconds(20792, 43451616028, 43451614628, 0, 1e6 / 60),
            20.792, 20.801, {.0034713, .00450890329, .0019342}, 20.816643);
#endif

    // Repeated skips of an exact upper display may keep sharing its solver
    // storage until the next checkpoint or completed step replaces it.
    for (const bool complete : {false, true}) {
        pose(1);
        samples.Initialize(*app, 0, 60);
        samples.SkipTo(1);
        samples.SkipTo(2);
        pose(5);
        if (complete) samples.Complete(*app, 3);
        else samples.CaptureCheckpoint(*app, 3);
        samples.SkipTo(4);
        pose(9);
        samples.CaptureCheckpoint(*app, 5);
        Check(samples.HoldPreviousDisplay(*app) && selector(1) && bone.matExtra[0] == 1 &&
              samples.RestoreSimulation(*app) && selector(9) && bone.matExtra[0] == 9,
              "retiring a skipped upper or lower endpoint preserves both poses across another checkpoint");
    }

    for (int path = 0; path < 6; ++path) {
        pose(1);
        samples.Initialize(*app, 0, 60);
        pose(5);
        samples.Complete(*app, 1);
        Check(samples.Apply(*app, .5) && selector(1), "blended display uses the lower link window");
        float matrix[16], ik[7];
        std::memcpy(matrix, bone.matExtra, sizeof(matrix));
        std::memcpy(ik, bone.ikBackup, sizeof(ik));
        if (path == 0) {
            samples.SkipTo(2);
        } else if (path == 5) {
            pose(9);
            samples.CaptureCheckpoint(*app, 3);
            samples.SkipTo(4);
            samples.SkipTo(5);
        } else {
            pose(7);
            samples.Complete(*app, 2);
            pose(9);
            if (path == 2) samples.Complete(*app, 3);
            if (path == 3) samples.Checkpoint(*app, 3);
            if (path == 4) {
                samples.CaptureCheckpoint(*app, 3);
                samples.SkipTo(4);
                Check(!samples.Covers(3) && !samples.Covers(3.5) && samples.Covers(4),
                      "skipped time cannot interpolate from a discarded checkpoint");
            }
        }
        pose(11);
        Check(samples.HoldPreviousDisplay(*app) && selector(1) &&
              std::memcmp(matrix, bone.matExtra, sizeof(matrix)) == 0 &&
              std::memcmp(ik, bone.ikBackup, sizeof(ik)) == 0,
              "deferred fallback preserves the exact stretched matrix, quaternion and link");
        Check(samples.RestoreSimulation(*app), "restore a valid solver endpoint");
        const unsigned endpoint = path == 0 ? 5 : path == 1 ? 7 : 9;
        Check(selector(endpoint) && bone.matExtra[0] == endpoint && bone.ikBackup[0] == 2 * endpoint,
              "the simulation resumes from the solver endpoint after a held display");
    }
    link.boneIndex = 1;
    Check(!samples.Matches(*app, 60) && !samples.HoldPreviousDisplay(*app) &&
          !samples.RestoreSimulation(*app) && link.boneIndex == 1,
          "a changed link target layout invalidates the cached selectors");

    pose(1);
    samples.Initialize(*app, 0, 60);
    pose(5);
    samples.Complete(*app, 1);
    Check(samples.Apply(*app, .5), "seed a blend before replacing the selector table");
    mdl::BoneOrderEntry replacement{};
    model->boneOrderTable = &replacement;
    pose(7);
    samples.Complete(*app, 2);
    pose(11);
    Check(!samples.Apply(*app, 1.5) && !samples.HoldPreviousDisplay(*app) && bone.matExtra[0] == 11,
          "a replacement table must not publish an unseen endpoint as the previous display");

    auto other = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneMorphOffsetRecord, 2> offsets{}, swapped{};
    other->boneMorphCount = 2;
    other->boneMorphTable = offsets.data();
    app->ModelSlot(1) = reinterpret_cast<unsigned char*>(other.get());
    samples.Initialize(*app, 0, 60);
    pose(13);
    other->boneMorphCount = 1;
    Check(!samples.RestoreSimulation(*app) && !samples.HoldPreviousDisplay(*app) && bone.matExtra[0] == 13,
          "a shorter bone morph table rejects the entire restore before touching the first model");
    other->boneMorphCount = 2;
    other->boneMorphTable = swapped.data();
    Check(!samples.RestoreSimulation(*app) && !samples.Apply(*app, 0) && bone.matExtra[0] == 13,
          "same-sized replacement morph storage invalidates the sample");
    app->ModelSlot(1) = nullptr;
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

    // Skipping a whole pass must not feed its interpolated display back
    // into the solver. Exercise the production branch with distinct poses.
    clock.step = 1;
    bones[0].ikBackup[0] = bones[0].matExtra[12] = 5.25f;
    clock.samples->Complete(*app, clock.Completed(60));
    Check(clock.samples->Apply(*app, 0.5 / 60) && bones[0].ikBackup[0] == 3.25f,
          "seed a fractional display before a debt-only pass");
    clock.budgetDebtSeconds = .04;
    app->TimeNowLow() = 50;
    PlaybackCatchup(app.get(), 0);
    Check(clock.step == 3 && bones[0].ikBackup[0] == 3.25f, "a debt-only pass holds the blended pose");
    const double debt = clock.budgetDebtSeconds;
    PlaybackCatchup(app.get(), 0);
    Check(clock.step == 3 && bones[0].ikBackup[0] == 3.25f && clock.budgetDebtSeconds == debt,
          "retrying the exact dropped endpoint keeps the held blend and debt");
    Check(clock.samples->RestoreSimulation(*app), "restore after an exact endpoint retry");
    Check(bones[0].ikBackup[0] == 5.25f, "debt-only rebase preserves the solver pose");
    bones[0].ikBackup[0] = bones[0].matExtra[12] = 1.25f;
    clock.Reset(0);
    clock.initialPosePending = false;
    app->PlaybackCursorSeconds() = 0;
    app->TimeNowLow() = 0;
    PlaybackCatchup(app.get(), 0);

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

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--four-view-step") {
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
        return FourViewStep();
#else
        std::puts("SKIP hardware: DX12 preview is unavailable in this profile");
        return 0;
#endif
    }
    LiveSettingsDialog();
    // The conversion to seconds and back can round up at 31 and down at 123.
    CheckRecordingStartKey(31);
    CheckRecordingStartKey(123);
    CheckBonePlaybackInterpolation();
    CheckPhysicsSampleStretch();
    CheckDeferredPhysicsDisplay();
    CheckIncompletePhysicsInterpolationHoldsPrevious();
    CheckCompletedPresentation();
#if !MMD_ORIGINAL_PROFILE
    CheckPlaybackWaitLog();
    CheckPlaybackDispatch();
    CheckGeometryDispatch();
    CheckCarrierDispatch();
    CheckPresentStatistics();
    CheckScheduledPlaybackTime();
    CheckPlaybackMessageBatch();
    CheckPlaybackMessageResumes();
    EngineSettingsDialog();
    CheckAviPhysicsStart();
    CheckLoopRestart();
    CheckSpringReplacement();
    CheckHullPrewarm();
    CheckPreviewBudget();
    CheckIdlePhysicsPreview();
    CheckRealtimePlaybackDropsSteps();
    CheckPredictiveEndpoint();
    CheckRealtimeBudgetDebtAndPrediction();
    CheckRecordingPrerollKeepsSteps();
    CheckFrameStepPlaybackKeepsSteps();
    CheckFrameStepPlaybackInterpolation();
    BridgeCaptureWindow();
    CheckCameraInterpolation();
    CheckExternalStepTiming();
    {
        playback_timing::PhysicsClock debtClock;
        const double budget = playback_timing::kPhysicsCatchUpBudgetSeconds;
        debtClock.budgetDebtSeconds = std::nextafter(budget, 0.0);
        Check(!playback_timing::ShouldSkipForDebt(debtClock, budget, false),
              "debt below budget does not skip on normal frames");
        Check(!playback_timing::ShouldSkipForDebt(debtClock, budget, true),
              "debt below budget does not skip when render is deferred");
        debtClock.budgetDebtSeconds = budget;
        Check(playback_timing::ShouldSkipForDebt(debtClock, budget, false),
              "debt at budget skips when render is not deferred");
        Check(!playback_timing::ShouldSkipForDebt(debtClock, budget, true),
              "debt at budget does not skip when render is deferred by busy GPU");
        debtClock.budgetDebtSeconds = playback_timing::kMaxPhysicsBudgetDebtSeconds;
        Check(!playback_timing::ShouldSkipForDebt(debtClock, budget, true),
              "max debt does not skip physics steps when render is deferred by busy GPU");
    }
#if MMD_ENABLE_DX12
    {
        Dx12RenderSubmitWorker worker;
        std::atomic<int> executed{0};
        std::vector<int> order;
        std::mutex orderMutex;
        for (int i = 0; i < 6; ++i) {
            const unsigned slot = static_cast<unsigned>(i % Dx12RenderSubmitWorker::kSlotCount);
            if (i >= static_cast<int>(Dx12RenderSubmitWorker::kSlotCount)) {
                worker.WaitSlot(slot);
            }
            worker.Submit(slot, [&, i] {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                {
                    std::lock_guard<std::mutex> lock(orderMutex);
                    order.push_back(i);
                }
                executed.fetch_add(1, std::memory_order_release);
            });
        }
        worker.Drain();
        Check(!worker.Pending() && executed.load() == 6 &&
              worker.SubmittedCount() == 6 && worker.CompletedCount() == 6,
              "async render submit worker executes all queued slots and drains cleanly");
        bool ordered = order.size() == 6;
        for (int i = 0; ordered && i < 6; ++i) ordered = order[i] == i;
        Check(ordered, "async render submit worker preserves FIFO submission order");

        // Exception propagation via WaitSlot and continued usability after error.
        worker.Submit(1, [] { throw std::runtime_error("injected submit failure"); });
        bool caughtSlotError = false;
        try {
            worker.WaitSlot(1);
        } catch (const std::runtime_error& err) {
            caughtSlotError = std::string(err.what()) == "injected submit failure";
        }
        Check(caughtSlotError, "async render submit worker rethrows slot error on WaitSlot");

        std::atomic<bool> recovered{false};
        worker.Submit(2, [&] { recovered.store(true, std::memory_order_release); });
        worker.Drain();
        Check(recovered.load(), "async render submit worker continues serving after slot error");

        worker.Submit(0, [] { throw std::runtime_error("injected drain failure"); });
        bool caughtDrainError = false;
        try {
            worker.Drain();
        } catch (const std::runtime_error& err) {
            caughtDrainError = std::string(err.what()) == "injected drain failure";
        }
        Check(caughtDrainError, "async render submit worker rethrows error on Drain");
        worker.Stop();
        worker.Stop();
        Check(!worker.Pending(), "async render submit worker Stop is idempotent");
    }
#endif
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
