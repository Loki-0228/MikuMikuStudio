#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/legacy_effect_callbacks.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "../../src/plugins/history_runtime.hpp"
#include "../../src/plugins/native_pose_scope.hpp"
#include "legacy_callback_worker_scene.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include <d3dx9.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace mikumikustudio;
using namespace mikumikustudio::legacy_mmd_plugin;
namespace {
std::vector<int> events;
std::wstring mode;
EffectFileArguments replacement{}, observedPre{}, observedPost{};
bool realCompiler = false, extendedCompiler = false;
std::atomic<bool> methodEntered{false}, methodResume{false}, methodTimedOut{false};
std::atomic<DWORD> methodThread{};
std::atomic<bool> methodReadScene{};
ReadWorkerScene readWorkerScene = nullptr;
using SetSceneCamera = bool(__cdecl*)(float);
SetSceneCamera setSceneCamera = nullptr;
struct CameraEdit {
    float value{};
    bool fromWindow{}, wrote{};
    unsigned calls{};
    WorkerSceneSample before{}, after{};
    void Apply() {
        ++calls;
        readWorkerScene(&before, false);
        wrote = setSceneCamera(value);
        readWorkerScene(&after, false);
    }
};
thread_local CameraEdit* cameraEdit = nullptr;
struct WorkerObservation {
    WorkerSceneSample outsideBefore{}, before{}, nested{}, after{}, outsideAfter{};
    std::atomic<bool> entered{false}, resume{false};
    bool inNested{}, hold{}, write{}, timedOut{};
    DWORD thread{}, callbackThread{};
    unsigned callbacks{}, nestedCallbacks{};
    HRESULT result = E_FAIL, nestedResult = E_FAIL;
};
struct ParkedWorkers {
    WorkerObservation first, second;
    std::thread a, b;
    void Release() {
        first.resume.store(true); second.resume.store(true);
        if (a.joinable()) a.join();
        if (b.joinable()) b.join();
    }
    ~ParkedWorkers() { Release(); }
};
thread_local WorkerObservation* observing = nullptr;
bool WaitFlag(const std::atomic<bool>& ready, DWORD timeout = 6000) {
    const auto deadline = GetTickCount64() + timeout;
    while (!ready.load() && GetTickCount64() < deadline) Sleep(1);
    return ready.load();
}
bool SameAddresses(const WorkerSceneSample& a, const WorkerSceneSample& b) {
    return a.root == b.root && a.model == b.model && a.bones == b.bones &&
        a.keys == b.keys && a.accessory == b.accessory;
}
bool HasValues(const WorkerSceneSample& a, int frame, float bone, float key, bool expectMesh, float camera = 12.5f) {
    return a.root && a.model && a.bones && a.keys && a.accessory && (expectMesh ? a.mesh != nullptr : !a.mesh) &&
        a.frame == frame && a.camera == camera && a.bone == bone && a.keyFrame == 8 && a.key == key && !a.spareKeyFrame;
}
bool DistinctAddresses(const WorkerSceneSample& a, const WorkerSceneSample& b) {
    const void* first[]{a.root, a.model, a.bones, a.keys, a.accessory};
    const void* second[]{b.root, b.model, b.bones, b.keys, b.accessory};
    for (const auto address : first)
        if (address && std::find(std::begin(second), std::end(second), address) != std::end(second)) return false;
    return true;
}
void TraceAddresses(const char* label, const WorkerSceneSample& s) {
    std::printf("%s frame=%d root=%p model=%p bones=%p keys=%p accessory=%p mesh=%p\n",
        label, s.frame, s.root, s.model, s.bones, s.keys, s.accessory, s.mesh);
}
void ObserveWorker(ID3DXEffect* effect, WorkerObservation& observation) {
    observing = &observation;
    observation.thread = GetCurrentThreadId();
    readWorkerScene(&observation.outsideBefore, false);
    D3DXEFFECT_DESC desc{};
    observation.result = effect->GetDesc(&desc);
    if (!observation.write) readWorkerScene(&observation.outsideAfter, false);
    observing = nullptr;
}
bool nestedCompile = false, insideNestedCompile = false;
decltype(&D3DXCreateEffectFromFileExW) nestedEntry = nullptr;
HRESULT nestedResult = E_FAIL;
HRESULT observedResult = S_OK;
using FileCompiler = decltype(&D3DXCreateEffectCompilerFromFileW);
FileCompiler originalCompiler = nullptr;
unsigned compilerCalls = 0;
HWND compilerPumpWindow = nullptr;
bool pumpCompilerWindow = false, compileFromWindow = false;
IDirect3DDevice9* windowCompileDevice = nullptr;
HRESULT WINAPI CountCompiler(LPCWSTR path, const D3DXMACRO* macros,
        ID3DXInclude* include, DWORD flags, ID3DXEffectCompiler** effect, ID3DXBuffer** errors) {
    ++compilerCalls;
    if (pumpCompilerWindow) {
        pumpCompilerWindow = false;
        SendMessageW(compilerPumpWindow, WM_USER + 0x71, WPARAM(0x4d4d53), 1);
    }
    return originalCompiler(path, macros, include, flags, effect, errors);
}
int Count(int id) { return int(std::count(events.begin(), events.end(), id)); }
void Check(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); }
void CheckSeparateViews(const WorkerSceneSample& ui, const WorkerSceneSample& worker) {
    if (ui.frame == worker.frame && DistinctAddresses(ui, worker)) return;
    TraceAddresses("UI view", ui);
    TraceAddresses("worker view", worker);
    Check(false, "worker must own independent storage from the UI in the same scene generation");
}
struct IncludeProbe final : ID3DXInclude {
    IDirect3DDevice9* device;
    decltype(&D3DXCreateEffectFromFileExW) compile;
    unsigned opened = 0, closed = 0, included = 0;
    bool good = true, rejectOpen = false;
    const char contents[18] = "float included;\n";
    const char rootContents[64] = "#include \"probe.fxh\"\ntechnique Test { pass P {} }";
    IncludeProbe(IDirect3DDevice9* d, decltype(compile) c) : device(d), compile(c) {}
    void Nested() {
        const int beforePre = Count(90), beforePost = Count(91);
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        const auto hr = compile(device, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &effect, &errors);
        std::printf("include nested hr=%08lX callbacks=%d/%d effect=%d\n", static_cast<unsigned long>(hr),
            Count(90) - beforePre, Count(91) - beforePost, effect != nullptr);
        good &= SUCCEEDED(hr) && effect && effect->GetTechniqueByName("Test") &&
            Count(90) == beforePre + 1 && Count(91) == beforePost + 1;
        if (errors) errors->Release();
        if (effect) effect->Release();
    }
    HRESULT STDMETHODCALLTYPE Open(D3DXINCLUDE_TYPE type, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override {
        ++opened;
        std::printf("include Open kind=%u name=%s parent=%p root=%p\n", unsigned(type), name, parent, rootContents);
        const bool root = std::strcmp(name, "include-outer.fx") == 0;
        if (!root) ++included;
        good &= type == D3DXINC_LOCAL && (root || std::strcmp(name, "probe.fxh") == 0);
        // The compiler's parent pointer can be null or compiler-owned. The
        // proxy must forward it unchanged, not substitute our source pointer.
        Nested();
        if (rejectOpen) { *data = nullptr; *bytes = 0; return E_ACCESSDENIED; }
        *data = root ? rootContents : contents;
        *bytes = UINT(std::strlen(static_cast<const char*>(*data)));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override {
        ++closed;
        good &= data == contents || data == rootContents;
        Nested();
        return S_OK;
    }
};
bool Same(const EffectFileArguments& a, const EffectFileArguments& b) {
    return a.device == b.device && a.filename == b.filename && a.macros == b.macros &&
        a.include == b.include && a.skipConstants == b.skipConstants && a.flags == b.flags &&
        a.pool == b.pool && a.effect == b.effect && a.errors == b.errors;
}

void CreateEffectDevice(HWND window, bool useEx, IDirect3D9*& d3d, IDirect3DDevice9*& device) {
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    const DWORD behavior = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED;
    HRESULT result;
    if (useEx) {
        IDirect3D9Ex* extended = nullptr;
        Check(SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &extended)), "real D3D9Ex factory");
        d3d = extended;
        parameters.BackBufferWidth = 320;
        parameters.BackBufferHeight = 240;
        parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
        parameters.BackBufferCount = 1;
        IDirect3DDevice9Ex* extendedDevice = nullptr;
        result = extended->CreateDeviceEx(0, D3DDEVTYPE_HAL, window, behavior, &parameters, nullptr, &extendedDevice);
        device = extendedDevice;
    } else {
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
        Check(d3d != nullptr, "real D3D9 factory");
        result = d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, behavior, &parameters, &device);
    }
    std::printf("Effect fixture %s=%08lX\n", useEx ? "D3D9Ex CreateDeviceEx" : "D3D9 CreateDevice",
        static_cast<unsigned long>(result));
    Check(SUCCEEDED(result) && device, "real D3D9 device");
}

