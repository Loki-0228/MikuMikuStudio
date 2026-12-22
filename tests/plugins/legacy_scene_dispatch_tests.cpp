#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/model.hpp"
#include "../../src/window/timeline_rows.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "legacy_file_callbacks.hpp"
#include "legacy_dispatch_audit.hpp"
#include "../../src/app/playback_physics_samples.hpp"
#include "legacy_native_client.hpp"
#include "legacy_scene_listener_probe.hpp"
#include "scene_store.hpp"
#include "mikumikustudio/background_save.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include <fcntl.h>
#include <share.h>
#include "mikumikustudio/autosave.hpp"
#include <filesystem>
#include <fstream>
#include "native_history_commands.hpp"
#include "native_global_key_delete.hpp"
#include "native_display_keys.hpp"
#include "native_bone_registration.hpp"
#include "native_morph_keys.hpp"
#include "native_model_keys.hpp"
#include "native_signed_key_delete.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include <MinHook.h>
#include <array>
#include <chrono>
#include <condition_variable>
#include <future>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <d3dx9.h>
#include <thread>
#include <string>
#include <vector>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

namespace mikumikustudio {
void CmdFileMenu(MMDApp*, HWND, std::uint16_t, std::uint16_t);
void CmdControl500(MMDApp*, HWND, std::uint16_t, std::uint16_t);
}
using namespace mikumikustudio;
using namespace mikumikustudio::plugins;
namespace {
constexpr UINT probe = WM_APP + 0x511, command = WM_APP + 0x512;
constexpr UINT installEffect = WM_APP + 0x513;
int originalDescriptions = 0;
HRESULT WINAPI OriginalDescription(ID3DXEffect*, D3DXEFFECT_DESC* description) {
    ++originalDescriptions;
    if (description) description->Techniques = 9;
    return S_OK;
}
void* const effectTable[] = {nullptr, nullptr, nullptr, reinterpret_cast<void*>(OriginalDescription)};
struct Effect {
    void* const* table = effectTable;
    ID3DXEffect* Get() { return reinterpret_cast<ID3DXEffect*>(this); }
};
void DrainEffectRetirement(HWND window) {
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}
std::array<int, 67> events{};
unsigned projectBytes = 0;
std::vector<const void*> registrations, writers;
MMDApp* live = nullptr;
int errors = 0;
bool nestedStayedPrivate = false, stoppedFrameAlive = false;
bool stopInTitle = false;
bool probeUiRefresh = false;
bool routeTimelineMessages = false;
struct WorkerTrackGate {
    std::promise<void> entered, resume;
    bool resumed = false;
};
struct WorkerTimeline {
    WorkerTrackGate* tracks = nullptr;
    int firstFrame{}, listScroll{}, anchor[2]{}, oldHit{}, previewHit{};
    int accessorySlot{}, accessoryCount{}, accessoryHit{}, accessoryCursor{}, accessoryActive{};
    bool rowMark{};
    std::array<unsigned char, 4> globalRows{};
    int foldedBone{}, formerBone{}, expandedMorph{}, repeatedBone{};
    int morphOneLink{}, morphTwoLink{};
    bool registeredMorph{};
    bool displayLabel{}, memberMarked{};
    int focusedBone{}, mark0{}, mark1{}, edit0{}, edit1{}, displayMark{}, panelTarget{};
    int physicsMode{};
    float backupX{}, backupW{};
    bool lightSelected = false, marquee = false;
    bool dragging{};
};
thread_local WorkerTimeline* recordingTimeline = nullptr;
struct WorkerSelection {
    std::mutex mutex;
    std::condition_variable wake;
    bool entered = false, published = false, resumed = false;
    unsigned before = 0, after = 0;
    void Observe(const MMDAppState& root) {
        const auto read = [&] {
            const auto* light = static_cast<const mdl::LightKey*>(root.lightKeyTrack);
            if (!light || root.rowHitBand1[0] != 0 || root.rowHitBand1[4] != 1) return 0u;
            return 4u | (light[0].selected ? 1u : 0u) | (light[1].selected ? 2u : 0u);
        };
        std::unique_lock lock(mutex);
        before = read();
        entered = true;
        wake.notify_one();
        resumed = wake.wait_for(lock, std::chrono::seconds(10), [&] { return published; });
        after = read();
    }
};
thread_local WorkerSelection* recordingSelection = nullptr;
ID3DXEffect* refreshEffect = nullptr;
int refreshMessages = 0;
HDROP currentDrop = nullptr;
std::string dropTrace;
std::vector<std::wstring> dropPaths;
std::string dropQueries;
UINT nextDropPath = 0;
thread_local bool insideDropQuery = false;
decltype(&DragQueryFileA) queryCount = nullptr;
decltype(&DragQueryFileW) queryPath = nullptr;
decltype(&DragFinish) finishDrop = nullptr;

// The observer reads the same HDROP before handoff. Only record calls made
// by the host after H, excluding any nested A/W conversion inside the shell.
bool HostDropQuery(HDROP drop) {
    return !insideDropQuery && drop && drop == currentDrop && dropTrace.find('H') != std::string::npos;
}
UINT WINAPI ObserveDropCount(HDROP drop, UINT index, LPSTR file, UINT capacity) {
    if (!HostDropQuery(drop)) return queryCount(drop, index, file, capacity);
    insideDropQuery = true;
    const UINT count = queryCount(drop, index, file, capacity);
    insideDropQuery = false;
    dropQueries += index == UINT(-1) && !file && !capacity && count == dropPaths.size() ? 'A' : '!';
    return count;
}
UINT WINAPI ObserveDropPath(HDROP drop, UINT index, LPWSTR file, UINT capacity) {
    if (!HostDropQuery(drop)) return queryPath(drop, index, file, capacity);
    insideDropQuery = true;
    const UINT length = queryPath(drop, index, file, capacity);
    insideDropQuery = false;
    bool valid = index == nextDropPath++ && index < dropPaths.size() && file && capacity == 257;
    if (valid) {
        const auto& expected = dropPaths[index];
        valid = expected.size() >= 256 ? length >= 256
            : length == expected.size() && std::wmemcmp(file, expected.c_str(), length + 1) == 0;
    }
    dropQueries += valid ? 'W' : '!';
    return length;
}
void WINAPI ObserveDropFinish(HDROP drop) {
    if (drop == currentDrop) {
        if (dropTrace.find('F') != std::string::npos) {
            dropTrace += '!'; // Record duplicate ownership without freeing twice.
            return;
        }
        dropTrace += 'F';
    }
    finishDrop(drop);
}
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (currentDrop && message == WM_DROPFILES && window == live->MainWindow()) {
        dropTrace += reinterpret_cast<HDROP>(wp) == currentDrop ? 'H' : '!';
        return MainWndProc(window, message, wp, lp);
    }
    if (routeTimelineMessages && live && window == live->MainWindow() &&
        (message == WM_CANCELMODE || message == WM_CAPTURECHANGED || message == WM_KEYDOWN || message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP))
        return MainWndProc(window, message, wp, lp);
    if (message == WM_ENABLE && wp && probeUiRefresh && GetParent(window)) {
        ++refreshMessages;
        if (refreshEffect) { D3DXEFFECT_DESC description{}; refreshEffect->GetDesc(&description); }
        else SendMessageW(GetParent(window), probe, 1, 0);
    }
    return DefWindowProcW(window, message, wp, lp);
}
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int WINAPI Message(HWND, LPCWSTR text, LPCWSTR, UINT flags) {
    if (currentDrop && (flags & MB_ICONERROR) && text &&
        !std::wcscmp(text, L"The file path is too long. Move the file to a shorter path and try again.")) {
        dropQueries += 'L';
        return IDOK;
    }
    ++errors;
    std::wcerr << (text ? text : L"") << '\n';
    return IDOK;
}
WPARAM MakeDrop(std::vector<std::wstring> paths) {
    dropPaths = std::move(paths);
    dropTrace.clear();
    dropQueries.clear();
    nextDropPath = 0;
    size_t chars = 1; // Double NUL at the end of the file list.
    for (const auto& path : dropPaths) chars += path.size() + 1;
    auto memory = GlobalAlloc(GHND, sizeof(DROPFILES) + chars * sizeof(wchar_t));
    Check(memory != nullptr, "allocate drop files");
    auto files = static_cast<DROPFILES*>(GlobalLock(memory));
    if (!files) GlobalFree(memory);
    Check(files != nullptr, "lock drop files");
    files->pFiles = sizeof(DROPFILES);
    files->fWide = TRUE;
    auto* out = reinterpret_cast<wchar_t*>(files + 1);
    for (const auto& path : dropPaths) {
        std::wmemcpy(out, path.c_str(), path.size() + 1);
        out += path.size() + 1;
    }
    GlobalUnlock(memory);
    currentDrop = reinterpret_cast<HDROP>(memory);
    return reinterpret_cast<WPARAM>(currentDrop);
}
struct Device : mme_re::mmhack::test::DeviceProbeBase {
    D3DLIGHT9 lastLight{};
    unsigned lightCalls = 0;
    HRESULT STDMETHODCALLTYPE BeginScene() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9* light) override {
        if (index || !light) return D3DERR_INVALIDCALL;
        ++lightCalls; lastLight = *light; return S_OK;
    }
};
struct Environment {
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    mdl::AccessoryRecord workerItems[2]{};
    std::unique_ptr<D3DRenderer> renderer = std::make_unique<D3DRenderer>();
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::MorphRecord morphs[3]{};
    unsigned char dirty[2]{}, selected[2]{};
    mdl::IkChain displayIk{};
    mdl::BoneOrderEntry displayParent{};
    unsigned char displayFlags[2]{1,0};
    mdl::BoneReference displayParents[2]{{-1,0},{1,0}};
    std::unique_ptr<mdl::ModelRecord> displayTarget;
    mdl::BoneRecord targetBones[2]{};
    unsigned char targetSelection[2]{};
    Device device;
    HWND window = nullptr;
    StorageStore storage;
    SharedHistory history{storage};
    std::optional<NativePoseTestBinding> binding;
    explicit Environment(bool ordinaryPose) {
        if (!ordinaryPose) binding.emplace(*app, history);
        std::memset(&app->state, 0, sizeof(app->state));
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW cls{}; cls.hInstance = instance; cls.lpfnWndProc = Window; cls.lpszClassName = L"MMSLegacySceneDispatchTest";
        Check(RegisterClassW(&cls) != 0, "register hidden scene host class");
        window = CreateWindowW(cls.lpszClassName, L"scene dispatch fixture", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
        Check(window != nullptr, "hidden scene host window");
        app->MainWindow() = window; app->Renderer() = renderer.get(); renderer->device = &device;
        app->CameraMode() = 1; app->CameraParentModel() = -1; app->CameraPositionX() = 1; app->CameraDistance() = -20;
        app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
        app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
        app->SceneLight() = {}; app->SceneLight().Type = D3DLIGHT_DIRECTIONAL;
        app->LightDirection()[0] = -.5f; app->LightDirection()[1] = -1.f; app->LightDirection()[2] = .5f;
        for (unsigned i = 0; i < 3; ++i) app->LightColor()[i] = .602f;
        app->ApplyTimelineLightState();
        model->boneCount = 2; model->boneTable = bones; model->boneKeys = mdl::BoneKeyPoolCreate(4);
        model->bonePhysicsState = dirty; model->boneSelection = selected;
        model->morphs = morphs; model->morphCount = 3;
        model->morphKeys = mdl::MorphKeyPoolCreate(ordinaryPose ? 5 : 4);
        for (auto& morph : morphs) { morph.type = 1; morph.panel = mdl::MorphPanel::mouth; }
        for (auto& bone : bones) { bone.parent = -1; bone.tailBone = -1; bone.rotQuat[3] = 1; }
        app->ModelSlot(1) = reinterpret_cast<unsigned char*>(model.get());
        if (ordinaryPose) {
            app->CameraMode() = 0;
            app->SelectedModelSlot() = 1;
            model->loadComplete = 1;
            for (unsigned i = 0; i < model->boneCount; ++i) {
                bones[i].type = mdl::BoneType::RotateMove;
                bones[i].slotIndex = -1;
                model->boneKeys[i].rotation[3] = 1;
            }
            bones[0].trans[0] = model->boneKeys[0].position[0] = -.25f;
            model->boneKeys[0].interpolation[0] = 37;
        }
        Check(MH_Initialize() == MH_OK && MH_CreateHook(reinterpret_cast<void*>(&MessageBoxW),
            reinterpret_cast<void*>(&Message), nullptr) == MH_OK && MH_EnableHook(reinterpret_cast<void*>(&MessageBoxW)) == MH_OK,
            "capture unexpected startup dialogs");
        live = app.get();
        // This fixture supplies synthetic scene storage, but its Facade uses
        // the same native service client lifecycle as the ordinary host.
        app->WindowLayoutReady() = 1;
        plugins::Initialize(app.get());
        Check(plugins::NativeHistory(app.get()) != nullptr, "initialize native services for the legacy fixture");
    }
    ~Environment() {
        legacy_mmd_plugin::Stop(); plugins::Shutdown(); live = nullptr; history.Reset();
        for (int slot : {2, 254}) if (app->AccessorySlot(slot) == &workerItems[slot == 254]) {
            ForgetSceneObject(app->AccessorySlot(slot));
            app->AccessorySlot(slot) = nullptr;
            mdl::KeyPoolDestroy(app->AccessoryKeys(slot));
            app->AccessoryKeys(slot) = nullptr;
        }
        if (displayTarget) {
            app->ModelSlot(3) = nullptr;
            ForgetSceneObject(displayTarget.get());
            mdl::BoneKeyPoolDestroy(displayTarget->boneKeys);
        }
        app->ModelSlot(1) = nullptr; ForgetSceneObject(model.get()); mdl::BoneKeyPoolDestroy(model->boneKeys);
        mdl::MorphKeyPoolDestroy(model->morphKeys);mdl::KeyPoolDestroy(model->displayKeys);
        mdl::KeyPoolDestroy(app->LightKeys()); app->LightKeys() = nullptr;
        mdl::KeyPoolDestroy(app->CameraKeys()); app->CameraKeys() = nullptr;
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        if (window) DestroyWindow(window);
        MH_DisableHook(reinterpret_cast<void*>(&MessageBoxW)); MH_RemoveHook(reinterpret_cast<void*>(&MessageBoxW)); MH_Uninitialize();
    }
};
constexpr unsigned poseSteps = 5, bonePoolSteps = 6, morphPoolSteps = 6, morphPoseSteps = 4;
constexpr unsigned morphSteps = morphPoolSteps + morphPoseSteps;
constexpr unsigned growthSteps = 2, displaySteps = 5, growthAndDisplaySteps = growthSteps + displaySteps;
constexpr unsigned morphAndGrowthSteps = morphSteps + growthAndDisplaySteps;
float ReadOrdinaryPose(HWND window, WPARAM index) {
    constexpr UINT boneProbe = WM_APP + 0x519;
    const auto bits = static_cast<uint32_t>(SendMessageW(window, boneProbe, index, 0));
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
#include "legacy_ordinary_display_checks.inc"
void CheckOrdinaryPoolGrowth(Environment& f, bool loaded) {
    constexpr UINT growthProbe = WM_APP + 0x521, growthCommand = 0x8680;
    constexpr unsigned slot = 16, priorSteps = poseSteps + bonePoolSteps + morphSteps;
    auto& model = *f.model;
    auto& history = *plugins::NativeHistory(f.app.get());
    const auto boneId = mdl::BoneKeyPoolIdentity(model.boneKeys);
    const auto morphId = mdl::MorphKeyPoolIdentity(model.morphKeys);
    const auto before = f.app->SceneRevision();
    if (loaded) {
        Check(mdl::BoneKeyCapacity(model) == 4 && mdl::MorphKeyCapacity(model.morphKeys) == 5 &&
              SendMessageW(f.window, growthProbe, 0, 0) == 0x731, "save private pool addresses before growth");
        {
            std::unique_ptr<mdl::MorphKeyPoolGrowth> growth;
            Check(mdl::MorphKeyPoolGrowth::Prepare(model, slot + 1, growth) && growth->Grows() &&
                  growth->Publish() && growth->Accept(), "grow the same model's expression pool");
        }
        {
            std::unique_ptr<mdl::BoneKeyPoolGrowth> growth;
            Check(mdl::BoneKeyPoolGrowth::Prepare(model, slot + 1, growth) && growth->Grows() &&
                  growth->Publish() && growth->Accept(), "grow the same model's bone pool");
        }
    }
    const auto verify = [&](unsigned step, unsigned total) {
        Check(boneId && morphId && mdl::BoneKeyPoolIdentity(model.boneKeys) == boneId &&
              mdl::MorphKeyPoolIdentity(model.morphKeys) == morphId &&
              mdl::BoneKeyCapacity(model) > slot && mdl::MorphKeyCapacity(model.morphKeys) > slot,
              "grown pools lost identity or capacity");
        const bool morph = step >= 1, bone = step >= 2;
        const auto* b = model.boneKeys;
        const auto* m = model.morphKeys;
        Check(history.UndoCount() == priorSteps + step && history.RedoCount() == total - step &&
              model.maxFrame == (bone ? 31 : 24) && f.app->state.lastRegisteredFrame == model.maxFrame &&
              model.searchCursor == 4 && !mdl::BoneKeyVisitMapOf(model).bytes[slot],
              "grown pool history, extent, cursor or scratch map mismatch");
        Check(!f.dirty[0] && !f.dirty[1] && f.bones[0].trans[0] == 5.25f && b[0].position[0] == 5.25f &&
              b[0].interpolation[0] == 37 && b[1].next == 3 && b[3].previous == 1 && b[3].next == 2 &&
              b[3].frame == 18 && b[3].position[0] == 2.f && b[2].previous == 3 && b[2].frame == 24 &&
              b[2].position[0] == 4.5f && f.morphs[1].value == -.5f && m[1].value == .375f &&
              m[1].next == 4 && m[4].previous == 1 && m[4].frame == 12 && m[4].value == 1.375f &&
              m[2].next == 3 && m[3].previous == 2 && m[3].frame == 23 && m[3].value == -.5f,
              "pool growth changed old tracks, pose or unregistered weight");
        Check(m[4].next == (morph ? slot : 0) && m[slot].previous == (morph ? 4 : 0) && !m[slot].next &&
              m[slot].frame == (morph ? 17 : 0) && m[slot].value == (morph ? .75f : 0.f) &&
              b[2].next == (bone ? slot : 0) && b[slot].previous == (bone ? 2 : 0) && !b[slot].next &&
              b[slot].frame == (bone ? 31 : 0) && b[slot].position[0] == (bone ? 6.5f : 0.f) &&
              b[slot].rotation[3] == (bone ? 1.f : 0.f), "grown key slot or its predecessor mismatch");
        if (loaded)
            Check(SendMessageW(f.window, growthProbe, step + 1, 0) == 0x731 &&
                  ReadOrdinaryPose(f.window, 0) == 5.25f && ReadOrdinaryPose(f.window, 6) == -.5f,
                  "fresh getter lost grown slots, occupancy or unregistered values");
    };
    verify(0, loaded ? 0 : growthAndDisplaySteps);
    Check(f.app->SceneRevision() == before, "capacity growth or readback changed the scene revision");
    for (unsigned step = 1; step <= growthSteps; ++step) {
        if (loaded)
            Check(SendMessageW(f.window, WM_COMMAND, growthCommand + step - 1, 0) == 0x731,
                  "ordinary edit in a newly available slot");
        else
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "redo grown pool command after unload");
        verify(step, loaded ? step : growthAndDisplaySteps);
    }
    CheckOrdinaryDisplayPool(f, loaded);
    for (unsigned step = growthSteps; step; --step) {
        Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "undo grown pool command");
        verify(step - 1, growthAndDisplaySteps);
        if (loaded && step == growthSteps) {
            const auto revision = f.app->SceneRevision();
            for (UINT id : {growthCommand + 2, growthCommand + 3}) {
                Check(SendMessageW(f.window, WM_COMMAND, id, 0) == 0x731, "invalid or empty grown pool command");
                verify(step - 1, growthAndDisplaySteps);
                Check(f.app->SceneRevision() == revision, "rejected or empty grown pool edit changed revision");
            }
        }
    }
}
void CheckOrdinaryMorphPool(Environment& f, bool loaded) {
    constexpr UINT morphPoolProbe = WM_APP + 0x520, morphPoolCommand = 0x8650;
    constexpr UINT boneProbe = WM_APP + 0x519, morphPoseCommand = 0x8670;
    struct Mixed {
        float registered, local, otherTail, x;
        unsigned char edited;
    };
    constexpr Mixed stages[] = {
        { .125f, -.75f, .875f, 3.75f, 1},
        { .625f, .625f, .875f, 3.75f, 1}, // Match the registered value.
        { -.25f, 1.25f, .875f, 3.75f, 1}, // Explicit local target overrides resampling.
        { -.25f, .125f,  -.5f, 3.75f, 1}, // Current weight and a different track.
        { .375f,  -.5f,  -.5f, 5.25f, 0}, // Also synchronize the keyed pose and edit flag.
    };
    static_assert(ARRAYSIZE(stages) == morphPoseSteps + 1);
    auto& history = *plugins::NativeHistory(f.app.get());
    const auto verify = [&](unsigned step, unsigned total) {
        if (history.UndoCount() != poseSteps + bonePoolSteps + step || history.RedoCount() != total - step)
            std::cerr << "Expression key step " << step << "/" << total << " loaded=" << loaded
                      << " undo=" << history.UndoCount() << " redo=" << history.RedoCount()
                      << " errors=" << errors << " revision=" << f.app->SceneRevision() << '\n';
        Check(history.UndoCount() == poseSteps + bonePoolSteps + step && history.RedoCount() == total - step,
              "each expression key command must occupy exactly one history entry");
        const auto& state = stages[step > morphPoolSteps ? step - morphPoolSteps : 0];
        const auto& bone = f.model->boneKeys[0];
        Check(!f.app->CurrentFrame() && f.model->maxFrame == 24 && f.app->state.lastRegisteredFrame == 24 &&
              f.bones[0].trans[0] == state.x && bone.position[0] == state.x &&
              !bone.frame && !bone.next && bone.interpolation[0] == 37 &&
              f.dirty[0] == state.edited && !f.dirty[1] && f.morphs[0].value == 0 &&
              f.morphs[1].value == state.local && f.morphs[2].value == 0,
              "expression edit disagrees with the expected pose, edit flags, local weights or project extent");
        if (loaded && step >= morphPoolSteps) {
            Check(ReadOrdinaryPose(f.window, 0) == state.x && ReadOrdinaryPose(f.window, 1) == state.x &&
                  ReadOrdinaryPose(f.window, 6) == state.local &&
                  SendMessageW(f.window, boneProbe, 8, 0) == (0x10000 | state.edited),
                  "fresh callback lost mixed pose, key, edit flags or unregistered weight");
        }
        std::array<mdl::MorphKey,5> expected{};
        expected[1].value = state.registered;
        if (step) {
            const bool crossed = step >= 4;
            expected[1].next = crossed ? 4 : 3;
            expected[4] = {12, crossed ? 1u : 3u, step == 4 ? 3u : 0u, step == 1 ? .625f : 1.375f, 0};
            if (step <= 4)
                expected[3] = {crossed ? 17u : 7u, crossed ? 4u : 1u, crossed ? 0u : 4u,
                               step == 1 ? .25f : -1.25f, uint8_t(step >= 3)};
            if (step >= morphPoolSteps) {
                expected[2].next = 3;
                expected[3] = {23, 2, 0, state.otherTail, 0};
            }
        }
        for (unsigned i = 0; i < expected.size(); ++i) {
            const auto& row = expected[i];
            const auto& live = f.model->morphKeys[i];
            Check(live.frame == row.frame && live.previous == row.previous && live.next == row.next &&
                  live.value == row.value && live.allocated == row.allocated &&
                  !live.reserved[0] && !live.reserved[1] && !live.reserved[2],
                  "ordinary expression key slot, links, selection or weight mismatch");
            if (!loaded) continue;
            const auto sample = uint64_t(SendMessageW(f.window, morphPoolProbe, i, 0));
            uint32_t bits;
            std::memcpy(&bits, &row.value, sizeof(bits));
            Check(uint32_t(sample) == bits && uint8_t(sample >> 32) == row.frame &&
                  uint8_t(sample >> 40) == row.previous && uint8_t(sample >> 48) == row.next &&
                  uint8_t(sample >> 56) == row.allocated, "fresh legacy morph_keyframe disagrees with history");
        }
    };
    verify(0, loaded ? 0 : morphAndGrowthSteps);
    for (unsigned step = 1; step <= morphSteps; ++step) {
        if (loaded) {
            const UINT command = step <= morphPoolSteps ? morphPoolCommand + step - 1
                                                        : morphPoseCommand + step - morphPoolSteps - 1;
            Check(SendMessageW(f.window, WM_COMMAND, command, 0) == 0x731,
                  "ordinary expression pool or mixed pose menu command");
        } else
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "redo expression key after plugin unload");
        verify(step, loaded ? step : morphAndGrowthSteps);
        if (step == 3)
            Check(!history.LastPublicationRequiresPhysicsReset(), "expression selection alone reset physics");
    }
    CheckOrdinaryPoolGrowth(f, loaded);
    for (unsigned step = morphSteps; step > 0; --step) {
        Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "undo expression key command");
        verify(step - 1, morphAndGrowthSteps);
        if (step == 3)
            Check(!history.LastPublicationRequiresPhysicsReset(), "undo expression selection reset physics");
        if (loaded && step == morphSteps) {
            const auto revision = f.app->SceneRevision();
            for (UINT action = 4; action <= 8; ++action) {
                Check(SendMessageW(f.window, WM_COMMAND, morphPoseCommand + action, 0) == (action == 8 ? 0 : 0x731),
                      "invalid or unhandled mixed expression and pose callback");
                verify(step - 1, morphAndGrowthSteps);
                Check(f.app->SceneRevision() == revision, "rejected mixed edit advanced scene revision");
            }
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "mixed rejection lost the original redo");
            verify(step, morphAndGrowthSteps);
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "undo replayed mixed expression and pose");
            verify(step - 1, morphAndGrowthSteps);
        }
        if (loaded && step == morphPoolSteps) {
            const auto revision = f.app->SceneRevision();
            for (UINT action = 6; action <= 16; ++action) {
                Check(SendMessageW(f.window, WM_COMMAND, morphPoolCommand + action, 0) == (action == 13 ? 0 : 0x731),
                      "invalid or unhandled expression key callback");
                verify(step - 1, morphAndGrowthSteps);
                Check(f.app->SceneRevision() == revision, "rejected expression key advanced scene revision");
            }
        }
    }
}
void CheckOrdinaryBonePool(Environment& f, bool loaded) {
    constexpr UINT boneProbe = WM_APP + 0x519, bonePoolCommand = 0x8640;
    // Slot 2 crosses slot 3, is deleted while selected, then reused with fresh data.
    struct Stage {
        unsigned frame, maximum;
        float x;
        bool edited, selected;
    };
    constexpr Stage states[] = {
        {0,   0,   0.f, false, false},
        {9,  18,   1.f, false, false}, // insert slots 2 and 3
        {9,  18, 3.25f, true,  false}, // edit payload
        {9,  18, 3.25f, true,  true},  // select only
        {21, 21, 3.25f, true,  true},  // move past frame 18
        {0,  21,   0.f, false, false}, // free slot 2
        {24, 24,  4.5f, false, false}, // reuse it
    };
    static_assert(ARRAYSIZE(states) == bonePoolSteps + 1);
    auto& history = *plugins::NativeHistory(f.app.get());
    const auto verify = [&](unsigned step, unsigned total) {
        const auto [frame, maximum, x, edited, selected] = states[step];
        const bool beforeSecond = frame == 9;
        const bool afterSecond = frame > 18;
        const auto* pool = f.model->boneKeys;
        const auto& first = pool[2];
        const auto& second = pool[3];
        Check(history.UndoCount() == poseSteps + step && history.RedoCount() == total - step &&
              f.model->maxFrame == maximum && f.app->state.lastRegisteredFrame == maximum &&
              f.model->searchCursor == (frame ? 4 : 2),
              "bone pool edit did not publish the expected journal, maximum and allocation cursor");
        Check(!f.model->keyVisitMap[2] && !f.model->keyVisitMap[3],
              "legacy slot occupancy must not overwrite the native scratch map");
        Check(!pool[0].next && pool[0].position[0] == 3.75f && f.morphs[1].value == -.75f &&
              f.dirty[0] == 1 && !f.dirty[1] &&
              pool[1].next == (step ? (beforeSecond ? 2 : 3) : 0) &&
              second.frame == (step ? 18 : 0) && second.position[0] == (step ? 2.f : 0.f) &&
              second.previous == (step ? (beforeSecond ? 2 : 1) : 0) &&
              second.next == (afterSecond ? 2 : 0) && !second.allocated,
              "bone pool links, adjacent key or unrelated pose and morph changed");
        Check(first.frame == frame && first.previous == (frame ? (afterSecond ? 3 : 1) : 0) &&
              first.next == (beforeSecond ? 3 : 0) && first.allocated == uint8_t(selected) &&
              first.physicsDisabled == uint8_t(edited) && first.interpolation[11] == (edited ? 96 : 0) &&
              first.position[0] == x &&
              first.rotation[1] == (edited ? .6f : 0.f) && first.rotation[3] == (edited ? .8f : frame ? 1.f : 0.f),
              "bone pool payload, selected mark or slot reuse mismatch");
        if (loaded) {
            const auto observed = SendMessageW(f.window, boneProbe, 7, 0);
            const auto expected = (frame != 0) | ((step != 0) << 1) | (selected << 2) | (edited << 3) |
                (frame << 8) | (second.frame << 16);
            Check(observed == expected, "fresh ordinary getter lost occupancy, frames, selection or physics");
        }
    };
    constexpr unsigned poolSteps = bonePoolSteps + morphAndGrowthSteps;
    verify(0, loaded ? 0 : poolSteps);
    for (unsigned step = 1; step <= bonePoolSteps; ++step) {
        if (loaded)
            Check(SendMessageW(f.window, WM_COMMAND, bonePoolCommand + step - 1, 0) == 0x731,
                  "ordinary bone pool menu command");
        else
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "redo ordinary bone pool edit after unload");
        verify(step, loaded ? step : poolSteps);
        if (step == 3)
            Check(!history.LastPublicationRequiresPhysicsReset(), "key selection alone must not reset physics");
    }
    CheckOrdinaryMorphPool(f, loaded);
    for (unsigned step = bonePoolSteps; step > 0; --step) {
        Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "undo ordinary bone pool edit");
        verify(step - 1, poolSteps);
        if (step == 3)
            Check(!history.LastPublicationRequiresPhysicsReset(), "undo key selection reset physics");
        if (loaded && step == bonePoolSteps) {
            const auto revision = f.app->SceneRevision();
            for (UINT conflict : {bonePoolCommand + 6, bonePoolCommand + 7}) {
                Check(SendMessageW(f.window, WM_COMMAND, conflict, 0) == 0x731, "conflicting occupancy callback");
                verify(step - 1, poolSteps);
                Check(f.app->SceneRevision() == revision, "conflicting occupancy changed revision or lost redo");
            }
        }
    }
}
void CheckOrdinaryPose(Environment& f) {
    constexpr UINT boneProbe = WM_APP + 0x519, boneCommand = 0x8623;
    constexpr UINT mixedPoseCommand = 0x8630, boneEditCommand = 0x8634;
    auto* const history = plugins::NativeHistory(f.app.get());
    Check(history && !BoundNativePoseHistory(f.app.get()) && !errors && GetModuleHandleW(L"candidate.dll"),
          "ordinary plugin must use the native host journal without a test binding");
    const auto read = [&](WPARAM index) { return ReadOrdinaryPose(f.window, index); };
    struct Stage {
        float x, y, w, weight;
        unsigned char edited;
    };
    constexpr Stage states[] = {
        {-.25f,  0.f,  1.f, .375f, 0},
        {1.25f,  .6f,  .8f, .375f, 0},
        { 2.5f, -.6f,  .8f, 1.25f, 0},
        { 2.5f, -.6f,  .8f, 1.25f, 1}, // set the edit byte alone
        { 2.5f, -.6f,  .8f, 1.25f, 0}, // clear the edit byte alone
        {3.75f, -.6f,  .8f, -.75f, 1}, // same bone, existing key, edit byte and morph
    };
    static_assert(ARRAYSIZE(states) == poseSteps + 1);
    const auto verify = [&](unsigned step, unsigned total, bool loaded, const char* stage) {
        const auto [x, y, w, weight, edited] = states[step];
        const auto& pose = f.bones[0];
        const auto& key = f.model->boneKeys[0];
        Check(pose.trans[0] == x && pose.trans[1] == 0 && pose.trans[2] == 0 &&
              pose.rotQuat[0] == 0 && pose.rotQuat[1] == y && pose.rotQuat[2] == 0 && pose.rotQuat[3] == w &&
              key.position[0] == x && key.rotation[1] == y && key.rotation[3] == w &&
              !key.frame && !key.next && key.interpolation[0] == 37 && !key.allocated &&
              f.dirty[0] == edited && !f.dirty[1] && !f.selected[0] && !f.selected[1] &&
              f.morphs[1].value == weight && f.model->morphKeys[1].value == .125f &&
              f.morphs[0].value == 0 && f.morphs[2].value == 0 &&
              history->UndoCount() == step && history->RedoCount() == total - step,
              stage);
        if (loaded) {
            Check(SendMessageW(f.window, boneProbe, 4, 0) == 0x731 &&
                  read(0) == x && read(1) == x && read(2) == y && read(3) == y &&
                  read(5) == 37 && read(6) == weight &&
                  SendMessageW(f.window, boneProbe, 8, 0) == (0x10000 | edited), stage);
        }
    };
    verify(0, 0, true, "ordinary getter did not expose the seeded pose, frame-zero key and morph");
    Check(SendMessageW(f.window, WM_COMMAND, boneCommand, 0) == 0x731, "ordinary menu command");
    verify(1, 1, true, "ordinary pose and existing key must commit in one step");
    const auto revision = f.app->SceneRevision();
    Check(SendMessageW(f.window, WM_COMMAND, boneCommand + 1, 0) == 0x731, "ordinary invalid edit callback");
    verify(1, 1, true, "invalid derived position must reject the entire pose edit");
    Check(SendMessageW(f.window, WM_COMMAND, boneCommand + 2, 0) == 0, "ordinary unhandled menu command");
    verify(1, 1, true, "unhandled pose edit must be discarded");
    Check(f.app->SceneRevision() == revision, "discarded pose edits changed the scene revision");
    Check(SendMessageW(f.window, WM_COMMAND, mixedPoseCommand, 0) == 0x731, "mixed pose menu command");
    verify(2, 2, true, "pose, existing key and unregistered weight must commit together");
    for (bool loaded : {true, false}) {
        if (!loaded) {
            legacy_mmd_plugin::Stop();
            Check(!GetModuleHandleW(L"candidate.dll"), "ordinary plugin did not unload");
        }
        unsigned total = loaded ? 2 : poseSteps + bonePoolSteps + morphAndGrowthSteps;
        const auto replay = [&](bool redo, unsigned step, const char* stage) {
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), redo), "ordinary pose history routing");
            verify(step, total, loaded, stage);
        };
        if (!loaded) {
            replay(false, 4, "undo mixed bone edit after unload");
            replay(false, 3, "undo clearing the edit byte after unload");
            replay(false, 2, "undo setting the edit byte after unload");
        }
        replay(false, 1, "one undo must restore pose, key and unregistered weight");
        if (loaded) {
            const auto before = f.app->SceneRevision();
            Check(SendMessageW(f.window, WM_COMMAND, mixedPoseCommand + 1, 0) == 0x731, "invalid weight callback");
            verify(1, 2, true, "nonfinite weight must reject pose and preserve redo");
            Check(SendMessageW(f.window, WM_COMMAND, mixedPoseCommand + 2, 0) == 0x731, "invalid mixed pose callback");
            verify(1, 2, true, "invalid pose must reject weight and preserve redo");
            Check(SendMessageW(f.window, WM_COMMAND, mixedPoseCommand + 3, 0) == 0, "unhandled mixed callback");
            verify(1, 2, true, "unhandled mixed callback must discard all edits and preserve redo");
            Check(f.app->SceneRevision() == before, "discarded mixed edits changed the scene revision");
        }
        replay(false, 0, "ordinary pose and key undo");
        replay(true, 1, "ordinary pose and key redo");
        replay(true, 2, "one redo must restore pose, key and unregistered weight");
        if (loaded) {
            const auto keyBefore = f.model->boneKeys[0];
            for (unsigned step = 3; step <= poseSteps; ++step) {
                Check(SendMessageW(f.window, WM_COMMAND, boneEditCommand + step - 3, 0) == 0x731,
                      "ordinary edit byte callback");
                verify(step, step, true, "one history entry for each explicit bone edit");
                if (step < poseSteps)
                    Check(!std::memcmp(&keyBefore, &f.model->boneKeys[0], sizeof(keyBefore)),
                          "standalone bone edit byte changed the existing key");
            }
            total = poseSteps;
            replay(false, 4, "one undo must restore the pose, key, edit byte and weight");
            const auto before = f.app->SceneRevision();
            Check(SendMessageW(f.window, WM_COMMAND, boneEditCommand + 3, 0) == 0x731,
                  "invalid second bone edit byte callback");
            verify(4, total, true, "an invalid second edit byte must reject all changes and preserve redo");
            Check(SendMessageW(f.window, WM_COMMAND, boneEditCommand + 4, 0) == 0,
                  "unhandled mixed edit byte callback");
            verify(4, total, true, "unhandled edit byte change must preserve redo");
            Check(f.app->SceneRevision() == before, "rejected edit byte command changed revision");
            replay(false, 3, "undo clearing the edit byte");
            replay(false, 2, "undo setting the edit byte");
        }
        replay(true, 3, "redo setting only the edit byte");
        replay(true, 4, "redo clearing only the edit byte");
        replay(true, 5, "redo the pose, key, edit byte and weight together");
        CheckOrdinaryBonePool(f, loaded);
    }
}
}
extern "C" __declspec(dllexport) void __cdecl MMSSceneDispatchEvent(int event, const void* pointer) {
    if (event >= 0 && event < int(events.size())) ++events[event];
    if (event == 10 && recordingSelection && pointer)
        recordingSelection->Observe(*static_cast<const MMDAppState*>(pointer));
    if (event == 10 && recordingTimeline && pointer) {
        // The DLL's reference-header getter has returned its private root.
        // Copy observations inside this callback, before the fixture edits it.
        const auto& root = *static_cast<const MMDAppState*>(pointer);
        auto& sample = *recordingTimeline;
        sample.physicsMode = root.playbackPhysicsMode;
        sample.firstFrame = root.timelineStartFrame;
        sample.listScroll = root.displayObjectListScrollPosition;
        sample.accessorySlot = root.jointLineMap[0];
        sample.accessoryCount = root.displayObjectListMatchCount;
        sample.accessoryHit = root.rowHitAcc[200 * 2];
        sample.accessoryCursor = root.accessoryTrackCursor[254];
        sample.accessoryActive = root.accessoryTrackActive[254];
        std::memcpy(sample.globalRows.data(), root.globalTrackSelected, sample.globalRows.size());
        if (const auto* acc = static_cast<const mdl::AccessoryRecord*>(root.objectSlots[254]))
            sample.rowMark = root.selectedObjectSlot == 254 && acc->rowSelected == 1;
        std::memcpy(sample.anchor, &root.pad205, sizeof(sample.anchor));
        sample.dragging = root.selectionBoxDragging && root.timelineSelectionChanged;
        sample.oldHit = root.rowHitBand0[2];
        sample.previewHit = root.rowHitBand0[4];
        sample.foldedBone = root.rowHitBone[2];
        sample.formerBone = root.rowHitBone[3];
        sample.expandedMorph = root.rowHitMorph[4];
        sample.repeatedBone = root.rowHitBone[6];
        if (const auto* model = static_cast<const mdl::ModelRecord*>(root.modelSlots[1]);
            model && model->morphCount >= 3 && model->morphKeyIndices) {
            sample.morphOneLink = int32_t(model->morphKeyIndices[1]);
            sample.morphTwoLink = int32_t(model->morphKeyIndices[2]);
            if (const auto* keys = model->morphKeys; keys && keys[2].next == 3) {
                const auto& last = keys[3];
                sample.registeredMorph = last.previous == 2 && !last.next && last.frame == 12 &&
                    last.value == .625f && last.allocated == 0x81;
            }
            if (model->groupCount == 5 && model->groupNames && model->facialFrameCount == 1 && model->displayFrames) {
                sample.displayLabel = static_cast<const mdl::DisplayGroup*>(model->groupNames)[3].nameEn[0] == 'Z';
                sample.memberMarked = model->displayFrames[0].selected != 0;
                if (model->boneCount >= 2 && model->boneSelection) {
                    sample.focusedBone = model->selectedBone;
                    sample.mark0 = model->boneSelection[0];
                    sample.mark1 = model->boneSelection[1];
                    if (model->boneTable) {
                        sample.backupX = model->boneTable[1].ikBackup[0];
                        sample.backupW = model->boneTable[1].ikBackup[6];
                    }
                    if (model->bonePhysicsState) {
                        sample.edit0 = model->bonePhysicsState[0];
                        sample.edit1 = model->bonePhysicsState[1];
                    }
                    sample.displayMark = model->displayKeyframesPresent;
                    sample.panelTarget = model->selectedMorphs[2];
                }
            }
        }
        sample.marquee = root.selectionBoxDragging != 0;
        if (root.lightKeyTrack && root.rowHitBand1[4] == 1)
            sample.lightSelected = static_cast<const mdl::LightKey*>(root.lightKeyTrack)[1].selected != 0;
        if (sample.tracks) {
            sample.tracks->entered.set_value();
            sample.tracks->resumed = sample.tracks->resume.get_future().wait_for(std::chrono::seconds(10)) ==
                                     std::future_status::ready;
        }
    }
    if (event >= 52 && event <= 54)
        dropTrace += pointer == currentDrop ? "QSW"[event - 52] : '!';
    if (event >= 55 && event <= 58)
        dropTrace += pointer == currentDrop ? "01R!"[event - 55] : '!';
    if (event == 66) *static_cast<bool*>(const_cast<void*>(pointer)) = events[66] == 1;
    if (event == 65) projectBytes = *static_cast<const unsigned*>(pointer);
    if (event == 64) registrations.push_back(pointer);
    if (event == 61) writers.push_back(pointer);
    if (event == 60 && events[60] == 1 && !events[66] && registrations.size() == 2) {
        // Remove the older writer inside open. The in-flight snapshot must
        // still call it while the next save sees only the surviving client.
        reinterpret_cast<void(__cdecl*)()>(const_cast<void*>(registrations.front()))();
    }
    if (event == 9) nestedStayedPrivate = live && live->CameraPositionX() == 1;
    if (event == 50) legacy_mmd_plugin::Stop();
    if (event == 3 && stopInTitle) legacy_mmd_plugin::Stop();
    if (event == 51) stoppedFrameAlive = pointer && GetModuleHandleW(L"candidate.dll") && !events[4] && !events[5];
}
int wmain(int argc, wchar_t** argv) {
    try {
        const std::wstring mode = argc > 1 ? argv[1] : L"normal";
        if (argc > 2 && std::wcscmp(argv[2], L"--expect-private-desktop") == 0) {
            Check(argc == 4, "missing expected desktop name");
            const auto desktop = GetThreadDesktop(GetCurrentThreadId());
            wchar_t name[256]{};
            BOOL receivesInput = TRUE;
            Check(desktop && GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) &&
                  GetUserObjectInformationW(desktop, UOI_IO, &receivesInput, sizeof(receivesInput), nullptr) &&
                  !receivesInput && std::wcscmp(name, argv[3]) == 0, "scene test is not on its requested non-input desktop");
            std::printf("Verified non-input desktop: %ls\n", name);
            std::fflush(stdout);
        }
        const bool ordinaryPose = mode == L"ordinary-pose";
        if (ordinaryPose) {
            Check(argc == 4 && std::wcscmp(argv[2], L"--expect-private-desktop") == 0,
                  "ordinary pose requires a verified non-input desktop");
            Check(SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GETTER", L"1") &&
                  SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_BONES", L"1") &&
                  SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_MIXED_POSE", L"1"), "enable ordinary pose and weight edits");
        }
        const bool startup = mode == L"factory-null" || mode == L"start-null" ||
                             mode == L"factory-busy" || mode == L"factory-valid";
        if (startup) {
            Check(SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_GETTER", L"1") &&
                  SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_STARTUP", L"1") &&
                  SetEnvironmentVariableW(L"MMS_TEST_ORDINARY_DELAYED", mode == L"start-null" ? L"1" : nullptr),
                  "enable cached startup getter");
        }
        Environment f(ordinaryPose || startup);
        if (ordinaryPose) {
            SeedOrdinaryDisplayPool(f);
            f.model->searchCursor = 2;
            f.morphs[1].value = .375f;
            f.model->morphKeys[1].value = .125f;
        }
        if (startup) {
            // Exercise both a projection error after Begin and an unavailable scene at Begin.
            const bool valid = mode == L"factory-valid";
            const bool delayed = mode == L"start-null";
            if (mode == L"factory-busy") f.app->sceneRecoveryPending = true;
            else if (!valid) f.model->boneTable = nullptr;
            legacy_mmd_plugin::Start(f.app.get());
            f.model->boneTable = f.bones;
            f.app->sceneRecoveryPending = false;
            const int starts = valid || delayed;
            Check(events[0] == int(!valid) && events[1] == int(valid) && events[2] == starts,
                  "startup dispatched an object with a missing cached root");
            Check(errors == int(!valid) && (GetModuleHandleW(L"candidate.dll") != nullptr) == valid &&
                  events[4] == int(delayed) && events[5] == int(!valid), "unexpected startup retirement");
            legacy_mmd_plugin::Stop();
            Check(events[4] == starts && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                  "startup did not balance stop and destruction");
            std::cout << "PASS real manifestless cached startup getter lifecycle\n";
            return 0;
        }
        const bool fileSdk = mode == L"file-sdk" || mode == L"file-stop" || mode == L"file-throw";
        const bool saveSdk = mode.find(L"save-") == 0;
        if (fileSdk || saveSdk) SetEnvironmentVariableW(L"MMS_TEST_SCENE_FILE_SDK", mode.c_str());
        if (mode == L"factory-write" || mode == L"factory-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_WRITE", L"1");
        if (mode == L"factory-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_THROW", L"1");
        legacy_mmd_plugin::Start(f.app.get());
        if (ordinaryPose) {
            CheckOrdinaryPose(f);
            std::cout << "PASS real manifestless ordinary pose and existing key with native history after unload\n"
                         "PASS atomic mixed pose and morph, rejection with redo and replay after unload\n"
                         "PASS explicit bone edit bytes, atomic pose and morph, rejection and unloaded replay\n"
                         "PASS ordinary bone pool payload, selection, links, reuse, occupancy rejection and unloaded history\n"
                         "PASS ordinary morph pool, 6 commands, 11 rejected or unhandled, fresh readback and unloaded history\n"
                         "PASS mixed morph keys and weights, 4 commands, 5 rejected or unhandled, keyed pose and unloaded history\n"
                         "PASS stable private morph pool address across callbacks at unchanged model and capacity\n"
                         "PASS stable private bone and morph addresses through same-model pool growth\n"
                         "PASS ordinary bone and morph pool growth, fresh slots, rejected and empty edits, unloaded history\n"
                         "PASS ordinary display pool, 5 commands including cross-model binding, 13 rejected or unhandled, fresh readback and unloaded history\n";
            return 0;
        }
        if (mode == L"factory-throw") {
            Check(errors == 1 && events[0] == 1 && events[1] == 1 && !events[2] && !GetModuleHandleW(L"candidate.dll") &&
                  f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.morphs[1].value == 0 && f.history.UndoCount() == 0,
                  "throwing factory published state or retained module");
            std::cout << "PASS real manifestless throwing factory leaves scene unchanged\n"; return 0;
        }
        if (mode == L"listener" || mode == L"listener-stop") {
            const auto module = GetModuleHandleW(L"candidate.dll");
            const auto entry = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(module, "ProbeListener"));
            const auto uiBones = reinterpret_cast<const void* (__cdecl*)()>(GetProcAddress(module, "UiBones"));
            Check(entry && uiBones, "worker entry");
            ListenerProbe a, b;
            struct Thread {
                ListenerProbe& data;
                HANDLE thread;
                Thread(ListenerProbe& sample, LPTHREAD_START_ROUTINE run)
                    : data(sample), thread(CreateThread(nullptr, 0, run, &data, 0, nullptr)) {
                    Check(thread != nullptr, "create listener thread");
                }
                void Join() {
                    SetEvent(data.finish);
                    const auto limit = GetTickCount64() + 5000;
                    while (WaitForSingleObject(thread, 1) == WAIT_TIMEOUT) {
                        // Never destroy the handoff while the DLL can still use it.
                        if (GetTickCount64() >= limit) std::terminate();
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                    }
                }
                ~Thread() { Join(); CloseHandle(thread); }
            };
            const auto await = [&](Thread& worker) {
                const auto limit = GetTickCount64() + 4500;
                const HANDLE signals[]{worker.data.ready, worker.thread};
                for (;;) {
                    const auto result = WaitForMultipleObjects(2, signals, FALSE, 1);
                    if (result == WAIT_OBJECT_0) return;
                    if (result != WAIT_TIMEOUT || GetTickCount64() >= limit) {
                        DWORD code = 0;
                        GetExitCodeThread(worker.thread, &code);
                        throw std::runtime_error("listener did not respond, exit code " + std::to_string(code));
                    }
                    DrainEffectRetirement(f.window);
                }
            };
            const auto isolated = [&] {
                // Compare live projections, never a subpointer from a prior generation.
                const auto* ui = uiBones();
                return ui && a.bones && b.bones && a.bones != b.bones && a.bones != ui && b.bones != ui &&
                       a.bones != f.bones && b.bones != f.bones;
            };
            auto& app = *f.app;
            const auto pendingRead = [&] {
                const auto wake = RegisterWindowMessageW(L"MMS.LegacyEffectHooks.Retire.v1");
                const auto limit = GetTickCount64() + 2000;
                MSG message{};
                while (!PeekMessageW(&message, f.window, wake, wake, PM_NOREMOVE)) {
                    Check(GetTickCount64() < limit, "listener request not queued");
                    Sleep(1);
                }
                Check(WaitForSingleObject(a.ready, 0) == WAIT_TIMEOUT, "published during recovery");
            };
            app.sceneRecoveryPending = true;
            Thread first(a, entry);
            pendingRead();
            wcscpy_s(app.EnvFileName(), 256, L"initial.pmm");
            app.sceneRecoveryPending = false;
            Thread second(b, entry);
            await(first); await(second);
            const auto* initialRoot = a.root;
            Check(a.root && b.root && a.root != b.root && a.model && b.model && a.model != b.model &&
                  isolated() && a.camera == 1 && b.camera == 1 && app.CameraPositionX() == 1 &&
                  !std::wcscmp(a.project, L"initial.pmm"), "thread isolation and initial projection");
            app.CurrentFrame() = 13;
            f.bones[0].trans[0] = 6;
            SetEvent(a.request); await(first);
            Check(a.root == initialRoot && a.frame == 13 && a.bone == 6 && a.camera == 1 &&
                  app.CameraPositionX() == 1 && f.history.UndoCount() == 0, "discard private edits on wake");
            app.AdvanceSceneGeneration();
            app.CameraPositionX() = 7;
            wcscpy_s(app.EnvFileName(), 256, L"new.pmm");
            SetEvent(a.request); SetEvent(b.request);
            await(first); await(second);
            Check(a.root == initialRoot && a.model && b.model && a.model != b.model &&
                  isolated() && a.camera == 7 && b.camera == 7 && !std::wcscmp(b.project, L"new.pmm") &&
                  !std::wcscmp(a.project, L"new.pmm"), "stable root across a replacement scene");
            second.Join();
            if (mode == L"listener-stop") {
                // Stop with an outstanding request before the UI can capture.
                DrainEffectRetirement(f.window);
                app.sceneRecoveryPending = true;
                a.checkRevoked = true;
                SetEvent(a.request);
                pendingRead();
                app.sceneRecoveryPending = false;
                legacy_mmd_plugin::Stop();
                await(first);
                Check(a.revoked && a.camera == 7, "cancel pending read at stop");
                Check(events[4] == 1 && !events[5] && GetModuleHandleW(L"candidate.dll"),
                      "unjoined listener retains object and code");
                app.CameraPositionX() = 42;
                a.revoked = false;
                SetEvent(a.request); await(first);
                Check(a.revoked && a.camera == 7 && a.root == initialRoot, "withdraw new reads and retain last view");
                first.Join();
            } else {
                first.Join();
                legacy_mmd_plugin::Stop();
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                      "joined listener permits destroy and unload");
            }
            DWORD code = 0;
            for (HANDLE thread : {first.thread, second.thread})
                Check(GetExitCodeThread(thread, &code) && code == 0, "listener exit");
            std::cout << "PASS real manifestless background listener snapshots\n";
            return 0;
        }
        if (saveSdk) {
            namespace fs = std::filesystem;
            const bool privateOutput = mode == L"save-owners";
            const int clients = (mode == L"save-chain" || privateOutput) ? 2 : 1;
            Check(!errors && events[0] == clients && events[1] == clients && events[2] == clients, "start save clients");
            const auto dir = fs::absolute(L"test-output-" + std::to_wstring(GetCurrentProcessId()));
            Check(fs::create_directory(dir), "private project directory");
            const auto path = dir / L"project.pmm";
            const auto copy = dir / L"copy.pmm";
            const auto contents = [](const fs::path& file) {
                std::ifstream stream(file, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(stream), {});
            };
            std::ofstream(path, std::ios::binary) << "original";
            auto* app = f.app.get();
            app->EnglishUI() = 1;
            strcpy_s(f.model->name, "Fixture");
            wcscpy_s(f.model->path, L"fixture.pmx");
            for (int i = 0; i < 2; ++i) sprintf_s(f.bones[i].name, "Bone%d", i);
            for (int i = 0; i < 3; ++i) sprintf_s(f.morphs[i].name, "Morph%d", i);
            app->GravityKeys() = mdl::KeyPoolCreate<mdl::GravityKey>(2);
            app->ShadowKeys() = mdl::KeyPoolCreate<mdl::SelfShadowKey>(2);
            f.model->displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(2);
            app->CameraKeys()[0].parentModel = -1;
            app->CameraKeys()[0].fov = 45;
            wcscpy_s(app->EnvFileName(), 256, path.c_str());
            app->SceneModified() = 1;
            const bool observe = mode == L"save-observe";
            const bool commit = mode == L"save-forward" || mode == L"save-chain" || observe;
            const bool accepted = background_save::Request(app, path.c_str());
            background_save::Wait(app);
            std::printf("save accepted=%d errors=%d open=%d write=%d close=%d invalid=%d\n",
                        accepted, errors, events[60], events[61], events[62], events[63]);
            Check(accepted == commit && !SceneSaveInProgress() && bool(app->SceneModified()) != commit,
                  "only a published PMM clears the dirty flag");
            const int receivers = privateOutput ? 1 : clients;
            Check(events[60] == clients && events[61] == (observe ? 0 : receivers) && events[62] == receivers &&
                  !events[63] && !errors, "only the virtual owner receives private writes and close");
            auto expected = std::vector<const void*>(registrations.rbegin(), registrations.rend());
            if (privateOutput) expected.erase(expected.begin());
            Check(writers == expected,
                  "writers run in reverse registration order even during reset");
            if (commit) {
                Check(contents(path).find("Polygon Movie maker 000") == 0, "published PMM prefix");
                int fd = -1;
                Check(!_wsopen_s(&fd, path.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYNO, 0), "read back PMM");
                pmm_extension::Document extension;
                std::uint64_t standard = 0;
                const auto parsed = pmm_extension::Read(fd, extension, standard);
                Check(!_close(fd) && parsed == pmm_extension::ReadResult::Loaded && !extension.records.empty() &&
                      standard >= 30 && (observe || standard == projectBytes), "one standard PMM and a separate MMS tail");
                app->SceneModified() = 1;
                Check(SaveSceneFile(app) && !app->SceneModified() && events[60] == 2 * clients &&
                      events[61] == (observe ? 0 : clients + 1) && events[62] == 2 * clients &&
                      (observe || writers.back() == registrations.back()), "synchronous save respects individual reset");
            } else {
                Check(contents(path) == "original", "diverted or failed save overwrote the project");
                if (mode == L"save-redirect")
                    Check(contents(path.wstring() + L".alternate").find("Polygon Movie maker 000") == 0,
                          "positive descriptor redirected the PMM stream");
                if (mode == L"save-divert") {
                    Check(fs::exists(path.wstring() + L".aux") && !SaveSceneFile(app) && app->SceneModified() &&
                          contents(path) == "original" && events[62] == 2, "private output and synchronous interception");
                }
            }
            const int opens = events[60];
            Check(SaveSceneCopy(app, copy.c_str()) && events[60] == opens &&
                  contents(copy).find("Polygon Movie maker 000") == 0, "backup bypasses SDK routing");
            for (const auto& file : fs::directory_iterator(dir))
                Check(file.path().extension() != L".tmp", "save leaked a temporary file");
            DrainEffectRetirement(f.window);
            legacy_mmd_plugin::Stop();
            Check(events[4] == clients && events[5] == clients && !GetModuleHandleW(L"candidate.dll") &&
                  !GetModuleHandleW(L"second.dll"), "release each save client once");
            mdl::KeyPoolDestroy(app->GravityKeys()); app->GravityKeys() = nullptr;
            mdl::KeyPoolDestroy(app->ShadowKeys()); app->ShadowKeys() = nullptr;
            std::cout << "PASS real manifestless project save callbacks\n";
            return 0;
        }
        Check(!errors && events[0] == 1 && events[1] == 1 && events[2] == 1, "real automatic load/factory/start getter");
        const auto find = reinterpret_cast<void*(__cdecl*)(const char*)>(GetProcAddress(GetModuleHandleW(nullptr), "MMSLegacyMmdFindPlugin"));
        if (mode == L"file-native-stop") {
            using legacy_mmd_plugin::files::NativeInput;
            {
                NativeInput drop;
                Check(drop.Begin(NativeInput::Kind::Drop), "enter native drop");
                {
                    NativeInput stream;
                    Check(stream.Begin(NativeInput::Kind::Model), "enter nested native reader");
                    legacy_mmd_plugin::Stop();
                    Check(stream.Aborted() && drop.Aborted(), "nested native calls see shutdown");
                }
                DrainEffectRetirement(f.window);
                Check(!events[4] && !events[5] && GetModuleHandleW(L"candidate.dll"),
                      "outer native input still owns the plugin");
            }
            DrainEffectRetirement(f.window);
            Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                  "last native input releases the plugin once");
            std::cout << "PASS real manifestless deferred stop during native drop and model input\n";
            return 0;
        }
        if (mode == L"drop" || fileSdk) {
            struct Owner {
                MMDApp* previous = g_Block;
                ~Owner() { g_Block = previous; }
            } owner;
            g_Block = f.app.get();
            Check(MH_CreateHook(reinterpret_cast<void*>(&DragQueryFileA), reinterpret_cast<void*>(&ObserveDropCount),
                                reinterpret_cast<void**>(&queryCount)) == MH_OK &&
                  MH_CreateHook(reinterpret_cast<void*>(&DragQueryFileW), reinterpret_cast<void*>(&ObserveDropPath),
                                reinterpret_cast<void**>(&queryPath)) == MH_OK &&
                  MH_EnableHook(reinterpret_cast<void*>(&DragQueryFileA)) == MH_OK &&
                  MH_EnableHook(reinterpret_cast<void*>(&DragQueryFileW)) == MH_OK, "observe host drop queries");
            Check(MH_CreateHook(reinterpret_cast<void*>(&DragFinish), reinterpret_cast<void*>(&ObserveDropFinish),
                                reinterpret_cast<void**>(&finishDrop)) == MH_OK &&
                  MH_EnableHook(reinterpret_cast<void*>(&DragFinish)) == MH_OK, "observe HDROP ownership");
            // Q = GetMsgProc, S = sent CWP notification, W = plugin WndProc,
            // H = host MainWndProc, F = DragFinish by the consuming side.
            if (fileSdk) {
                // 0/1 = SDK callback forwarded the corresponding wide query,
                // R = SDK finish callback. F separately observes the shell release.
                const auto sendDrop = [&](const char* order, const char* shell = "AWW") {
                    const auto wp = MakeDrop({L"C:\\資料\\α.raw", L"D:\\素材\\第二.dat"});
                    const auto result = SendMessageW(f.window, WM_DROPFILES, wp, 0);
                    currentDrop = nullptr;
                    std::cout << "SDK drop " << dropTrace << " shell " << dropQueries << '\n';
                    Check(!result && !errors && dropTrace == order && dropQueries == shell,
                          "SDK path queries, forwarding order and one shell release");
                };
                const bool abort = mode != L"file-sdk";
                if (abort) {
                    sendDrop("SWH0RF", "AW");
                    Check(stoppedFrameAlive && events[51] == 1 && events[50] == int(mode == L"file-stop") &&
                          !events[4] && !events[5] && GetModuleHandleW(L"candidate.dll"),
                          "SDK file client retired before its operation drained");
                    DrainEffectRetirement(f.window);
                } else {
                    sendDrop("SWH01RF");
                    Check(SendMessageW(f.window, WM_APP + 0x51d, 0, 0) == 0x709, "reset only the SDK wide query");
                    sendDrop("SWHRF");
                    Check(SendMessageW(f.window, WM_APP + 0x51d, 1, 0) == 0x709, "reuse the same reference wrapper");
                    // Match the old binder's second restore in legacy_winapi_hook_tests.
                    sendDrop("SWHRF");
                    Check(SendMessageW(f.window, WM_APP + 0x51d, 2, 0) == 0x709, "replace the binding after teardown");
                    sendDrop("SWH01RF");
                    legacy_mmd_plugin::Stop();
                }
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                      "retirement destroys and unloads the SDK file client");
                sendDrop("HF");
                Check(events[55] == (abort ? 1 : 2) && events[56] == (abort ? 0 : 2) && events[57] == (abort ? 1 : 4) &&
                      !events[58] && f.history.UndoCount() == 0 && f.app->CameraPositionX() == 1,
                      "no residual SDK file callbacks or scene edits");
                std::cout << "PASS real manifestless SDK file forwarding, reset and stop\n";
                return 0;
            }
            for (bool posted : {false, true}) for (bool consume : {false, true}) {
                if (consume) Check(SetPropW(f.window, L"MMSFixtureConsumeDrop", f.window) != FALSE, "set drop mode");
                const auto wp = MakeDrop({L"C:\\資料\\α.raw", L"D:\\素材\\第二.dat"});
                LRESULT result;
                if (posted) {
                    MSG message{};
                    Check(PostMessageW(f.window, WM_DROPFILES, wp, 0) &&
                          PeekMessageW(&message, f.window, WM_DROPFILES, WM_DROPFILES, PM_REMOVE), "retrieve queued drop");
                    result = DispatchMessageW(&message);
                } else result = SendMessageW(f.window, WM_DROPFILES, wp, 0);
                if (consume) RemovePropW(f.window, L"MMSFixtureConsumeDrop");
                currentDrop = nullptr;
                std::cout << "drop order " << dropTrace << " result " << result << '\n';
                std::cout << "host queries " << dropQueries << '\n';
                Check(dropQueries == (consume ? "" : "AWW"), "host count and single wide query per path");
                Check(result == (consume ? 0x708 : 0) && dropTrace == std::string(posted ? "QW" : "SW") +
                      (consume ? "F" : "HF") && !errors && !events[4], "drop callback order, ownership and result");
            }
            // The fixture consumes or validates a fixed two-file payload. After
            // retirement, exercise the actual host alone with a mixed batch.
            legacy_mmd_plugin::Stop();
            f.app->EnglishUI() = 1;
            const auto path = [](size_t length) {
                return L"C:\\" + std::wstring(length - 7, L'資') + L".raw";
            };
            const auto batch = MakeDrop({path(255), path(256), path(1024), L"D:\\素材\\末尾.dat"});
            const auto result = SendMessageW(f.window, WM_DROPFILES, batch, 0);
            currentDrop = nullptr;
            std::cout << "host boundary queries " << dropQueries << " order " << dropTrace << '\n';
            Check(!result && dropTrace == "HF" && dropQueries == "AWWLWLW" && !errors,
                  "accept 255, warn on 256 and oversized paths, continue to Unicode tail and finish once");
            Check(f.history.UndoCount() == 0 && f.app->CameraPositionX() == 1, "drop mutated scene");
            std::cout << "PASS real manifestless reference drops and single release\n";
            return 0;
        }
        if (mode == L"title-refresh" || mode == L"effect-refresh") {
            Effect effect;
            if (mode == L"effect-refresh") {
                Check(SendMessageW(f.window, installEffect, 1, reinterpret_cast<LPARAM>(effect.Get())) == 0x702,
                    "UI effect hook installation");
                refreshEffect = effect.Get();
            }
            for (const auto id : {panel::kUndoButton, panel::kRedoButton})
                Check(CreateWindowW(L"MMSLegacySceneDispatchTest", L"", WS_CHILD | WS_DISABLED,
                    0, 0, 50, 20, f.window, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr) != nullptr,
                    "history refresh probe control");
            probeUiRefresh = true;
            SetEnvironmentVariableW(L"MMS_TEST_SCENE_TITLE_WRITE", L"1");
            Check(find && find("scene getter fixture") && refreshMessages == 1 && !events[7] &&
                  f.app->CameraPositionX() == 4 && f.bones[0].trans[0] == 2 && f.history.UndoCount() == 1 &&
                  f.app->SceneModified() && f.app->RecordedFrameCountByte1(),
                  "title publication allowed plugin reentry during synchronous UI refresh");
            if (refreshEffect) Check(!events[10] && originalDescriptions == 1, "UI refresh reentered scene Effect hook");
            probeUiRefresh = false;
            refreshEffect = nullptr;
            std::cout << "PASS real manifestless title publication gates synchronous UI reentry\n"; return 0;
        }
        if (mode == L"title-stop") {
            stopInTitle = true;
            Check(find && !find("scene getter fixture") && events[3] == 1 && events[4] == 1 && events[5] == 1 &&
                  !GetModuleHandleW(L"candidate.dll") && f.app->CameraPositionX() == 1 && !f.history.UndoCount(),
                  "title callback stop escaped lifetime boundary");
            std::cout << "PASS real manifestless title lookup drains before stop\n"; return 0;
        }
        Check(find && find("scene getter fixture") && events[3], "title getter dispatch");
        if (mode == L"factory-write") {
            Check(f.app->CameraPositionX() == 4 && f.bones[0].trans[0] == 2 && f.morphs[1].value == .25f && f.dirty[0] == 1 && f.history.UndoCount() == 1 &&
                  SendMessageW(f.window, probe, 0, 0) == 400, "factory write did not reach start and window callbacks");
            legacy_mmd_plugin::Stop();
            Check(f.app->CameraPositionX() == 4 && !GetModuleHandleW(L"candidate.dll") && f.history.History(false) == MMS_OK &&
                  f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.morphs[1].value == 0, "factory write history did not survive unload");
            std::cout << "PASS real manifestless factory write uses common history\n"; return 0;
        }
        Check(f.history.UndoCount() == 0 && f.app->CameraPositionX() == 1, "read-only startup wrote scene");
        if (mode == L"model-key-move" || mode == L"signed-key-move") {
            const bool signedMove=mode==L"signed-key-move";
            struct Owner {
                MMDApp* app;MMDApp* previous=g_Block;
                explicit Owner(MMDApp* value):app(value){g_Block=app;}
                ~Owner(){negative_frames::Reset(app);g_Block=previous;}
            } owner(f.app.get());
            auto* bones=f.model->boneKeys;auto* morphs=f.model->morphKeys;
            for(unsigned i=0;i<2;++i){bones[i].rotation[3]=1;f.bones[i].slotIndex=-1;f.bones[i].type=mdl::BoneType::RotateMove;}
            bones[0].next=2;bones[2].frame=10;bones[2].rotation[3]=2;bones[2].position[0]=8;
            bones[2].allocated=3;bones[2].physicsDisabled=1;bones[2].reserved[0]=77;
            morphs[1].next=3;morphs[3].frame=10;morphs[3].previous=1;morphs[3].value=.8f;
            morphs[3].allocated=4;morphs[3].reserved[1]=78;
            f.model->displayKeys=mdl::KeyPoolCreate<mdl::DisplayKey>(2);auto* displays=f.model->displayKeys;
            displays[0].next=1;displays[0].visible=1;displays[1].frame=10;displays[1].allocated=5;
            displays[1].visible=0;displays[1].reserved0[0]=79;f.model->loadComplete=1;
            f.model->maxFrame=10;f.model->searchCursor=17;f.app->state.lastRegisteredFrame=5;
            if(signedMove) {
                f.app->CameraMode()=0;f.app->SelectedModelSlot()=1;
                Check(negative_frames::RegisterMorph(f.app->ModelSlot(1),1,-10,.6f),"seed negative morph before actual plugin edit");
                negative_frames::SelectRange(f.app.get(),-10,-10);
                Check(f.history.Reset()==MMS_OK,"separate negative setup from plugin history");f.history.Collect();
                f.app->CurrentFrame()=-5;SeekModelFrame(f.app->ModelSlot(1),-5,0);
                f.model->searchCursor=17;f.app->state.lastRegisteredFrame=5;
            }
            const float sourceMorph=f.morphs[1].value,pluginMorph=sourceMorph+.25f;
            // The fixture edits the camera too; that legacy write currently
            // requires camera mode. The user then selects the model timeline.
            if(signedMove)f.app->CameraMode()=1;
            const auto oldBone=bones[2];const auto oldMorph=morphs[3];const auto oldDisplay=displays[1];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before model move");
            if(signedMove)f.app->CameraMode()=0;
            std::shared_ptr<HistoryChange> move;
            if(signedMove)Check(PlanSignedKeyMove(*f.app,f.history,3,move)==MMS_OK&&move,"actual host signed move plan");
            else {
                std::shared_ptr<ModelKeyDeletion> modelMove;
                Check(PlanSignedModelKeyMove(*f.app,1,3,modelMove)==MMS_OK&&modelMove,"actual host model move plan");
                move=std::move(modelMove);
            }
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move model keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2,"model movement was not a single history entry");
            auto newBone=oldBone;newBone.frame=13;auto newMorph=oldMorph;newMorph.frame=13;auto newDisplay=oldDisplay;newDisplay.frame=13;
            const auto payload=[&](bool forward){return !std::memcmp(&bones[2],forward?&newBone:&oldBone,sizeof(oldBone))&&
                !std::memcmp(&morphs[3],forward?&newMorph:&oldMorph,sizeof(oldMorph))&&
                !std::memcmp(&displays[1],forward?&newDisplay:&oldDisplay,sizeof(oldDisplay));};
            Check(payload(true)&&f.model->maxFrame==13&&f.app->state.lastRegisteredFrame==13&&f.model->searchCursor==17&&
                  f.bones[0].trans[0]==2&&f.morphs[1].value==pluginMorph,"model move lost payload, metadata or plugin draft");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-7&&f.app->CurrentFrame()==-5,"signed move missed negative key or moved playhead");
            Check(f.history.History(false)==MMS_OK&&payload(false)&&f.model->maxFrame==10&&f.app->state.lastRegisteredFrame==5&&
                  f.app->CameraPositionX()==4&&f.morphs[1].value==pluginMorph,"model undo consumed prior plugin edit or left partial metadata");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-10,"signed undo missed negative source");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==sourceMorph,
                  "plugin undo lost after aggregate model movement");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&payload(true)&&f.model->maxFrame==13&&
                  f.app->state.lastRegisteredFrame==13&&f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==pluginMorph,
                  "aggregate model movement redo ordering");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-7,"signed redo missed moved negative key");
            std::cout << "PASS real manifestless plugin and detached aggregate model key move history\n";return 0;
        }
        if (mode == L"morph-key-move") {
            auto* keys=f.model->morphKeys;
            keys[1].next=3;keys[3].frame=10;keys[3].previous=1;keys[3].value=.8f;
            keys[3].allocated=3;keys[3].reserved[1]=77;const auto source=keys[3];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before morph move");
            std::shared_ptr<MorphKeyDeletion> move;
            Check(PlanSignedMorphKeyMove(*f.app,1,3,move)==MMS_OK&&move,"actual host morph move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move morph keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[3].frame==13,
                  "morph move did not join actual plugin history");
            auto target=source;target.frame=13;
            Check(!std::memcmp(&target,&keys[3],sizeof(target))&&f.morphs[1].value==.25f,"morph move changed payload or plugin draft");
            Check(f.history.History(false)==MMS_OK&&!std::memcmp(&source,&keys[3],sizeof(source))&&f.app->CameraPositionX()==4,
                  "morph key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after morph move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&!std::memcmp(&target,&keys[3],sizeof(target))&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"morph move redo ordering");
            std::cout << "PASS real manifestless plugin and detached morph key move history\n";return 0;
        }
        if (mode == L"bone-key-move") {
            auto* keys=f.model->boneKeys;
            for(unsigned i=0;i<2;++i){keys[i].rotation[3]=1;f.bones[i].slotIndex=-1;f.bones[i].type=mdl::BoneType::RotateMove;}
            keys[0].next=2;keys[2].frame=10;keys[2].rotation[3]=2;keys[2].position[0]=8;
            keys[2].allocated=3;keys[2].physicsDisabled=1;keys[2].reserved[0]=77;
            const auto source=keys[2];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before bone move");
            std::shared_ptr<BoneKeyDeletion> move;
            Check(PlanSignedBoneKeyMove(*f.app,1,3,move)==MMS_OK&&move,"actual host bone move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move bone keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[2].frame==13,
                  "bone move did not join actual plugin history");
            auto target=source;target.frame=13;
            Check(!std::memcmp(&target,&keys[2],sizeof(target))&&f.bones[0].trans[0]==2,"bone move changed payload or plugin draft");
            Check(f.history.History(false)==MMS_OK&&!std::memcmp(&source,&keys[2],sizeof(source))&&f.app->CameraPositionX()==4,
                  "bone key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after bone move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&!std::memcmp(&target,&keys[2],sizeof(target))&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"bone move redo ordering");
            std::cout << "PASS real manifestless plugin and detached bone key move history\n";return 0;
        }
        if (mode == L"display-key-move") {
            f.model->displayKeys=mdl::KeyPoolCreate<mdl::DisplayKey>(2);
            auto* keys=f.model->displayKeys;keys[0].next=1;keys[1].frame=10;keys[1].visible=1;keys[1].allocated=3;
            f.model->ikChains=&f.displayIk;f.model->ikChainCount=1;
            f.model->boneOrderTable=&f.displayParent;f.model->boneOrderCount=1;
            for(unsigned i=0;i<2;++i){keys[i].ikStates=&f.displayFlags[i];keys[i].selectorStates=&f.displayParents[i];}
            f.app->CurrentFrame()=12;f.model->loadComplete=1;f.displayIk.enabled=0;
            f.displayParent.linkedModel=1;f.displayParent.linkedBone=0;f.displayParent.windowStart=10;
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before display move");
            std::shared_ptr<DisplayKeyDeletion> move;
            Check(PlanSignedDisplayKeyMove(*f.app,1,5,move)==MMS_OK&&move,"actual host display move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move display keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[1].frame==15&&
                  !f.model->loadComplete&&f.displayIk.enabled==1&&f.displayParent.linkedModel==-1&&f.displayParent.windowEnd==15,
                  "display move did not publish keys and parent windows in actual plugin history");
            Check(f.history.History(false)==MMS_OK&&keys[1].frame==10&&f.model->loadComplete==1&&f.displayIk.enabled==0&&
                  f.displayParent.linkedModel==1&&f.displayParent.windowStart==10&&f.app->CameraPositionX()==4,
                  "display key undo consumed plugin edit or failed parent restoration");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after display move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&keys[1].frame==15&&keys[1].allocated==3&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f&&
                  !f.model->loadComplete&&f.displayIk.enabled==1&&f.displayParent.windowEnd==15,
                  "display move redo ordering or payload");
            std::cout << "PASS real manifestless plugin and detached display key move history\n";return 0;
        }
        if (mode == L"global-key-move") {
            auto* camera=f.app->CameraKeys();camera[0].parentModel=-1;camera[0].fov=45;camera[0].distance=-20;
            camera[1]=camera[0];camera[0].next=1;camera[1].frame=12;camera[1].selected=1;
            auto* light=f.app->LightKeys();light[1]=light[0];light[0].next=1;light[1].frame=12;light[1].selected=1;
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before global move");
            std::shared_ptr<GlobalKeyDeletion> move;
            Check(PlanSignedGlobalKeyMove(*f.app,3,move)==MMS_OK&&move,"actual host global move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move global keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&camera[1].frame==15&&light[1].frame==15,
                  "global move did not join actual plugin history");
            Check(f.history.History(false)==MMS_OK&&camera[1].frame==12&&light[1].frame==12&&f.app->CameraPositionX()==4,
                  "global key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&camera[1].frame==15&&light[1].frame==15&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"global move redo ordering");
            std::cout << "PASS real manifestless plugin and detached global key move history\n";return 0;
        }
        if (mode == L"timeline-history-gap" || mode == L"timeline-ui" || mode == L"timeline-signed-ui") {
            // The gesture now validates its native zero-frame dependencies.
            f.app->CameraKeys()[0].parentModel = -1; f.app->CameraKeys()[0].fov = 45;
            struct Cleanup {
                MMDApp* app;
                ~Cleanup() { negative_frames::Reset(app); }
            } cleanup{f.app.get()};
            // Seed the old negative timeline before enabling this app's common
            // journal. This is the same stored representation a project load
            // supplies; the actual drag below runs with the binding restored.
            {
                auto other = std::make_unique<MMDApp>();
                NativePoseTestBinding seedBinding(*other, f.history);
                Check(negative_frames::RegisterGlobal(f.app.get(), negative_frames::Global::Camera, -10),
                    "seed negative camera timeline");
            }
            Check(negative_frames::SelectCell(f.app.get(), -10, 0, false), "select negative camera key");
            Check(SendMessageW(f.window, probe, 1, 0) == 0x701 && f.history.UndoCount() == 1 &&
                  f.app->CameraPositionX() == 4, "seed actual legacy plugin transaction");
            if(mode==L"timeline-signed-ui") {
                struct Route {
                    MMDApp* previous=g_Block;
                    explicit Route(MMDApp* app){g_Block=app;routeTimelineMessages=true;}
                    ~Route(){routeTimelineMessages=false;ReleaseCapture();g_Block=previous;}
                } route(f.app.get());
                SetWindowPos(f.window,nullptr,0,0,900,900,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                f.app->SidebarWidth()=600;f.renderer->screenWidth=900;f.renderer->screenHeight=700;
                f.app->state.timelineStartFrame=-20;
                auto* keys=f.app->CameraKeys();keys[0].next=1;keys[1]=keys[0];
                keys[1].frame=12;keys[1].previous=0;keys[1].next=2;keys[1].selected=1;
                keys[2]=keys[0];keys[2].frame=31;keys[2].previous=1;keys[2].next=0;
                const auto press=[&] {
                    PanelPaint(f.app.get());f.app->SceneModified()=0;
                    SendMessageW(f.window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(232,165));
                    Check(GetCapture()==f.window&&negative_frames::BoundDragActive(f.app.get()),"real signed press did not own the gesture");
                    for(unsigned band=0;band<8;++band)
                        Check(!f.app->TimelineSelectionRecords(static_cast<TimelineSelectionBand>(band)),"signed press allocated legacy selection records");
                    SendMessageW(f.window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(271,165));
                    Check(keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-7,0)&&
                        negative_frames::NativeDragOffset(f.app.get())==3&&!f.app->SceneModified()&&f.history.UndoCount()==1,
                        "real signed mouse preview wrote native keys/history or omitted negative half");
                    Check(f.app->state.rowHitBand0[35]==1&&f.app->state.rowHitBand0[32]!=1,
                        "native marker hit map did not follow private preview");
                };
                for(unsigned reason=0;reason<3;++reason) {
                    press();
                    if(reason==0)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
                    else if(reason==1)SendMessageW(f.window,WM_CANCELMODE,0,0);
                    else ReleaseCapture();
                    Check(keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-10,0)&&f.history.UndoCount()==1&&!GetCapture(),
                        "real signed cancellation wrote one storage half");
                }
                press();SendMessageW(f.window,WM_LBUTTONUP,0,MAKELPARAM(284,165));
                Check(keys[1].frame==16&&negative_frames::CellSelected(f.app.get(),-6,0)&&f.history.UndoCount()==2&&!GetCapture()&&
                    f.app->CameraPositionX()==4,"signed release failed atomic publication or overwrote plugin draft");
                Check(f.history.History(false)==MMS_OK&&keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-10,0)&&
                    f.app->CameraPositionX()==4,"signed HWND undo consumed the preceding plugin operation");
                Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1,"plugin edit lost after signed HWND move");
                Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&keys[1].frame==16&&
                    negative_frames::CellSelected(f.app.get(),-6,0),"signed HWND and plugin redo ordering");
                std::cout<<"PASS real manifestless mixed signed HWND press, private hit map, cancellation and atomic release\n";return 0;
            }
            if (mode == L"timeline-ui") {
                struct Route {
                    MMDApp* previous = g_Block;
                    explicit Route(MMDApp* app) { g_Block = app; routeTimelineMessages = true; }
                    ~Route() { routeTimelineMessages = false; ReleaseCapture(); g_Block = previous; }
                } route(f.app.get());
                const auto begin = [&] {
                    f.app->SelectionBoxDragging() = 1; f.app->TimelineSelectionChanged() = 1;
                    f.app->SelectionBoxAnchorX() = 0; f.app->MouseX() = 6; f.app->MouseY() = 20;
                    f.app->SceneModified() = 0;
                    negative_frames::BeginDrag(f.app.get());
                    SendMessageW(f.window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(45, 20));
                    Check(!f.app->SceneModified() && f.history.UndoCount() == 1,
                          "mouse preview marked dirty or committed before release");
                };
                for (unsigned reason = 0; reason < 3; ++reason) {
                    SetCapture(f.window);
                    Check(GetCapture() == f.window, "capture timeline host");
                    begin();
                    Check(negative_frames::CellSelected(f.app.get(), -7, 0), "timeline preview");
                    if (reason == 0) SendMessageW(f.window, WM_KEYDOWN, VK_ESCAPE, 0);
                    else if (reason == 1) SendMessageW(f.window, WM_CANCELMODE, 0, 0);
                    else ReleaseCapture();
                    Check(!negative_frames::BoundDragActive(f.app.get()) && !GetCapture() &&
                          negative_frames::CellSelected(f.app.get(), -10, 0) && f.history.UndoCount() == 1,
                          "window cancellation committed preview or retained capture");
                }
                SetCapture(f.window);
                begin();
                SendMessageW(f.window, WM_LBUTTONUP, 0, MAKELPARAM(58, 20));
                Check(!GetCapture() && !negative_frames::BoundDragActive(f.app.get()) &&
                      negative_frames::CellSelected(f.app.get(), -6, 0) && f.history.UndoCount() == 2,
                      "normal mouse release did not commit before capture loss");
                Check(f.history.History(false) == MMS_OK && negative_frames::CellSelected(f.app.get(), -10, 0) &&
                      f.app->CameraPositionX() == 4, "window drag undo consumed plugin edit");
                Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1,
                      "plugin edit no longer undoable after window drag");
                Check(f.history.History(true) == MMS_OK && f.history.History(true) == MMS_OK &&
                      f.app->CameraPositionX() == 4 && negative_frames::CellSelected(f.app.get(), -6, 0),
                      "plugin and window drag redo ordering");