void CheckLateCompiler(MMDApp& app, IDirect3DDevice9* device, HMODULE& module, bool extendedFirst) {
    constexpr wchar_t dll[] = L"d3dx9_42.dll";
    constexpr wchar_t missing[] = L"missing-late-d3dx42.fx";
    Check(GetFileAttributesW(missing) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
        "late compile requires a missing source that only the callback can redirect");
    std::ofstream("callback-rewrite.fx") << "float unused; technique Test { pass P {} }";
    std::ofstream("late-native.fx") << "technique AfterStop { pass P {} }";
    Check(!GetModuleHandleW(dll), "D3DX42 must be absent immediately before Start");
    Start(&app);
    Check(Count(31) == 1 && !GetModuleHandleW(dll), "ABI4 started with D3DX42 still absent");
    realCompiler = true;
    decltype(&D3DXCreateEffectFromFileW) file = nullptr;
    decltype(&D3DXCreateEffectFromFileExW) extended = nullptr;
    D3DXMACRO macros[]{{"TEST_LATE_COMPILER", "1"}, {nullptr, nullptr}};
    module = LoadLibraryW(dll);
    Check(module != nullptr, "load D3DX42 after ABI4 startup");
    for (int iteration = 0; iteration < 6; ++iteration) {
        const bool active = iteration < 4;
        if (iteration == 4) {
            Stop();
            Check(Count(34) == 1 && !GetModuleHandleW(L"observer.dll"), "late compiler observer unloaded once");
            realCompiler = false;
        }
        extendedCompiler = (iteration % 2 == 0) == extendedFirst;
        ID3DXEffect* output = nullptr;
        ID3DXBuffer* errors = nullptr;
        const EffectFileArguments arguments{device, active ? missing : L"late-native.fx", macros, nullptr,
            nullptr, 0, nullptr, &output, &errors};
        events.clear();
        observedPre = {}; observedPost = {}; observedResult = E_UNEXPECTED;
        HRESULT hr;
        if (extendedCompiler) {
            if (!extended) extended = reinterpret_cast<decltype(extended)>(GetProcAddress(module, "D3DXCreateEffectFromFileExW"));
            Check(extended != nullptr, "late D3DX42 ExW export");
            hr = extended(device, arguments.filename, macros, nullptr, nullptr, 0, nullptr, &output, &errors);
        } else {
            if (!file) file = reinterpret_cast<decltype(file)>(GetProcAddress(module, "D3DXCreateEffectFromFileW"));
            Check(file != nullptr, "late D3DX42 W export");
            hr = file(device, arguments.filename, macros, nullptr, 0, nullptr, &output, &errors);
        }
        const bool usable = output && output->GetTechniqueByName(active ? "Test" : "AfterStop");
        if (errors) errors->Release();
        if (output) output->Release();
        std::printf("late D3DX42 %s call=%d hr=%08lX callbacks=%d/%d usable=%d\n",
            extendedCompiler ? "ExW" : "W", iteration + 1, static_cast<unsigned long>(hr), Count(90), Count(91), usable);
        if (active) {
            Check(Count(90) == 1 && Count(91) == 1 && Same(observedPre, arguments),
                "late D3DX42 entry must deliver the original arguments and one callback pair");
            auto expected = arguments;
            expected.filename = observedPost.filename;
            expected.skipConstants = observedPost.skipConstants;
            Check(Same(expected, observedPost) && expected.filename && std::wcscmp(expected.filename, L"callback-rewrite.fx") == 0 &&
                (extendedCompiler ? expected.skipConstants && std::strcmp(expected.skipConstants, "unused") == 0 : !expected.skipConstants) &&
                observedResult == S_OK && hr == S_FALSE && usable, "late D3DX42 must compile the redirected FX and propagate the post result");
        } else {
            Check(Count(90) == 0 && Count(91) == 0 && hr == S_OK && usable,
                "cached late D3DX42 entry must compile the native FX after the observer unloads");
        }
    }
    std::printf("PASS late D3DX42 %s-first callbacks and native post-stop compilation\n", extendedFirst ? "ExW" : "W");
}

struct AuthoredWorkerScene {
    MMDApp& app;
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    std::uint8_t dirty{}, selected{};
    mdl::AccessoryRecord accessory{};
    std::unique_ptr<ID3DXMesh, void(*)(ID3DXMesh*)> mesh{nullptr, [](ID3DXMesh* item) { item->Release(); }};
    plugins::StorageStore storage;
    plugins::SharedHistory history{storage};
    std::unique_ptr<plugins::NativePoseTestBinding> migrated;
    AuthoredWorkerScene(MMDApp& owner, IDirect3DDevice9* device, bool bindHistory) : app(owner) {
        auto createMesh = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(
            GetProcAddress(GetModuleHandleW(L"d3dx9_43.dll"), "D3DXCreateMeshFVF"));
        ID3DXMesh* triangle = nullptr;
        Check(createMesh && SUCCEEDED(createMesh(1, 3, D3DXMESH_SYSTEMMEM, D3DFVF_XYZ, device, &triangle)) && triangle,
            "create native accessory mesh");
        mesh.reset(triangle);
        const float vertices[9]{0, 0, 0, 1, 0, 0, 0, 1, 0};
        const WORD indices[3]{0, 1, 2};
        void* data = nullptr;
        DWORD* attributes = nullptr;
        Check(SUCCEEDED(mesh->LockVertexBuffer(0, &data)), "lock mesh vertices");
        std::memcpy(data, vertices, sizeof(vertices));
        Check(SUCCEEDED(mesh->UnlockVertexBuffer()) && SUCCEEDED(mesh->LockIndexBuffer(0, &data)), "lock mesh indices");
        std::memcpy(data, indices, sizeof(indices));
        Check(SUCCEEDED(mesh->UnlockIndexBuffer()) && SUCCEEDED(mesh->LockAttributeBuffer(0, &attributes)), "lock mesh face");
        attributes[0] = 0;
        Check(SUCCEEDED(mesh->UnlockAttributeBuffer()), "unlock mesh face");
        accessory.mesh = mesh.get(); accessory.scale = 1;
        model->boneCount = 1; model->boneTable = &bone;
        model->bonePhysicsState = &dirty; model->boneSelection = &selected;
        bone.parent = -1; bone.tailBone = -1; bone.rotQuat[3] = 1;
        if (bindHistory) migrated = std::make_unique<plugins::NativePoseTestBinding>(app, history);
        ReplaceKeys(6.5f, 7.5f);
        app.ModelSlot(1) = reinterpret_cast<unsigned char*>(model.get());
        app.AccessorySlot(1) = &accessory;
        app.AccessoryKeys(1) = mdl::KeyPoolCreate<mdl::AccessoryKey>(2);
        Check(app.AccessoryKeys(1) != nullptr, "create the accessory timeline root for the published row");
        app.AccessoryKeys(1)[0].parentModel = -1;
        app.SidebarWidth() = 240;
        app.CurrentFrame() = 37; app.CameraPositionX() = 12.5f;
        app.CameraMode() = 1; app.CameraParentModel() = -1; app.CameraParentBone() = -1;
        app.CameraDistance() = -20;
        app.CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
        Check(app.CameraKeys() != nullptr, "create real camera track for callback history");
    }
    void ReplaceKeys(float position, float keyPosition) {
        auto* keys = mdl::BoneKeyPoolCreate(4);
        Check(keys != nullptr, "create four-slot native bone key pool");
        keys[0].next = 1; keys[0].rotation[3] = 1;
        keys[1].frame = 8; keys[1].position[0] = keyPosition; keys[1].rotation[3] = 1;
        // Free native slots may contain stale bytes. A snapshot must expose
        // accessible zeroed capacity to the plugin without reading this value.
        keys[3].frame = 917;
        auto* previous = model->boneKeys;
        model->boneKeys = keys; bone.trans[0] = position;
        if (previous) mdl::BoneKeyPoolDestroy(previous);
    }
    ~AuthoredWorkerScene() {
        Stop();
        history.Reset(); history.Collect();
        mdl::KeyPoolDestroy(app.CameraKeys());
        app.CameraKeys() = nullptr;
        mdl::KeyPoolDestroy(app.AccessoryKeys(1));
        app.AccessoryKeys(1) = nullptr;
        app.ModelSlot(1) = nullptr;
        app.AccessorySlot(1) = nullptr;
        plugins::ForgetSceneObject(model.get());
        plugins::ForgetSceneObject(&accessory);
        mdl::BoneKeyPoolDestroy(model->boneKeys);
    }
};

float CheckImmediateCameraPublication(ID3DXEffect* effect, AuthoredWorkerScene& scene, bool fromWindow, float value) {
    auto& app = scene.app;
    const float before = app.CameraPositionX();
    const auto undos = scene.history.UndoCount(), redos = scene.history.RedoCount();
    const auto revision = app.SceneRevision();
    const auto dirty = static_cast<std::uint8_t>(app.SceneModified());
    const bool migrated = scene.migrated != nullptr;
    ParkedWorkers parked;
    auto& old = parked.first;
    old.hold = true;
    parked.a = std::thread([&] { ObserveWorker(effect, old); });
    const bool ready = WaitFlag(old.entered);
    CameraEdit edit;
    edit.value = value; edit.fromWindow = fromWindow;
    WorkerObservation ui, next;
    LRESULT handled = 0;
    if (ready) {
        cameraEdit = &edit;
        if (fromWindow) handled = SendMessageW(app.MainWindow(), WM_USER + 0x71, WPARAM(0x4d4d53), 1);
        else ObserveWorker(effect, ui);
        cameraEdit = nullptr;
        // No message pumping, host GetDesc, or frame change may publish in
        // the gap between the completed UI edit and this new worker callback.
        std::thread immediate([&] { ObserveWorker(effect, next); });
        immediate.join();
    }
    parked.Release();
    const float expected = migrated ? value : before;
    Check(ready && !old.timedOut && old.callbacks == 1 && edit.calls == 1 && edit.wrote &&
        (fromWindow ? handled == LRESULT(0x123456789abcdefLL) : (ui.callbacks == 1 && ui.result == S_OK)) &&
        edit.before.camera == before && edit.after.camera == value && edit.before.root == edit.after.root,
        "real UI callback must edit its camera view exactly once while an older worker is inside GetDesc");
    Check(HasValues(old.before, 44, 18.5f, 19.5f, false, before) &&
        HasValues(old.after, 44, 18.5f, 19.5f, false, before) && SameAddresses(old.before, old.after) &&
        next.callbacks == 1 && next.result == S_OK && HasValues(next.before, 44, 18.5f, 19.5f, false, expected) &&
        DistinctAddresses(old.before, next.before) && app.CameraPositionX() == expected &&
        scene.history.UndoCount() == undos + (migrated ? 1 : 0) && scene.history.RedoCount() == redos &&
        (migrated || (app.SceneRevision() == revision && app.SceneModified() == dirty)),
        "next worker must immediately see the committed camera, old worker must retain its snapshot, private UI writes stay private");
    std::printf("PASS immediate camera publication %s (%s), old=%.2f next=%.2f undo=%zu\n",
        fromWindow ? "WndProc" : "GetDesc", migrated ? "migrated" : "ordinary", old.after.camera, next.before.camera,
        scene.history.UndoCount());
    return expected;
}