#include "legacy_queued_marquee_checks.inc"
                std::cout << "PASS real manifestless plugin with HWND motion, Escape, cancel, capture loss and release history\n";
                return 0;
            }
            const auto before = f.history.UndoCount();
            negative_frames::BeginDrag(f.app.get());
            negative_frames::Drag(f.app.get(), 3);
            negative_frames::EndDrag(f.app.get());
            const bool moved = negative_frames::CellSelected(f.app.get(), -7, 0);
            const auto after = f.history.UndoCount();
            const auto undo = f.history.History(false);
            const bool restored = negative_frames::CellSelected(f.app.get(), -10, 0);
            std::cout << "{\"probe\":\"timeline-history-gap\",\"dragMoved\":" << (moved ? "true" : "false")
                      << ",\"historyBefore\":" << before << ",\"historyAfter\":" << after
                      << ",\"undoResult\":" << undo << ",\"undoRestoredDraggedKey\":" << (restored ? "true" : "false")
                      << ",\"cameraAfterUndo\":" << f.app->CameraPositionX() << "}\n";
            Check(moved && after == before + 1 && undo == MMS_OK && restored && f.app->CameraPositionX() == 4,
                "timeline drag bypassed the common journal; undo consumed the preceding plugin edit");
            std::cout << "PASS real manifestless plugin and native timeline history ordering\n"; return 0;
        }
        if (mode == L"light-ui") {
            INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
            Check(InitCommonControlsEx(&controls) != FALSE, "light trackbar initialization");
            HWND edit[2]{}, slider[2]{};
            for (unsigned i = 0; i < 2; ++i) {
                edit[i] = CreateWindowW(L"EDIT", L"0", WS_CHILD, 0, 0, 90, 20, f.window,
                    reinterpret_cast<HMENU>(INT_PTR(461 + 3 * i)), GetModuleHandleW(nullptr), nullptr);
                slider[i] = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD, 0, 0, 90, 20, f.window,
                    reinterpret_cast<HMENU>(INT_PTR(455 + 3 * i)), GetModuleHandleW(nullptr), nullptr);
                Check(edit[i] && slider[i], "light readout controls");
                SendMessageW(slider[i], TBM_SETRANGEMIN, FALSE, i ? -100 : 0);
                SendMessageW(slider[i], TBM_SETRANGEMAX, FALSE, i ? 100 : 256);
            }
            Check(SendMessageW(f.window, WM_APP + 0x515, 0, 0) == 0x704 && f.history.UndoCount() == 1 &&
                !f.app->PhysicsResetPending(), "actual light callback publication");
            const auto check = [&](bool applied) {
                char text[64]{}; GetWindowTextA(edit[0], text, sizeof(text));
                Check(std::strcmp(text, applied ? "192" : "154") == 0 &&
                    SendMessageW(slider[0], TBM_GETPOS, 0, 0) == (applied ? 192 : 154) &&
                    SendMessageW(slider[1], TBM_GETPOS, 0, 0) == (applied ? -27 : -50), "light readout did not follow exact authored values");
                Check(f.device.lightCalls && f.device.lastLight.Ambient.r == (applied ? .75f : .602f) &&
                    f.device.lastLight.Direction.y == (applied ? -2.f : -1.f) &&
                    f.device.lastLight.Direction.x == -.5f && f.device.lastLight.Diffuse.b == (applied ? 10.f : 0.f),
                    "device light publication lost independent fields");
            };
            check(true);
            for (bool redo : {false, true}) {
                Check(f.history.History(redo) == MMS_OK, "light history replay");
                PublishBoundHistoryEffects(*f.app, f.history, f.history.LastPublicationEffects(),
                    f.history.LastPublicationRequiresPhysicsReset());
                check(redo);
            }
            SetWindowTextA(edit[0], "pending input"); SendMessageW(edit[0], EM_SETMODIFY, TRUE, 0);
            RefreshBoundPoseReadout(*f.app); char text[64]{}; GetWindowTextA(edit[0], text, sizeof(text));
            Check(std::strcmp(text, "pending input") == 0, "history readout overwrote pending light text");
            std::cout << "PASS real manifestless light callback, device fields, UI and history replay\n"; return 0;
        }
        if (mode == L"morph-ui") {
            INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
            Check(InitCommonControlsEx(&controls) != FALSE, "morph trackbar initialization");
            f.app->CameraMode() = 0; f.app->SelectedModelSlot() = 1; f.model->selectedBone = -1;
            for (auto& selected : f.model->selectedMorphs) selected = -1;
            f.model->selectedMorphs[0] = 1;
            const auto edit = CreateWindowW(L"EDIT", L"0", WS_CHILD, 0, 0, 90, 20, f.window,
                reinterpret_cast<HMENU>(INT_PTR(506)), GetModuleHandleW(nullptr), nullptr);
            const auto slider = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD, 0, 0, 90, 20, f.window,
                reinterpret_cast<HMENU>(INT_PTR(505)), GetModuleHandleW(nullptr), nullptr);
            Check(edit && slider, "morph readout controls");
            SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
            Check(SendMessageW(f.window, WM_APP + 0x514, 0, 0) == 0x703 && f.morphs[1].value == .53f &&
                  f.history.UndoCount() == 1 && !f.app->PhysicsResetPending(), "weight-only actual callback publication");
            char text[64]{}; GetWindowTextA(edit, text, sizeof(text));
            Check(std::strcmp(text, "0.5300") == 0 && SendMessageW(slider, TBM_GETPOS, 0, 0) == 53,
                "callback did not refresh morph text and exact slider tick");
            for (bool redo : {false, true}) {
                Check(f.history.History(redo) == MMS_OK, "morph readout history replay");
                PublishBoundHistoryEffects(*f.app, f.history, f.history.LastPublicationEffects(),
                    f.history.LastPublicationRequiresPhysicsReset());
                GetWindowTextA(edit, text, sizeof(text));
                Check(std::strcmp(text, redo ? "0.5300" : "0.0000") == 0 &&
                      SendMessageW(slider, TBM_GETPOS, 0, 0) == (redo ? 53 : 0), "replayed morph readout is stale");
            }
            SetWindowTextA(edit, "pending input"); SendMessageW(edit, EM_SETMODIFY, TRUE, 0);
            RefreshBoundPoseReadout(*f.app); GetWindowTextA(edit, text, sizeof(text));
            Check(std::strcmp(text, "pending input") == 0, "history readout overwrote uncommitted morph text");
            std::cout << "PASS real manifestless morph callback, exact slider tick and history readout\n"; return 0;
        }
        if (mode.rfind(L"effect-", 0) == 0) {
            Effect effect;
            if (mode == L"effect-worker") {
                f.app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
                f.app->GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) = 1;
            } else if (mode == L"effect-selection" || mode == L"effect-marquee") {
                // Establish the unselected scene before the DLL installs its
                // Effect callback and takes its initial worker snapshot.
                f.app->SidebarWidth() = 600;
                auto* light = f.app->LightKeys();
                light[0].next = 1;
                light[1].frame = 4;
            }
            const bool trackCallbacks = mode == L"effect-rows" || mode == L"effect-members";
            const int callbackMode = trackCallbacks ? 10 : mode == L"effect-throw" ? 2 : mode == L"effect-window" ? 3 :
                mode == L"effect-unsupported" ? 4 : mode == L"effect-stop" ? 5 : mode == L"effect-recursive" ? 7 :
                mode == L"effect-window-stop" ? 9 : 1;
            Check(SendMessageW(f.window, installEffect, callbackMode, reinterpret_cast<LPARAM>(effect.Get())) == 0x702,
                "reference HookEffectGetDesc installation");
            D3DXEFFECT_DESC description{};
            HRESULT result = E_FAIL;
            if (mode == L"effect-selection") {
                auto& app = *f.app;
                auto* light = app.LightKeys();
                const auto scene = app.SceneGeneration(), revision = app.SceneRevision();
                const auto frame = app.CurrentFrame();
                const auto stable = [&] {
                    return app.SceneGeneration() == scene && app.SceneRevision() == revision &&
                           app.CurrentFrame() == frame && app.CameraMode() && app.SidebarWidth() == 600 &&
                           !app.TimelineStartFrame() && !app.DisplayObjectListScrollPosition() &&
                           !app.SelectionBoxAnchorX() && !app.SelectionBoxAnchorY() &&
                           !app.SelectionBoxDragging() && !negative_frames::NativeDragOffset(&app);
                };
                struct Audit {
                    legacy_dispatch_audit::Sample* previous = legacy_dispatch_audit::current;
                    ~Audit() { legacy_dispatch_audit::current = previous; }
                } audit;
                legacy_dispatch_audit::Sample sample{};
                legacy_dispatch_audit::current = &sample;
                SendMessageW(f.window, WM_NULL, 0, 0);
                Check(stable() && !light[0].selected && !light[1].selected && !sample.workerSnapshots,
                      "idle worker selection fixture changed before the native command");
                CmdFileMenu(&app, f.window, 238, 0);
                SendMessageW(f.window, WM_NULL, 0, 0);
                const auto onSelect = sample.workerSnapshots;
                SendMessageW(f.window, WM_NULL, 0, 0);
                Check(stable() && light[0].selected && light[1].selected && sample.workerSnapshots == onSelect,
                      "select all lights must leave timeline coordinates unchanged and then stay idle");
                WorkerSelection observed;
                std::thread worker([&] {
                    recordingSelection = &observed;
                    result = effect.Get()->GetDesc(&description);
                    recordingSelection = nullptr;
                });
                // The DLL will edit its private view and retire on return. Hold
                // its only callback open while a second native operation runs.
                std::unique_lock lock(observed.mutex);
                const bool entered = observed.wake.wait_for(lock, std::chrono::seconds(10), [&] { return observed.entered; });
                lock.unlock();
                ClearGlobalFrameSelection(&app);
                SendMessageW(f.window, WM_NULL, 0, 0);
                const auto onClear = sample.workerSnapshots;
                SendMessageW(f.window, WM_NULL, 0, 0);
                lock.lock();
                observed.published = true;
                lock.unlock();
                observed.wake.notify_one();
                worker.join();
                std::printf("Selection snapshots select=%u clear=%u worker=%u held=%u\n",
                            onSelect, onClear, observed.before, observed.after);
                Check(entered && observed.resumed && observed.before == 7 && observed.after == observed.before &&
                      stable() && !light[0].selected && !light[1].selected && onSelect == 1 && onClear == 2 &&
                      sample.workerSnapshots == onClear,
                      "worker missed a selection-only publication or changed its active private snapshot");
            } else if (trackCallbacks) {
#include "legacy_worker_rows_checks.inc"
            } else if (mode == L"effect-marquee") {
#include "legacy_worker_marquee_checks.inc"
            } else if (mode == L"effect-worker") {
                // All of these transitions leave the scene and playhead stamps
                // alone. Each new mapping should publish once, then stay idle.
                auto& app = *f.app;
                const auto scene = app.SceneGeneration(), revision = app.SceneRevision();
                const auto frame = app.CurrentFrame();
                struct Cleanup {
                    MMDApp& app;
                    legacy_dispatch_audit::Sample* previous = legacy_dispatch_audit::current;
                    MMDApp* previousApp = g_Block;
                    ~Cleanup() {
                        legacy_dispatch_audit::current = previous;
                        negative_frames::Reset(&app);
                        g_Block = previousApp;
                    }
                } cleanup{app};
                g_Block = &app;
                for (int i = 0; i < 2; ++i) {
                    const int slot = i ? 254 : 2;
                    auto& item = f.workerItems[i];
                    item.parentModel = -1;
                    item.order = uint8_t(1-i);
                    item.scale = item.opacity = 1;
                    app.AccessorySlot(slot) = &item;
                    auto* pool = app.AccessoryKeys(slot) = mdl::KeyPoolCreate<mdl::AccessoryKey>(2);
                    pool[0].parentModel = -1;
                    pool[0].scale = pool[0].opacity = 1;
                    pool[1] = pool[0];
                    pool[0].next = 1;
                    pool[1].frame = i ? 4 : 8;
                }
                app.AccessoryTrackCursor(254) = 1;
                app.AccessoryTrackActive(254) = 1;
                f.renderer->screenWidth = 900;
                f.renderer->screenHeight = 700;
                legacy_dispatch_audit::Sample sample{};
                legacy_dispatch_audit::current = &sample;
                const auto changed = [&](const char* label, bool publishRows = false) {
                    const auto count = sample.workerSnapshots;
                    if (publishRows) PostLanguageSweep(&app);
                    SendMessageW(f.window, WM_NULL, 0, 0);
                    Check(sample.workerSnapshots == count + 1, label);
                    SendMessageW(f.window, WM_NULL, 0, 0);
                    Check(sample.workerSnapshots == count + 1, "unchanged timeline recopied the worker scene");
                };
                auto* keys = app.CameraKeys();
                keys[0].parentModel = -1;
                keys[0].fov = 45;
                keys[1] = keys[0];
                keys[1].frame = 4;
                keys[1].selected = 1;
                keys[0].next = 1;
                app.SidebarWidth() = 600;
                changed("worker missed a change in timeline columns", true);
                app.TimelineStartFrame() = 2;
                changed("worker missed same-frame horizontal scrolling");
                app.DisplayObjectListScrollPosition() = 1;
                changed("worker missed same-frame list scrolling", true);
                std::swap(f.workerItems[0].order, f.workerItems[1].order);
                changed("worker missed same-frame accessory reordering", true);
                const auto mapping = timeline_rows::Current(&app)->revision;
                app.SelectedAccessorySlot() = 254;
                f.workerItems[1].rowSelected = 1;
                changed("worker missed a change in selected accessory and row marks", true);
                Check(timeline_rows::Current(&app)->revision == mapping,
                      "accessory row marks changed the geometry revision");
                app.SelectionBoxDragging() = app.TimelineSelectionChanged() = 1;
                changed("worker missed a key press");
                app.SelectionBoxAnchorX() = 113;
                changed("worker missed a horizontal anchor change while held");
                app.SelectionBoxAnchorY() = 64;
                changed("worker missed a vertical anchor change while held");
                app.SelectionBoxDragging() = app.TimelineSelectionChanged() = 0;
                changed("worker retained the preceding drag list after release");
                app.SelectionBoxDragging() = app.TimelineSelectionChanged() = 1;
                negative_frames::BeginDrag(&app);
                changed("worker missed a second drag at the same anchor");
                negative_frames::Drag(&app, 2);
                Check(negative_frames::NativeDragOffset(&app) == 2 && keys[1].frame == 4,
                      "prepare a private same-frame camera preview");
                changed("worker missed the preview delta during a stationary press");
                // Flip one mark at a time without invalidating the timeline or ending the preview.
                const auto beforeRows = sample.workerSnapshots;
                app.GlobalTrackSelected(GlobalTimelineTrack::Camera) = 0;
                changed("worker missed clearing only the camera row");
                app.GlobalTrackSelected(GlobalTimelineTrack::Light) = 1;
                changed("worker missed selecting only the light row");
                app.GlobalTrackSelected(GlobalTimelineTrack::SelfShadow) = 0;
                changed("worker missed clearing only the self-shadow row");
                app.GlobalTrackSelected(GlobalTimelineTrack::Gravity) = 1;
                changed("worker missed selecting only the gravity row");
                legacy_dispatch_audit::current = cleanup.previous;
                WorkerTimeline observed;
                std::thread worker([&] {
                    recordingTimeline = &observed;
                    result = effect.Get()->GetDesc(&description);
                    recordingTimeline = nullptr;
                });
                worker.join();
                std::printf("Global row snapshots changes=%u worker=%d%d%d%d\n", sample.workerSnapshots - beforeRows,
                            observed.globalRows[0], observed.globalRows[1], observed.globalRows[2], observed.globalRows[3]);
                Check(sample.workerSnapshots == beforeRows + 4 &&
                      observed.globalRows == std::array<unsigned char, 4>{0, 1, 0, 1},
                      "worker must see the four row changes independently of the selected camera key");
                Check(observed.firstFrame == 2 && observed.listScroll == 1 && observed.dragging &&
                      observed.accessorySlot == 254 && observed.accessoryCount == 3 && observed.rowMark &&
                      observed.accessoryHit == 1 && observed.accessoryCursor == 1 && observed.accessoryActive == 1 &&
                      observed.anchor[0] == 113 && observed.anchor[1] == 64 &&
                      observed.oldHit == -1 && observed.previewHit == 1 &&
                      app.SceneGeneration() == scene && app.SceneRevision() == revision &&
                      app.CurrentFrame() == frame && keys[1].frame == 4,
                      "worker must see only the scrolled preview without moving the committed camera key");
            } else {
                if (mode == L"effect-busy") f.app->sceneRecoveryPending = true;
                result = effect.Get()->GetDesc(&description);
                f.app->sceneRecoveryPending = false;
            }
            Check(result == (mode == L"effect-throw" ? E_FAIL : S_OK), "effect native return preserved");
            if (mode == L"effect-worker" || mode == L"effect-selection" ||
                mode == L"effect-rows" || mode == L"effect-members" || mode == L"effect-marquee") {
                const int callbacks = trackCallbacks ? 2 : 1;
                Check(events[10] == 1 && !events[4] && originalDescriptions == callbacks && description.Techniques == 9 &&
                      f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.dirty[0] == 0 &&
                      f.morphs[1].value == 0 && !f.app->SceneModified() && !f.history.UndoCount() && !f.history.RedoCount(),
                      "worker effect edit reached the private callback but escaped into live scene/history");
                DrainEffectRetirement(f.window);
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll") &&
                      effect.Get()->GetDesc(&description) == S_OK && originalDescriptions == callbacks + 1 && events[10] == 1,
                      "rejected worker write did not retire the plugin and restore the native method");
            } else if (mode == L"effect-busy") {
                Check(!events[10] && !events[4] && originalDescriptions == 1 && description.Techniques == 9 &&
                      f.app->CameraPositionX() == 1 && !f.history.UndoCount(), "unavailable scene did not forward original effect body");
                Check(effect.Get()->GetDesc(&description) == S_OK && events[10] == 1 && f.app->CameraPositionX() == 4 &&
                      f.history.UndoCount() == 1, "transient scene refusal incorrectly retired plugin");
            } else if (mode == L"effect-throw" || mode == L"effect-unsupported" || mode == L"effect-stop" || mode == L"effect-window-stop") {
                Check(events[10] == 1 && !events[4] && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                      f.morphs[1].value == 0 && !f.history.UndoCount(), "failed effect call published scene or destroyed its executing object");
                if (mode == L"effect-stop" || mode == L"effect-window-stop") Check(stoppedFrameAlive, "stop destroyed active effect frame");
                DrainEffectRetirement(f.window);
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll") &&
                      effect.Get()->GetDesc(&description) == S_OK, "effect frame failed to drain and restore native vtable");
            } else {
                const bool nested = mode == L"effect-window" || mode == L"effect-recursive";
                Check(events[10] == (mode == L"effect-recursive" ? 2 : 1) && description.Techniques == 9 &&
                      f.app->CameraPositionX() == (nested ? 7.f : 4.f) && f.bones[0].trans[0] == (nested ? 4.f : 2.f) &&
                      f.morphs[1].value == (nested ? .5f : .25f) && f.history.UndoCount() == 1, "effect scene did not publish one atomic mixed edit");
                if (nested) Check(nestedStayedPrivate, "nested effect scene published before outer return");
                legacy_mmd_plugin::Stop();
                Check(!GetModuleHandleW(L"candidate.dll") && effect.Get()->GetDesc(&description) == S_OK &&
                      f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                      f.morphs[1].value == 0 && f.history.History(true) == MMS_OK && f.app->CameraPositionX() == (nested ? 7.f : 4.f) &&
                      f.morphs[1].value == (nested ? .5f : .25f),
                      "effect history did not survive unload");
            }
            std::cout << "PASS real manifestless HookEffect scene boundary and lifetime\n"; return 0;
        }
        if (mode == L"normal" || mode == L"nested" || mode == L"explicit" || mode == L"stop-throw" || mode == L"reload" || mode == L"cached") {
            if (mode == L"explicit") Check(f.history.SetMode(SharedHistory::RecordingMode::ExplicitOnly) == MMS_OK, "explicit-only host history");
            const auto result = mode == L"explicit" ? SendMessageW(f.window, WM_COMMAND, command, 0) :
                SendMessageW(f.window, probe, mode == L"nested" ? 3 : mode == L"cached" ? 6 : 1, 0);
            float x = mode == L"nested" ? 7.f : 4.f, bone = mode == L"nested" ? 4.f : 2.f;
            Check(result == 0x701 && f.app->CameraPositionX() == x && f.bones[0].trans[0] == bone && f.dirty[0] == 1 &&
                  f.history.UndoCount() == 1, "host callback did not commit a single mixed edit");
            Check(f.morphs[1].value == (mode == L"cached" ? 0.f : mode == L"nested" ? .5f : .25f), "window morph weight did not join mixed edit");
            if (mode == L"nested") Check(nestedStayedPrivate, "nested callback published before outer return");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                  f.dirty[0] == 0 && f.morphs[1].value == 0 && SendMessageW(f.window, probe, 0, 0) == 100 && f.history.RedoCount() == 1,
                  "actual getter did not reconcile undo without losing redo");
            Check(f.history.History(true) == MMS_OK && SendMessageW(f.window, probe, 0, 0) == LRESULT(x * 100), "getter redo refresh");
            float undoX = 1;
            if (mode == L"reload") {
                // Project replacement resets the old journal before publishing
                // a new scene generation; it must not replay old-scene deltas.
                Check(f.history.Reset() == MMS_OK, "scene replacement journal reset");
                f.app->AdvanceSceneGeneration();
                Check(SendMessageW(f.window, probe, 0, 0) == LRESULT(x * 100), "getter scene replacement refresh");
                undoX = x; x += 3;
                Check(SendMessageW(f.window, probe, 1, 0) == 0x701 && f.app->CameraPositionX() == x && f.history.UndoCount() == 1,
                      "new scene edit did not use replacement journal");
            }
            if (mode == L"stop-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_STOP_THROW", L"1");
            legacy_mmd_plugin::Stop();
            Check(events[4] == 1 && events[5] == (mode == L"stop-throw" ? 0 : 1) && f.app->CameraPositionX() == x,
                  "stop/destructor private writes escaped cancellation");
            if (mode == L"stop-throw") {
                const auto module = GetModuleHandleW(L"candidate.dll");
                const auto read = reinterpret_cast<float(*)()>(GetProcAddress(module, "CachedSceneValue"));
                Check(module && read && read() == x, "failed teardown did not retain cached owned storage");
            } else Check(!GetModuleHandleW(L"candidate.dll"), "drained module remained loaded");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == undoX, "plugin unload invalidated undo");
        } else if (mode == L"throw" || mode == L"unsupported" || mode == L"stop") {
            SendMessageW(f.window, probe, mode == L"throw" ? 2 : mode == L"unsupported" ? 4 : 5, 0);
            Check(f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.dirty[0] == 0 &&
                  f.morphs[1].value == 0 && f.history.UndoCount() == 0 && events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                  "failed/stopped callback published partial state or unloaded before draining");
            if (mode == L"stop") Check(stoppedFrameAlive, "nested stop destroyed executing plugin");
        } else if (mode == L"device") {
            Check(legacy_mmd_plugin::BeginScene(&f.device) == S_OK && events[8] == 1 && f.app->CameraPositionX() == 6 &&
                  f.history.UndoCount() == 1, "device callback getter transaction");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1, "device callback undo");
        } else throw std::runtime_error("unknown mode");
        Check(!errors, "unexpected load error dialog");
        std::cout << "PASS real manifestless scene getter dispatch, common history and lifecycle\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