// Native services can queue more UI updates on each paint. This synthetic
// host only needs to service the legacy worker's posted retirement request.
void DrainWorkerRetirement(HWND window) {
    const UINT wake = RegisterWindowMessageW(L"MMS.LegacyEffectHooks.Retire.v1");
    Check(wake != 0, "register retirement message");
    MSG message{};
    while (IsWindow(window) && PeekMessageW(&message, window, wake, wake, PM_REMOVE))
        DispatchMessageW(&message);
}

void CheckWorkerScene(MMDApp& app, IDirect3DDevice9* device, decltype(nestedEntry) compile, bool migrated) {
    AuthoredWorkerScene scene(app, device, migrated);
    app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Camera);
    // Accessory key visibility requires a published list for each project.
    PostLanguageSweep(&app);
    Start(&app);
    ID3DXEffect* raw = nullptr;
    Check(SUCCEEDED(compile(device, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &raw, nullptr)) && raw,
        "create real Effect for worker getter");
    std::unique_ptr<ID3DXEffect, void(*)(ID3DXEffect*)> effect(raw, [](ID3DXEffect* item) { item->Release(); });
    const auto module = GetModuleHandleW(L"observer.dll");
    const auto install = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*, int)>(GetProcAddress(module, "MMSFixtureHookEffect"));
    readWorkerScene = reinterpret_cast<ReadWorkerScene>(GetProcAddress(module, "MMSFixtureReadWorkerScene"));
    setSceneCamera = reinterpret_cast<SetSceneCamera>(GetProcAddress(module, "MMSFixtureSetSceneCamera"));
    Check(readWorkerScene && setSceneCamera && install && install(raw, 7), "install real worker scene callback");
    WorkerObservation ui;
    ObserveWorker(raw, ui);
    Check(ui.callbacks == 1 && HasValues(ui.before, 37, 6.5f, 7.5f, migrated), "UI reference getter reads authored model and key pool");

    WorkerObservation updated, repeated, renewed, currentUi;
    ParkedWorkers workers;
    auto& first = workers.first;
    auto& second = workers.second;
    first.hold = second.hold = true;
    workers.a = std::thread([&] { ObserveWorker(raw, first); ObserveWorker(raw, renewed); });
    workers.b = std::thread([&] { ObserveWorker(raw, second); });
    const bool paired = WaitFlag(first.entered) && WaitFlag(second.entered);
    if (paired) {
        CheckSeparateViews(ui.before, first.before);
        CheckSeparateViews(ui.before, second.before);
        // Destroy the old native pool and republish a different scene while
        // both workers have already followed their getter into the old pool.
        scene.ReplaceKeys(18.5f, 19.5f);
        app.CurrentFrame() = 44;
        app.AdvanceSceneGeneration();
        PostLanguageSweep(&app);
        ObserveWorker(raw, currentUi);
        std::thread c([&] { ObserveWorker(raw, updated); ObserveWorker(raw, repeated); });
        c.join();
    }
    workers.Release();
    Check(paired && !first.timedOut && !second.timedOut && updated.thread && currentUi.callbacks == 1,
        "two workers and an independent UI callback progress while the original scene is replaced");
    for (const auto* entry : {&first, &second, &updated, &repeated, &renewed}) {
        const bool old = entry == &first || entry == &second;
        Check(entry->callbacks == 1 && entry->nestedCallbacks == 1 && entry->thread == entry->callbackThread &&
            entry->thread != GetCurrentThreadId() && SUCCEEDED(entry->result) && SUCCEEDED(entry->nestedResult) &&
            !entry->outsideBefore.root && !entry->outsideAfter.root,
            "reference getter lease is restricted to a real worker method invocation");
        for (const auto* sample : {&entry->before, &entry->nested, &entry->after})
            Check(HasValues(*sample, old ? 37 : 44, old ? 6.5f : 18.5f, old ? 7.5f : 19.5f, false) &&
                SameAddresses(entry->before, *sample), "recursive worker getter retained its CPU graph and original values");
        // Previous-generation UI allocations may be reused by this worker
        // once the old UI graph is released. Compare with the UI it overlapped.
        if (!old) CheckSeparateViews(currentUi.before, entry->before);
    }
    Check(DistinctAddresses(first.before, second.before) && DistinctAddresses(first.before, updated.before) &&
        DistinctAddresses(second.before, updated.before), "simultaneous workers own independent data");
    Check(renewed.thread == first.thread && renewed.before.root == first.before.root &&
        repeated.thread == updated.thread && SameAddresses(repeated.before, updated.before),
        "worker preserves the root across generations and nested pointers across calls in one generation");
    const auto revision = app.SceneRevision();
    WorkerObservation steady, rows, draft, uiDraft;
    std::atomic<bool> readyForRows{}, publishedRows{}, readyForDraft{}, publishedDraft{};
    std::thread sameFrame([&] {
        ObserveWorker(raw, steady);
        readyForRows.store(true);
        if (WaitFlag(publishedRows)) ObserveWorker(raw, rows);
        readyForDraft.store(true);
        if (WaitFlag(publishedDraft)) ObserveWorker(raw, draft);
    });
    const bool rowReady = WaitFlag(readyForRows);
    if (rowReady) {
        app.SelectGlobalTimelineTrack(GlobalTimelineTrack::Light);
        app.GlobalTrackSelected(GlobalTimelineTrack::Gravity) = 0xff;
        SendMessageW(app.MainWindow(), WM_NULL, 0, 0);
    }
    publishedRows.store(true);
    const bool ready = WaitFlag(readyForDraft);
    if (ready) {
        app.CameraPositionX() = 13.25f;
        ObserveWorker(raw, uiDraft);
    }
    publishedDraft.store(true);
    sameFrame.join();
    Check(rowReady && rows.callbacks == 1 && rows.nestedCallbacks == 1 && steady.thread == rows.thread &&
        steady.before.globalRows == 1 && steady.after.globalRows == 1 && rows.before.globalRows == 10 &&
        rows.nested.globalRows == 10 && rows.after.globalRows == 10 && draft.before.globalRows == 10 &&
        SameAddresses(steady.before, rows.before) && SameAddresses(rows.before, rows.nested) &&
        HasValues(rows.before, 44, 18.5f, 19.5f, false) && app.GlobalTrackSelected(GlobalTimelineTrack::Gravity) == 0xff,
        "a retained worker view must see row changes without a frame advance or a UI Effect callback");
    std::puts("Same-frame rows PASS: 1 -> 10, nested lease retained");
    Check(ready && app.SceneRevision() == revision && uiDraft.callbacks == 1 &&
        HasValues(steady.before, 44, 18.5f, 19.5f, false) && HasValues(draft.before, 44, 18.5f, 19.5f, false, 13.25f) &&
        SameAddresses(steady.before, draft.before), "same-frame UI edit was invisible in the next worker callback");
    CheckImmediateCameraPublication(raw, scene, true, 24.5f);
    const auto expectedCamera = CheckImmediateCameraPublication(raw, scene, false, 26.75f);
    const auto committedRevision = app.SceneRevision();
    const auto dirty = static_cast<std::uint8_t>(app.SceneModified());
    const auto undoCount = scene.history.UndoCount(), redoCount = scene.history.RedoCount();
    events.clear();
    WorkerObservation writer;
    writer.write = true;
    std::thread write([&] { ObserveWorker(raw, writer); });
    write.join();
    Check(writer.callbacks == 1 && writer.result == S_OK && HasValues(writer.before, 44, 18.5f, 19.5f, false, expectedCamera) &&
        app.CameraPositionX() == expectedCamera && scene.bone.trans[0] == 18.5f && scene.model->boneKeys[1].position[0] == 19.5f &&
        scene.model->boneKeys[3].frame == 917 && !scene.dirty && app.SceneRevision() == committedRevision && app.SceneModified() == dirty &&
        scene.history.UndoCount() == undoCount && scene.history.RedoCount() == redoCount,
        "worker write leaked into scene, allocated or spare keys, dirty flag, revision or history");
    DrainWorkerRetirement(app.MainWindow());
    Check(Count(34) == 1 && !GetModuleHandleW(L"observer.dll"), "worker mirror write did not retire and unload its owner");
    readWorkerScene = nullptr;
    setSceneCamera = nullptr;
    D3DXEFFECT_DESC original{};
    HRESULT restored = E_FAIL;
    std::thread afterUnload([&] { restored = raw->GetDesc(&original); });
    afterUnload.join();
    Check(restored == S_OK && original.Techniques == 1, "native Effect still callable on a new worker after rejected write");
    std::printf("PASS worker getter isolation, recursive reads, fresh scene, rejected write and post-unload forwarding (%s)\n",
        migrated ? "migrated" : "ordinary");
}
HRESULT Body(EffectFileArguments& a, void* context) {
    Check(GetLastError() == 111, "pre callback must preserve incoming last error");
    Check(GetModuleHandleW(L"observer.dll") != nullptr && Count(34) == 0,
        "parameter-owning DLL survives compiler after pre stop/throw");
    auto expected = *static_cast<EffectFileArguments*>(context);
    if (mode != L"pre-throw") {
        expected = replacement;
        Check(wcscmp(a.filename, L"callback-rewrite.fx") == 0, "DLL-owned rewritten filename remains valid");
        expected.filename = a.filename;
        if (mode == L"array") expected.flags |= 8;
    }
    Check(Same(a, expected), "all nine reference arguments reach compiler, or roll back on exception");
    events.push_back(96);
    SetLastError(222);
    return E_ACCESSDENIED;
}
}
extern "C" __declspec(dllexport) void __cdecl MMSFacadeTestEvent(int value, HRESULT result, const void* pointer) {
    if (value == 99) {
        if (!observing) return;
        auto& observation = *observing;
        if (observation.inNested) {
            ++observation.nestedCallbacks;
            readWorkerScene(&observation.nested, false);
            return;
        }
        ++observation.callbacks;
        observation.callbackThread = GetCurrentThreadId();
        readWorkerScene(&observation.before, false);
        observation.inNested = true;
        auto* effect = static_cast<ID3DXEffect*>(const_cast<void*>(pointer));
        D3DXEFFECT_DESC nested{};
        observation.nestedResult = effect->GetDesc(&nested);
        observation.inNested = false;
        observation.entered.store(true);
        if (observation.hold) observation.timedOut = !WaitFlag(observation.resume);
        if (cameraEdit && !cameraEdit->fromWindow) cameraEdit->Apply();
        readWorkerScene(&observation.after, observation.write);
        return;
    }
    if (value == 98) {
        const auto* sample = static_cast<const WorkerSceneSample*>(pointer);
        methodReadScene.store(sample && sample->root && sample->frame == 51 && sample->camera == 10.5f);
        methodThread.store(GetCurrentThreadId());
        methodEntered.store(true);
        methodTimedOut.store(!WaitFlag(methodResume));
        return;
    }
    events.push_back(value);
    if (value == 52 && cameraEdit && cameraEdit->fromWindow) cameraEdit->Apply();
    if (value == 97 && result == 2) Stop();
    if (value == 52 && compileFromWindow) {
        compileFromWindow = false;
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        nestedResult = nestedEntry(windowCompileDevice, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &effect, &errors);
        if (!effect || !effect->GetTechniqueByName("Test")) nestedResult = E_FAIL;
        if (errors) errors->Release();
        if (effect) effect->Release();
    }
    if (value == 90) {
        auto& frame = *const_cast<EffectFileArguments*>(static_cast<const EffectFileArguments*>(pointer));
        observedPre = frame;
        if (realCompiler) frame.skipConstants = extendedCompiler ? "unused" : nullptr;
        else frame = replacement;
        if (nestedCompile && !insideNestedCompile) {
            insideNestedCompile = true;
            ID3DXEffect* nestedEffect = nullptr;
            ID3DXBuffer* nestedErrors = nullptr;
            nestedResult = nestedEntry(frame.device, L"missing-nested.fx", nullptr, nullptr,
                nullptr, 0, nullptr, &nestedEffect, &nestedErrors);
            if (nestedErrors) nestedErrors->Release();
            if (!nestedEffect || !nestedEffect->GetTechniqueByName("Test")) nestedResult = E_FAIL;
            if (nestedEffect) nestedEffect->Release();
            insideNestedCompile = false;
        }
        if (mode == L"pre-stop") Stop();
    }
    if (value == 91) {
        observedPost = *static_cast<const EffectFileArguments*>(pointer);
        observedResult = result;
        if (mode == L"post-stop") Stop();
    }
    SetLastError(999);
}
int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::wcscmp(argv[1], L"native-include") == 0) {
        // A separate baseline process: no legacy host and no MinHook setup.
        const auto hwnd = CreateWindowW(L"STATIC", L"Native include baseline", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        auto* native = Direct3DCreate9(D3D_SDK_VERSION);
        D3DPRESENT_PARAMETERS parameters{};
        parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow = hwnd;
        IDirect3DDevice9* dev = nullptr;
        if (!native || FAILED(native->CreateDevice(0, D3DDEVTYPE_HAL, hwnd,
                D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &parameters, &dev))) return 2;
        std::ofstream("callback-rewrite.fx") << "float unused; technique Test { pass P {} }";
        IncludeProbe include(dev, &D3DXCreateEffectFromFileExW);
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        const auto result = D3DXCreateEffectFromFileExW(dev, L"include-outer.fx", nullptr, &include,
            nullptr, 0, nullptr, &effect, &errors);
        std::printf("native include result=%08lX opened=%u closed=%u\n", static_cast<unsigned long>(result), include.opened, include.closed);
        if (errors) errors->Release();
        if (effect) effect->Release();
        dev->Release(); native->Release(); DestroyWindow(hwnd);
        return SUCCEEDED(result) ? 0 : 1;
    }
    HWND window = nullptr;
    auto app = std::make_unique<MMDApp>();
    auto renderer = std::make_unique<D3DRenderer>();
    mme_re::mmhack::test::DeviceProbeBase device;
    IDirect3D9* d3d = nullptr;
    IDirect3DDevice9* real = nullptr;
    HMODULE otherCompiler = nullptr;
    const auto releaseHost = [&] {
        plugins::Shutdown();
        if (real) real->Release();
        if (d3d) d3d->Release();
        if (otherCompiler) FreeLibrary(otherCompiler);
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        if (window) DestroyWindow(window);
    };
    try {
        if (argc > 3) {
            Check(argc == 5 && std::wcscmp(argv[3], L"--expect-private-desktop") == 0,
                "invalid private desktop arguments");
            const auto desktop = GetThreadDesktop(GetCurrentThreadId());
            wchar_t name[256]{};
            BOOL receivesInput = TRUE;
            Check(desktop && GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) &&
                GetUserObjectInformationW(desktop, UOI_IO, &receivesInput, sizeof(receivesInput), nullptr) &&
                !receivesInput && std::wcscmp(name, argv[4]) == 0,
                "Effect test is not on its requested non-input desktop");
            std::printf("Verified non-input desktop: %ls\n", name);
        }
        std::memset(&app->state, 0, sizeof(app->state));
        mode = argc > 1 ? argv[1] : L"effect";
        window = CreateWindowW(L"STATIC", L"Effect callback test", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "hidden host window");
        app->MainWindow() = window; app->Renderer() = renderer.get(); renderer->device = &device;
        app->WindowLayoutReady() = 1;
        app->CameraMode() = 1;
        plugins::Initialize(app.get());
        Check(plugins::NativeHistory(app.get()) != nullptr, "initialize native services for Effect callbacks");
        const bool useEx = argc > 2 && std::wcscmp(argv[2], L"--d3d9ex") == 0;
        if (mode == L"late-d3dx-w" || mode == L"late-d3dx-exw") {
            CreateEffectDevice(window, useEx, d3d, real);
            CheckLateCompiler(*app, real, otherCompiler, mode == L"late-d3dx-exw");
            releaseHost();
            return 0;
        }
        otherCompiler = LoadLibraryW(L"d3dx9_32.dll");
        Check(otherCompiler != nullptr, "load D3DX32 alongside imported D3DX43");
        // Obtain addresses before the host installs hooks, like a plugin that
        // caches compiler pointers during DLL initialization.
        const auto olderFile = reinterpret_cast<decltype(&D3DXCreateEffectFromFileW)>(
            GetProcAddress(otherCompiler, "D3DXCreateEffectFromFileW"));
        const auto olderExtended = reinterpret_cast<decltype(&D3DXCreateEffectFromFileExW)>(
            GetProcAddress(otherCompiler, "D3DXCreateEffectFromFileExW"));
        Check(olderFile && olderExtended, "D3DX32 W/ExW exports");
        Start(app.get());
        Check(Count(31) == 1, "ABI4 fixture starts");
        D3DXMACRO macros[]{{"test", "1"}, {nullptr, nullptr}};
        ID3DXEffect* output = nullptr;
        ID3DXBuffer* errors = nullptr;
        EffectFileArguments arguments{&device, L"original.fx", nullptr, nullptr, nullptr, 1, nullptr, &output, &errors};
        const auto original = arguments;
        replacement = {reinterpret_cast<IDirect3DDevice9*>(0x1111), nullptr, macros,
            reinterpret_cast<ID3DXInclude*>(0x2222), "skip", 4,
            reinterpret_cast<ID3DXEffectPool*>(0x3333), nullptr, nullptr};
        events.clear();
        SetLastError(111);
        const auto result = CompileEffectFile(arguments, Body, const_cast<EffectFileArguments*>(&original));
        Check(GetLastError() == 222, "compiler last error survives post callbacks and teardown");
        Check(Count(90) == 1 && Count(92) == 1 && Count(96) == 1 && Same(observedPre, original),
            "pre callback receives original frame once before compiler");
        const bool preRetired = mode == L"pre-throw" || mode == L"pre-stop";
        const bool retired = preRetired || mode == L"post-throw" || mode == L"post-stop";
        Check(Count(91) == (preRetired ? 0 : 1), "post skipped for retired package");
        if (!preRetired) Check(observedResult == E_ACCESSDENIED && Same(observedPost, arguments),
            "post callback receives real result and rewritten arguments");
        Check(result == (preRetired || mode == L"post-throw" ? E_ACCESSDENIED : mode == L"array" ? S_OK : S_FALSE),
            "post result mutation and exception rollback");
        if (mode == L"array") Check(Count(93) == 1 && Count(94) == 1 &&
            std::find(events.begin(), events.end(), 92) < std::find(events.begin(), events.end(), 93) &&
            std::find(events.begin(), events.end(), 95) < std::find(events.begin(), events.end(), 94),
            "array callbacks run in object order before and after compiler");
        if (retired) Check(Count(33) == 1 && Count(34) == 1 && !GetModuleHandleW(L"observer.dll") &&
            std::find(events.begin(), events.end(), 96) < std::find(events.begin(), events.end(), 34),
            "retire exactly once after compiler returns");
        if (!retired) {
            // Exercise the production MME compiler/cache body with actual D3DX
            // objects. This does not simulate a full MMEffect render session.
            std::ofstream("callback-rewrite.fx") << "float unused; technique Test { pass P {} }";
            CreateEffectDevice(window, useEx, d3d, real);
            const auto compiler = LoadLibraryW(L"d3dx9_43.dll");
            const auto create = compiler ? GetProcAddress(compiler, "D3DXCreateEffectFromFileW") : nullptr;
            Check(create != nullptr, "real D3DX43 compiler");
            const auto extended = reinterpret_cast<decltype(&D3DXCreateEffectFromFileExW)>(
                GetProcAddress(compiler, "D3DXCreateEffectFromFileExW"));
            Check(extended != nullptr, "real ExW entry");
            const auto parse = GetProcAddress(compiler, "D3DXCreateEffectCompilerFromFileW");
            Check(parse != nullptr, "real D3DX file parser");
            const auto initialized = MH_Initialize();
            Check(initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED, "compiler call probe initialization");
            Check(MH_CreateHook(reinterpret_cast<void*>(parse), CountCompiler,
                reinterpret_cast<void**>(&originalCompiler)) == MH_OK &&
                MH_EnableHook(reinterpret_cast<void*>(parse)) == MH_OK, "count real file compiler calls");
            realCompiler = true;
            for (int iteration = 0; iteration < 7; ++iteration) {
                extendedCompiler = iteration == 2;
                events.clear(); output = nullptr; errors = nullptr;
                EffectFileArguments frame{real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors};
                HRESULT hr;
                if (iteration < 3) hr = CompileLegacyEffectFile(frame, reinterpret_cast<void*>(create));
                else if (iteration == 3) hr = reinterpret_cast<decltype(&D3DXCreateEffectFromFileW)>(create)(
                    real, frame.filename, nullptr, nullptr, 0, nullptr, &output, &errors);
                else if (iteration == 4) hr = extended(real, frame.filename, nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                else if (iteration == 5) hr = D3DXCreateEffectFromFileW(real, frame.filename, nullptr, nullptr, 0, nullptr, &output, &errors);
                else hr = D3DXCreateEffectFromFileExW(real, frame.filename, nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 && Count(91) == 1,
                    "cache, dynamic and static W/ExW paths each produce one callback pair and usable effect");
                output->Release(); output = nullptr;
                if (iteration == 0) Check(compilerCalls == 1, "first compile calls native file compiler");
                if (iteration == 1) Check(compilerCalls == 1, "cache hit keeps callbacks but avoids native file compiler");
            }
            events.clear(); output = nullptr; errors = nullptr;
            for (int i = 0; i < 2; ++i) {
                events.clear(); output = nullptr; errors = nullptr;
                const auto hr = i ? olderExtended(real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors)
                                  : olderFile(real, L"missing-original.fx", nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 && Count(91) == 1,
                    "pre-captured D3DX32 pointers dispatch once alongside D3DX43");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"9");
            std::ofstream("include-outer.fx") << "#include \"probe.fxh\"\ntechnique Test { pass P {} }";
            for (int route = 0; route < 3; ++route) {
                events.clear(); output = nullptr; errors = nullptr;
                // Native D3DX43 itself faults when its parser is recursively
                // re-entered from a child include (native-include baseline).
                // Use the other loaded compiler to validate host dispatch
                // without replacing or masking that native limitation.
                IncludeProbe include(real, route == 1 ? extended : olderExtended);
                EffectFileArguments frame{real, L"include-outer.fx", nullptr, &include, nullptr, 0, nullptr, &output, &errors};
                const auto hr = route == 0 ? extended(real, frame.filename, nullptr, &include, nullptr, 0, nullptr, &output, &errors)
                    : route == 1 ? olderFile(real, frame.filename, nullptr, &include, 0, nullptr, &output, &errors)
                    : CompileLegacyEffectFile(frame, reinterpret_cast<void*>(create));
                if (errors) errors->Release();
                std::printf("include route=%d hr=%08lX open=%u close=%u callbacks=%d/%d good=%d identity=%d\n", route,
                    static_cast<unsigned long>(hr), include.opened, include.closed, Count(90), Count(91), include.good,
                    observedPost.include == &include);
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && include.good &&
                    include.included >= 1 && include.opened == include.closed &&
                    Count(90) == 1 + int(include.opened + include.closed) && Count(91) == Count(90) && observedPost.include == &include,
                    "custom include Open/Close nested compilations each dispatch, retaining original include identity");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            IncludeProbe failingInclude(real, olderExtended);
            failingInclude.rejectOpen = true;
            const auto failedIncludeResult = extended(real, L"include-outer.fx", nullptr, &failingInclude,
                nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(failedIncludeResult == (mode == L"array" ? S_OK : S_FALSE) && FAILED(observedResult) &&
                !output && failingInclude.good && failingInclude.closed == 0 && Count(90) == Count(91),
                "failed include preserves native failure for post callbacks and restores nested dispatch state");
            events.clear(); output = nullptr; errors = nullptr;
            const auto afterIncludeFailure = extended(real, L"callback-rewrite.fx", nullptr, nullptr,
                nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(SUCCEEDED(afterIncludeFailure) && output && Count(90) == 1 && Count(91) == 1,
                "normal callback dispatch resumes after an include failure");
            output->Release(); output = nullptr;
            events.clear(); output = nullptr; errors = nullptr;
            std::ofstream("message-outer.fx") << "float messageProbe; technique Test { pass P {} }";
            compilerPumpWindow = window; windowCompileDevice = real; nestedEntry = extended;
            compileFromWindow = true; pumpCompilerWindow = true; nestedResult = E_FAIL;
            EffectFileArguments messageFrame{real, L"message-outer.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors};
            const auto messageResult = CompileLegacyEffectFile(messageFrame, reinterpret_cast<void*>(create));
            if (errors) errors->Release();
            Check(SUCCEEDED(messageResult) && SUCCEEDED(nestedResult) && output && !compileFromWindow &&
                Count(90) == 2 && Count(91) == 2, "compiler message dispatch can initiate independent effect compilation");
            output->Release(); output = nullptr;
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"1");
            events.clear(); output = nullptr; errors = nullptr;
            nestedEntry = extended; nestedCompile = true;
            const auto nestedOuterResult = extended(real, L"missing-outer.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
            nestedCompile = false;
            if (errors) errors->Release();
            Check(SUCCEEDED(nestedOuterResult) && SUCCEEDED(nestedResult) && output && Count(90) == 2 && Count(91) == 2,
                "plugin-initiated nested compile receives its own callback pair");
            output->Release(); output = nullptr;
            events.clear();
            HRESULT workerResult = E_FAIL;
            std::thread worker([&] {
                ID3DXEffect* workerEffect = nullptr;
                workerResult = extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &workerEffect, nullptr);
                if (workerEffect) workerEffect->Release();
            });
            worker.join();
            Check(SUCCEEDED(workerResult) && Count(90) == 0, "non-host thread forwards without calling UI-owned plugin objects");
            for (const auto stopMode : {L"pre-stop", L"post-stop"}) {
                if (wcscmp(stopMode, L"post-stop") == 0) {
                    renderer->device = real;
                    Start(app.get());
                }
                mode = stopMode;
                SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", mode == L"pre-stop" ? L"3" : L"5");
                events.clear(); output = nullptr; errors = nullptr;
                const auto hr = extended(real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 &&
                    Count(91) == (mode == L"pre-stop" ? 0 : 1) && Count(34) == 1 && !GetModuleHandleW(L"observer.dll"),
                    "stop inside direct export callback keeps DLL parameter alive through real compiler and unloads afterward");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            const auto stoppedResult = extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(SUCCEEDED(stoppedResult) && output && Count(90) == 0 && Count(91) == 0,
                "retained compiler entry forwards normally after host stop");
            output->Release(); output = nullptr;
            // Exercise the actual provider exports from a loaded plugin DLL.
            // Host retirement must preserve its object/code until the method
            // returns, including a worker that the UI must not wait on.
            mode = L"effect";
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"1");
            renderer->device = real;
            CheckWorkerScene(*app, real, extended, argc > 1 && std::wcscmp(argv[1], L"array") == 0);
            app->CurrentFrame() = 51; app->CameraPositionX() = 10.5f;
            PostLanguageSweep(app.get());
            for (int hookMode = 1; hookMode <= 6; ++hookMode) {
                Start(app.get());
                Check(GetModuleHandleW(L"observer.dll") != nullptr, "hook fixture restarts");
                output = nullptr;
                Check(SUCCEEDED(extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0,
                    nullptr, &output, nullptr)) && output, "effect before method hook");
                const auto install = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*, int)>(
                    GetProcAddress(GetModuleHandleW(L"observer.dll"), "MMSFixtureHookEffect"));
                if (hookMode == 5) {
                    const auto callback = reinterpret_cast<void*(__cdecl*)(ID3DXEffect*)>(
                        GetProcAddress(GetModuleHandleW(L"observer.dll"), "MMSFixtureForeignDescription"));
                    const auto foreignInstall = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*, void*)>(
                        GetProcAddress(GetModuleHandleW(L"reset.dll"), "MMSFixtureInstallForeignEffect"));
                    Check(callback && foreignInstall && foreignInstall(output, callback(output)),
                        "ABI2 package installs ABI4 package's callback");
                } else Check(install && install(output, hookMode >= 4 ? 4 : hookMode), "plugin installs exported HookEffectGetDesc");
                events.clear();
                D3DXEFFECT_DESC description{};
                HRESULT methodResult = E_FAIL;
                if (hookMode >= 4) {
                    methodEntered.store(false); methodResume.store(false); methodTimedOut.store(false);
                    methodThread.store(0); methodReadScene.store(false);
                    DWORD callingThread = 0;
                    std::thread methodWorker([&] {
                        callingThread = GetCurrentThreadId();
                        methodResult = output->GetDesc(&description);
                    });
                    const auto entryDeadline = GetTickCount64() + 5000;
                    while (!methodEntered.load() && GetTickCount64() < entryDeadline) Sleep(1);
                    const bool entered = methodEntered.load();
                    std::printf("method hook lifecycle mode=%d entered=%d\n", hookMode, int(entered));
                    bool replaced = true;
                    if (hookMode == 5 && entered) {
                        const auto replace = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*)>(
                            GetProcAddress(GetModuleHandleW(L"reset.dll"), "MMSFixtureReplaceForeignEffect"));
                        D3DXEFFECT_DESC updated{};
                        replaced = replace && replace(output) && SUCCEEDED(output->GetDesc(&updated)) &&
                            updated.Techniques == 1 && Count(1003) == 1;
                    }
                    bool closeDeferred = true;
                    if (hookMode == 6) closeDeferred = !StopForClose(window) && IsWindow(window);
                    else Stop();
                    const bool alive = GetModuleHandleW(L"observer.dll") && Count(34) == 0 &&
                        (hookMode != 5 || (GetModuleHandleW(L"reset.dll") && Count(23) == 0));
                    methodResume.store(true); methodWorker.join();
                    Check(closeDeferred, "accepted close waits for worker");
                    Check(methodReadScene.load() && methodThread.load() == callingThread,
                        "callback-code owner getter must expose the sealed scene on the calling worker");
                    Check(entered && replaced && alive && !methodTimedOut.load(),
                        "UI can replace and stop while the worker keeps both packages alive until return");
                } else methodResult = output->GetDesc(&description);
                Check(hookMode == 3 ? FAILED(methodResult) : SUCCEEDED(methodResult), "hook result or contained exception");
                if (hookMode == 1) Stop();
                DrainWorkerRetirement(window);
                Check(Count(34) == 1 && !GetModuleHandleW(L"observer.dll"), "method callback package destroyed and unloaded once");
                if (hookMode == 5)
                    Check(Count(23) == 1 && !GetModuleHandleW(L"reset.dll"), "foreign installer destroyed and unloaded once");
                HRESULT afterUnload = E_FAIL;
                std::thread nativeWorker([&] { afterUnload = output->GetDesc(&description); });
                nativeWorker.join();
                Check(SUCCEEDED(afterUnload) && description.Techniques == 1,
                    "surviving effect restored after package unload");
                output->Release(); output = nullptr;
                Stop();
                if (hookMode == 6) {
                    Check(!IsWindow(window), "approved close completes after worker returns");
                    window = nullptr; app->MainWindow() = nullptr;
                }
                std::printf("method hook lifecycle mode=%d passed\n", hookMode);
            }
            realCompiler = false;
            MH_DisableHook(reinterpret_cast<void*>(parse));
            MH_RemoveHook(reinterpret_cast<void*>(parse));
            FreeLibrary(compiler);
        }
        Stop();
        Check(!GetModuleHandleW(L"observer.dll"), "normal stop unloads fixture");
        releaseHost();
        std::puts("PASS ABI4 effect callbacks, references, lifetime and compiler integration");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        Stop();
        releaseHost();
        return 1;
    }
}
