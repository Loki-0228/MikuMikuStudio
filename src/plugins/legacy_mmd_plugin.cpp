#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/legacy_viewport_present.hpp"
#include "mikumikustudio/viewport_composition.hpp"
#include "mikumikustudio/viewport_resize_snapshot.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/legacy_effect_callbacks.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/nvidia_antialias_menu.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "legacy_mmd_menu.hpp"
#include "legacy_mmd_image.hpp"
#include "legacy_import_rewrite.hpp"
#include "legacy_rewrite_owner.hpp"
#include "legacy_effect_vtable.hpp"
#include "legacy_device_dispatch.hpp"
#include "loader_win32.hpp"
#include "legacy_native_client.hpp"
#include "original_camera_memory.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "legacy_scene_session.hpp"
#include "legacy_effect_worker_scene.hpp"
#include "history_runtime.hpp"
#include "legacy_main_data_binding.hpp"
#include "native_pose_scope.hpp"
#include "native_history_commands.hpp"
#endif
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/deformed_mesh_capture.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <mms/dx9_material.h>
#include "mikumikustudio/globals.hpp"
#include <mms/legacy_camera.h>
#include <mms/legacy_viewport.h>

#include <algorithm>
#include <atomic>
#include <commctrl.h>
#include <memory>
#include <map>
#include <cmath>
#include <wrl/client.h>

namespace mikumikustudio::legacy_mmd_plugin {
namespace {
using Version = int(__cdecl*)();
using Create = void*(__cdecl*)(IDirect3DDevice9*);
using CreateArray = void**(__cdecl*)(IDirect3DDevice9*, int*);
using DestroyArray = void(__cdecl*)(void**);
using Destroy = void(__cdecl*)(void*);
using Lifecycle = void(__cdecl*)(void*);
using Observer = void(__cdecl*)(void*, CWPSTRUCT*);
using MessageCallback = void(__cdecl*)(void*, int, MSG*);
using MouseCallback = void(__cdecl*)(void*, WPARAM, MOUSEHOOKSTRUCT*);
using KeyboardCallback = void(__cdecl*)(void*, WPARAM, LPARAM);
using WindowResult = std::pair<bool, LRESULT>;

// MSVC x64 MMDPluginDLL3 slots for the audited observer profile.
// Checked from compiler output for the read-only reference header and sample.
constexpr unsigned startSlot = 240, stopSlot = 241, windowSlot = 242, observerSlot = 243;
constexpr unsigned messageFilterSlot = 244, getMessageSlot = 246;
constexpr unsigned mouseSlot = 245, keyboardSlot = 247;
// Guard the native antialiasing family, which overlapped the old observer range.
static_assert(menu_command_ids::IsLegacyReservedForHost(antialias::kFirstCommand) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kFirstCommand + unsigned(antialias::Algorithm::Count) - 1) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kSmaaCommand) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kOffCommand) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kOutlineCommand) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kOutlineFxaaCommand) &&
              menu_command_ids::IsLegacyReservedForHost(antialias::kOutlineMsaaCommand) &&
              menu_command_ids::IsLegacyReservedForHost(nvidia_antialias_menu::kInstallCommand) &&
              menu_command_ids::IsLegacyReservedForHost(nvidia_antialias_menu::kUninstallCommand));
template<class Function>
Function Method(void* object, unsigned slot) {
    return reinterpret_cast<Function>((*static_cast<void***>(object))[slot]);
}

WindowResult CallWindow(void* object, HWND window, UINT message, WPARAM wp, LPARAM lp) {
    // MSVC places a member's hidden aggregate-result buffer after `this`.
    // A free-function pointer returning the same pair would reverse them.
    struct Receiver {};
    using Member = WindowResult(Receiver::*)(HWND, UINT, WPARAM, LPARAM);
    const auto entry = (*static_cast<void***>(object))[windowSlot];
    Member method;
    static_assert(sizeof(method) == sizeof(entry));
    std::memcpy(&method, &entry, sizeof(method));
    return (static_cast<Receiver*>(object)->*method)(window, message, wp, lp);
}

std::mutex sourcePathMutex;
struct SourcePath {
    std::wstring wide;
    std::string ansi;
    std::size_t owners = 1;
};
std::map<HMODULE, SourcePath> sourcePaths;

template<class Char>
DWORD CopyModulePath(const std::basic_string<Char>& path, Char* output, DWORD capacity) {
    if (!capacity) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!output) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    const auto length = std::min<std::size_t>(capacity - 1, path.size());
    std::copy_n(path.data(), length, output);
    output[length] = 0;
    if (length != path.size()) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return capacity; }
    return static_cast<DWORD>(length);
}

DWORD WINAPI OriginalModuleFileNameW(HMODULE module, LPWSTR output, DWORD capacity) {
    {
        const std::lock_guard<std::mutex> lock(sourcePathMutex);
        const auto entry = sourcePaths.find(module);
        if (entry != sourcePaths.end()) return CopyModulePath(entry->second.wide, output, capacity);
    }
    return GetModuleFileNameW(module, output, capacity);
}

DWORD WINAPI OriginalModuleFileNameA(HMODULE module, LPSTR output, DWORD capacity) {
    {
        const std::lock_guard<std::mutex> lock(sourcePathMutex);
        const auto entry = sourcePaths.find(module);
        if (entry != sourcePaths.end() && !entry->second.ansi.empty())
            return CopyModulePath(entry->second.ansi, output, capacity);
    }
    return GetModuleFileNameA(module, output, capacity);
}

HMODULE WINAPI LegacyModuleHandleW(LPCWSTR name) {
    return GetModuleHandleW(name && _wcsicmp(name, L"MMDPlugin.dll") == 0 ? L"MMDFacade.dll" : name);
}

HMODULE WINAPI LegacyModuleHandleA(LPCSTR name) {
    return GetModuleHandleA(name && _stricmp(name, "MMDPlugin.dll") == 0 ? "MMDFacade.dll" : name);
}

using ModuleImportRoutes = std::vector<std::unique_ptr<plugins::LegacyImportRewrite>>;
std::map<HMODULE, std::weak_ptr<ModuleImportRoutes>> moduleImportRoutes;

class LegacyModuleImports {
public:
    void Bind(const plugins::LegacyMmdImage& image, const plugins::LoadedPackage& code,
              const std::vector<HMODULE>& modules, bool bindWideHandle) {
        paths_.reserve(image.sourcePaths.size());
        for (const auto& [cached, original] : image.sourcePaths) {
            const auto module = std::find_if(code.modules.begin(), code.modules.end(), [&](const auto& candidate) {
                return plugins::SamePath(candidate->path, cached);
            });
            if (module == code.modules.end()) throw std::runtime_error("adapted legacy module source is ambiguous");
            const auto& wide = original.native();
            const auto length = static_cast<int>(wide.size());
            const auto size = WideCharToMultiByte(CP_ACP, 0, wide.data(), length, nullptr, 0, nullptr, nullptr);
            std::string ansi(size, '\0');
            if (size) WideCharToMultiByte(CP_ACP, 0, wide.data(), length, ansi.data(), size, nullptr, nullptr);
            const std::lock_guard<std::mutex> lock(sourcePathMutex);
            auto [entry, fresh] = sourcePaths.try_emplace((*module)->handle, SourcePath{wide, std::move(ansi)});
            if (!fresh) {
                if (entry->second.wide != wide) throw std::runtime_error("legacy module has multiple source paths");
                ++entry->second.owners;
            }
            paths_.push_back(entry->first);
        }
        for (const auto module : modules) {
            auto& known = moduleImportRoutes[module];
            auto routes = known.lock();
            if (routes) {
                routes_.push_back(std::move(routes));
                continue;
            }
            routes = std::make_shared<ModuleImportRoutes>();
            for (const auto* library : {"kernel32.dll", "kernelbase.dll", "api-ms-win-core-libraryloader-l1-1-0.dll"}) {
                const auto add = [&](const char* name, auto address) {
                    auto route = std::make_unique<plugins::LegacyImportRewrite>(std::vector<HMODULE>{module},
                        library, name, reinterpret_cast<void*>(address));
                    if (!route->SlotCount()) return;
                    if (!route->Install()) throw std::runtime_error("cannot bind legacy module lookup");
                    routes->push_back(std::move(route));
                };
                add("GetModuleFileNameW", &OriginalModuleFileNameW);
                add("GetModuleFileNameA", &OriginalModuleFileNameA);
                // The scene getter owns this slot for ordinary plugins.
                if (bindWideHandle) add("GetModuleHandleW", &LegacyModuleHandleW);
                add("GetModuleHandleA", &LegacyModuleHandleA);
            }
            known = routes;
            routes_.push_back(std::move(routes));
        }
    }

    ~LegacyModuleImports() {
        routes_.clear();
        for (auto it = moduleImportRoutes.begin(); it != moduleImportRoutes.end();) {
            if (it->second.expired()) it = moduleImportRoutes.erase(it);
            else ++it;
        }
        const std::lock_guard<std::mutex> lock(sourcePathMutex);
        for (const auto module : paths_) {
            const auto entry = sourcePaths.find(module);
            if (entry != sourcePaths.end() && --entry->second.owners == 0) sourcePaths.erase(entry);
        }
    }
private:
    std::vector<HMODULE> paths_;
    std::vector<std::shared_ptr<ModuleImportRoutes>> routes_;
};

struct Session {
    std::string id;
    plugins::LoadedPackage code;
    HMODULE provider = nullptr;
    LegacyModuleImports moduleImports;
    EffectHookOwner effectHooks;
    plugins::LegacyRewriteOwner rewriteOwner;
    // The object is destroyed first, then its view, then its module.
    std::unique_ptr<plugins::OriginalCameraMemory> originalCamera;
#if !MMD_ORIGINAL_PROFILE
    std::vector<std::shared_ptr<plugins::LegacyMainDataBinding>> sceneBindings;
    const DWORD ownerThread = GetCurrentThreadId();
    std::shared_ptr<EffectWorkerScenes> workerScenes;
    EffectWorkerScenes::Package workerPackage;
    std::shared_ptr<void> abandonedSceneStorage;
#endif
    void* object = nullptr;
    std::vector<void*> objects;
    void** objectArray = nullptr;
    DestroyArray destroyArray = nullptr;
    size_t startedObjects = 0;
    Destroy destroy = nullptr;
    unsigned abi = 3;
    std::string profile;
    MenuIds menuIds;
    HWND messageWindow = nullptr;
    bool started = false;
    bool retiring = false;
    bool retirePending = false;
    bool deviceLost = false;
    HWND cameraCapture = nullptr;
    MmsLegacyCameraStateV1 cameraRead{};
    int cameraFrame = 0;
    bool rawEffekseerMenu = false;
    bool ownsDrawObserver = false;
    uint64_t beginCallbacks = 0, drawCallbacks = 0;
};

bool HasUiCallbacks(const Session& package) noexcept {
    // Camera ABI4 uses its synchronized memory/input adapter instead.
    return package.abi == 3 || (package.abi == 4 && package.profile == "window_observer_v4");
}

void PrepareEffectCompiler(const Session& package) {
    if (package.abi != 4 || package.profile != "window_observer_v4") return;
    std::string error;
    if (!InstallEffectCompilerHooks(error))
        throw std::runtime_error("cannot intercept D3DX file compiler: " + error);
}

// Retired IDs remain unavailable even if all legacy plugins are stopped and
// restarted; queued messages must never change owners, even on another thread.
MenuIdAllocator lifetimeMessageIds;
std::atomic<HWND> publicWindow{nullptr};
// Only the identity lookup and allocation hold this lock. Never invoke foreign
// code, wait for workers, or unload a module while it is held.
std::mutex messageOwnersMutex;
std::map<HMODULE, std::vector<Session*>> messageOwners;

UINT EffectRetireMessage() noexcept {
    static const UINT message = RegisterWindowMessageW(L"MMS.LegacyEffectHooks.Retire.v1");
    return message;
}

std::vector<HMODULE> PrivateModules(const Session& owner, const plugins::Manifest& manifest) {
    const auto facade = GetModuleHandleW(L"MMDFacade.dll");
    std::vector<HMODULE> privateModules;
    for (const auto& module : owner.code.modules) {
        if (module->handle == owner.provider || module->handle == facade) continue;
        const bool privateCode = module->handle == owner.code.entry ||
            plugins::SamePath(module->path.parent_path(), manifest.entry.parent_path()) ||
            std::any_of(manifest.nativeDependencies.begin(), manifest.nativeDependencies.end(),
                [&](const auto& path) { return plugins::SamePath(module->path, path); });
        if (privateCode) privateModules.push_back(module->handle);
    }
    return privateModules;
}
void RegisterMessageOwner(Session& owner, const plugins::Manifest& manifest) {
    const auto privateModules = PrivateModules(owner, manifest);
    if (!EffectRetireMessage() || (owner.provider && !owner.effectHooks.Bind(owner.provider, &owner,
            privateModules.data(), privateModules.size(), owner.messageWindow, EffectRetireMessage())))
        throw std::runtime_error("cannot register legacy Effect hook ownership");
    owner.rewriteOwner.Bind(&owner, privateModules, owner.messageWindow, EffectRetireMessage());
    std::lock_guard<std::mutex> lock(messageOwnersMutex);
    for (const auto module : privateModules) {
        auto& owners = messageOwners[module];
        if (std::find(owners.begin(), owners.end(), &owner) == owners.end()) owners.push_back(&owner);
    }
}

void RevokeMessageOwner(Session& owner) noexcept {
    std::lock_guard<std::mutex> lock(messageOwnersMutex);
    owner.retiring = true;
    for (auto it = messageOwners.begin(); it != messageOwners.end();) {
        auto& owners = it->second;
        owners.erase(std::remove(owners.begin(), owners.end(), &owner), owners.end());
        if (owners.empty()) it = messageOwners.erase(it); else ++it;
    }
}

struct Host {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    plugins::NativeLoader loader;
    std::vector<std::unique_ptr<Session>> packages;
    Session* active = nullptr;
    HHOOK hook = nullptr;
    HHOOK messageFilterHook = nullptr;
    HHOOK getMessageHook = nullptr;
    HHOOK mouseHook = nullptr;
    HHOOK keyboardHook = nullptr;
    bool windowSubclass = false;
    MenuIdAllocator& menuIds = lifetimeMessageIds;
    bool busy = true;
    unsigned uiDepth = 0;
    unsigned effectSceneDepth = 0;
    bool stopRequested = false;
    bool findingPlugin = false;
    bool effectWakePending = false;
    HWND closingWindow = nullptr;
    uint64_t cameraRevision = 0;
#if !MMD_ORIGINAL_PROFILE
    std::shared_ptr<plugins::LegacySceneSession> scene;
    std::shared_ptr<EffectWorkerScenes> workerScenes = std::make_shared<EffectWorkerScenes>();
    plugins::SharedHistory* sceneHistory = nullptr;
    std::map<HMODULE, std::weak_ptr<plugins::LegacyMainDataBinding>> sceneModules;
    plugins::HistoryEffects sceneEffects = plugins::HistoryEffects::None;
    bool scenePhysics = false;
    bool publishingSceneEffects = false;
#endif
};
thread_local Host* host;
thread_local bool materialDraw = false;
thread_local unsigned effectBodyDepth = 0;
void FlushSceneEffects(Host&) noexcept;
void MakeIdle(Host& current) noexcept {
    FlushSceneEffects(current);
#if !MMD_ORIGINAL_PROFILE
    if (!current.stopRequested && current.scene)
        current.workerScenes->PublishHostChanges(*current.app, *current.scene);
#endif
    current.busy = false;
    if (current.effectWakePending) {
        current.effectWakePending = false;
        PostMessageW(current.window, EffectRetireMessage(), 0, 0);
    }
}
struct EffekseerDrawObserver final : deformed_mesh_capture::DrawObserver {
    void Indexed(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT, const void*, unsigned) noexcept override;
    void Unsupported(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT) noexcept override {}
};
EffekseerDrawObserver effekseerDrawObserver;

void Log(const char* message) noexcept {
    runtime_log::Write("LEGACY_MMD %s", message);
    runtime_log::Trace("LEGACY_MMD %s", message);
}

void Log(const std::string& message) noexcept {
    Log(message.c_str());
}

bool CameraReady(const Host& current, const Session& package) noexcept {
    auto& app = *current.app;
    const auto capture = GetCapture();
    return package.started && !package.retiring && !current.stopRequested &&
        !app.sceneRecoveryPending && IsWindowEnabled(app.MainWindow()) && app.CameraMode() &&
        !app.state.followCameraEnabled && !app.PlaybackActive() &&
        !app.FrameStepPlayback() && !app.state.recordPlaybackStartPending &&
        !app.SceneMutationInProgress() && !bake::UiLocked() && !SceneSaveBlocksEdits() &&
        (!capture || capture == package.cameraCapture) && !app.FrameRangeDialog() &&
        !app.state.frameCopyDialog && !app.RecordingWindow() && !app.GravitySettingDialog() &&
        !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() && !app.state.accessoryEditDialogOpen;
}
void FlushSceneEffects(Host& current) noexcept {
#if !MMD_ORIGINAL_PROFILE
    if (current.uiDepth || current.sceneEffects == plugins::HistoryEffects::None) return;
    const auto effects = current.sceneEffects; const auto physics = current.scenePhysics;
    current.sceneEffects = plugins::HistoryEffects::None; current.scenePhysics = false;
    current.publishingSceneEffects = true;
    if (current.sceneHistory && (plugins::BoundNativePoseHistory(current.app) == current.sceneHistory ||
                                plugins::NativeHistory(current.app) == current.sceneHistory))
        plugins::PublishBoundHistoryEffects(*current.app, *current.sceneHistory, effects, physics);
    else {
        // A committed edit remains a project edit even if a caller withdrew its
        // migration binding before the deferred UI boundary.
        if (plugins::HasHistoryEffect(effects, plugins::HistoryEffects::ProjectData)) {
            current.app->SceneModified() = 1; current.app->RecordedFrameCountByte1() = 1;
        }
        if (physics) current.app->PhysicsResetPending() = 1;
        updates::RequestViewport(current.app, false);
    }
    current.publishingSceneEffects = false;
#else
    (void)current;
#endif
}
#if !MMD_ORIGINAL_PROFILE
bool __cdecl BeginEffectScene(void*, void**) noexcept;
bool __cdecl EndEffectScene(void*, bool) noexcept;
void __cdecl PrepareEffectWorkerScene(void* token) noexcept {
    // The provider can also install on a foreign thread. Only a verified
    // package of the current UI host may publish a new scene generation.
    auto* current = host;
    if (!current || !current->scene || current->stopRequested) return;
    const auto found = std::find_if(current->packages.begin(), current->packages.end(),
        [token](const auto& package) { return package.get() == token; });
    if (found == current->packages.end() || !*found || (*found)->retiring) return;
    if (!current->workerScenes->Publish(*current->app, *current->scene))
        Log("Effect worker scene unavailable during hook installation");
}
#endif
void BindSceneModules(Host& host, Session& package, const plugins::Manifest& manifest) {
#if !MMD_ORIGINAL_PROFILE
    if (!host.scene || package.profile == "first_person_camera_v4") return;
    for (const auto module : PrivateModules(package, manifest)) {
        auto binding = host.sceneModules[module].lock();
        if (!binding) {
            binding = std::make_shared<plugins::LegacyMainDataBinding>(module, true, package.provider != nullptr);
            if (!binding->IsBound()) continue;
            std::weak_ptr<plugins::LegacySceneSession> scene = host.scene;
            binding->SetResolver([scene] {
                const auto owner = scene.lock();
                return owner ? owner->Acquire() : std::shared_ptr<void>{};
            });
            host.sceneModules[module] = binding;
        }
        package.sceneBindings.push_back(std::move(binding));
    }
    package.workerScenes = host.workerScenes;
    if (package.provider && !package.effectHooks.SetCallbackBoundary(BeginEffectScene, EndEffectScene, PrepareEffectWorkerScene))
        throw std::runtime_error("cannot bind legacy Effect scene callback boundary");
#else
    (void)host; (void)package; (void)manifest;
#endif
}
class SceneCall {
    Host& current_;
    bool ready_ = true, entered_ = false, ended_ = false;
public:
    explicit SceneCall(Host& current, bool explicitCommit = false) noexcept : current_(current) {
#if !MMD_ORIGINAL_PROFILE
        if (current.scene) {
            entered_ = current.scene->Begin(explicitCommit ? plugins::SharedHistory::NativeIntent::ExplicitCommit :
                plugins::SharedHistory::NativeIntent::Adjustment) == MMS_OK;
            // Ordinary observers still receive their notifications while the
            // scene cannot be read, such as during project replacement.
            ready_ = entered_ || !current.scene->UsesHistory();
        }
#else
        (void)explicitCommit;
#endif
    }
    ~SceneCall() { if (!ended_) Finish(false); }
    SceneCall(const SceneCall&) = delete;
    SceneCall& operator=(const SceneCall&) = delete;
    bool Ready() const noexcept { return ready_; }
    bool Finish(bool accept = true, bool handled = true, bool publishWorkerDraft = false) noexcept {
        if (ended_) return false;
        ended_ = true;
#if !MMD_ORIGINAL_PROFILE
        if (entered_) {
            const auto outcome = current_.scene->End(accept && !current_.stopRequested &&
                (!current_.active || !current_.active->retiring), handled);
            if (outcome.committed && !outcome.effectsAppliedByProvider) {
                current_.sceneEffects = current_.sceneEffects | outcome.effects;
                current_.scenePhysics |= outcome.physicsReset;
            }
            // A private edit is visible only after the outer End commits. A
            // worker invoked immediately after this callback must see that
            // edit even when no other UI Effect method is called first.
            if (!current_.stopRequested && ((outcome.committed && current_.workerScenes->Tracking()) ||
                (publishWorkerDraft && accept && !outcome.result && outcome.finishedOuterCallback)))
                current_.workerScenes->Publish(*current_.app, *current_.scene);
            if (outcome.result && accept) {
                runtime_log::Write("LEGACY_MMD scene callback writeback failed: %d (committed=%d)", outcome.result, outcome.committed);
                runtime_log::Trace("LEGACY_MMD scene callback writeback failed: %d (committed=%d)", outcome.result, outcome.committed);
            }
            // A rejected ordinary light edit is a scene validation result.
            // The plugin's message callback and subsequent reads still work.
            return outcome.result == MMS_OK || (accept && !current_.scene->UsesHistory());
        }
#endif
        return ready_;
    }
};
#if !MMD_ORIGINAL_PROFILE
struct EffectSceneDispatch {
    Host& current;
    Session* previous;
    bool wasBusy;
    EffectSceneDispatch(Host& value, Session& package) noexcept : current(value), previous(value.active), wasBusy(value.busy) {
        current.busy = true; current.active = &package; ++current.effectSceneDepth;
    }
    ~EffectSceneDispatch() {
        current.active = previous;
        --current.effectSceneDepth;
        if (!wasBusy) {
            MakeIdle(current);
            // The provider still counts this virtual call. Stop may revoke
            // owners now, but their code/objects drain after its return.
            if (current.stopRequested) Stop();
        }
    }
};
struct EffectBoundaryFrame {
    virtual ~EffectBoundaryFrame() = default;
    virtual bool Finish(bool accept) noexcept = 0;
};
struct EffectSceneFrame : EffectBoundaryFrame {
    EffectSceneDispatch dispatch;
    EffectCallbackScope compiler;
    SceneCall scene;
    EffectSceneFrame(Host& current, Session& package) : dispatch(current, package), scene(current) {}
    bool Finish(bool accept) noexcept override {
        const auto& current = dispatch.current;
        return scene.Finish(accept, true, current.effectSceneDepth == 1 && current.workerScenes->HasReaders());
    }
};
struct WorkerEffectFrame : EffectBoundaryFrame {
    EffectWorkerScenes::Scope scope;
    explicit WorkerEffectFrame(Session& package) : scope(*package.workerScenes, package.workerPackage, package.sceneBindings) {}
    bool Finish(bool accept) noexcept override {
        const bool valid = scope.Finish(accept);
        if (accept && !valid) Log("Effect worker scene write or unavailable view rejected; retiring callback owner");
        return valid;
    }
};
bool __cdecl BeginEffectScene(void* token, void** cookie) noexcept {
    if (!cookie || !token) return false;
    *cookie = nullptr;
    // Invocation has already pinned the installer's and callback's packages.
    // Worker code reads only immutable package bindings and its private view.
    auto& package = *static_cast<Session*>(token);
    if (GetCurrentThreadId() != package.ownerThread) {
        try {
            *cookie = static_cast<EffectBoundaryFrame*>(new WorkerEffectFrame(package));
            return true;
        } catch (...) { Log("Effect worker callback could not refresh its cached scene"); return false; }
    }
    auto* current = host;
    if (!current || !current->scene || current->stopRequested || current->publishingSceneEffects) return false;
    const auto found = std::find_if(current->packages.begin(), current->packages.end(),
        [token](const auto& package) { return package.get() == token; });
    if (found == current->packages.end() || !*found || (*found)->retiring || (*found)->effectHooks.PendingNow()) return false;
    try {
        // The method may itself start and join a worker. Such a worker needs
        // the state on entry; the outer Finish publishes any subsequent edit.
        if (!current->effectSceneDepth && current->workerScenes->HasReaders())
            current->workerScenes->Publish(*current->app, *current->scene);
        auto frame = std::make_unique<EffectSceneFrame>(*current, **found);
        if (!frame->scene.Ready()) return false;
        *cookie = static_cast<EffectBoundaryFrame*>(frame.release()); return true;
    } catch (...) { return false; }
}
bool __cdecl EndEffectScene(void* cookie, bool accept) noexcept {
    std::unique_ptr<EffectBoundaryFrame> frame(static_cast<EffectBoundaryFrame*>(cookie));
    return frame && frame->Finish(accept);
}
#endif
bool ExplicitSceneCommand(UINT message, WPARAM parameter) noexcept {
    return message == WM_COMMAND && HIWORD(parameter) <= 1 && LOWORD(parameter) >= WM_APP && LOWORD(parameter) < 0xc000;
}

MmsLegacyCameraStateV1 CameraSnapshot(MMDApp& app) noexcept {
    MmsLegacyCameraStateV1 result{};
    result.byteSize = sizeof(result); result.version = MMS_LEGACY_CAMERA_API_VERSION;
    result.position[0] = app.CameraPositionX(); result.position[1] = app.CameraPositionY(); result.position[2] = app.CameraPositionZ();
    result.rotation[0] = app.CameraPitch(); result.rotation[1] = app.CameraYaw(); result.rotation[2] = app.CameraRoll();
    result.distance = app.CameraDistance();
    return result;
}
bool SamePose(const MmsLegacyCameraStateV1& a, const MmsLegacyCameraStateV1& b) noexcept {
    return !std::memcmp(a.position, b.position, sizeof(a.position)) &&
        !std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) && a.distance == b.distance;
}
MmsResult MMS_CALL CameraRead(MmsLegacyCameraStateV1* out) {
    if (!out || out->byteSize < sizeof(*out) || out->version != MMS_LEGACY_CAMERA_API_VERSION) return MMS_E_ARGUMENT;
    if (!host || !host->active || host->active->profile != "first_person_camera_v4") return MMS_E_NOT_READY;
    auto& package = *host->active;
    if (!CameraReady(*host, package)) return MMS_E_BUSY;
    auto state = CameraSnapshot(*host->app);
    state.flags = MMS_LEGACY_CAMERA_EDITABLE;
    state.revision = ++host->cameraRevision;
    package.cameraRead = state; package.cameraFrame = host->app->CurrentFrame();
    *out = state;
    return MMS_OK;
}
MmsResult MMS_CALL CameraEdit(const MmsLegacyCameraStateV1* expected, const MmsLegacyCameraStateV1* desired) {
    if (!expected || !desired || expected->byteSize < sizeof(*expected) || desired->byteSize < sizeof(*desired) ||
        expected->version != MMS_LEGACY_CAMERA_API_VERSION || desired->version != MMS_LEGACY_CAMERA_API_VERSION) return MMS_E_ARGUMENT;
    if (!host || !host->active || host->active->profile != "first_person_camera_v4") return MMS_E_NOT_READY;
    auto& package = *host->active;
    auto& app = *host->app;
    if (!CameraReady(*host, package)) return MMS_E_BUSY;
    if (!expected->revision || expected->revision != package.cameraRead.revision ||
        package.cameraFrame != app.CurrentFrame() || !SamePose(*expected, package.cameraRead) ||
        !SamePose(*expected, CameraSnapshot(app))) return MMS_E_STALE;
    for (const auto value : {desired->position[0], desired->position[1], desired->position[2],
            desired->rotation[0], desired->rotation[1], desired->rotation[2], desired->distance})
        if (!std::isfinite(value) || std::abs(value) > 1.e7f) return MMS_E_ARGUMENT;
    // No callbacks or message pumping between validation and the seven stores.
    app.CameraPositionX() = desired->position[0]; app.CameraPositionY() = desired->position[1]; app.CameraPositionZ() = desired->position[2];
    app.CameraPitch() = desired->rotation[0]; app.CameraYaw() = desired->rotation[1]; app.CameraRoll() = desired->rotation[2];
    app.CameraDistance() = desired->distance;
    package.cameraRead.revision = 0;
    app.SceneModified() = 1;
    PostViewRefresh(&app);
    updates::RequestViewport(&app, false);
    return MMS_OK;
}

void Retire(Host& current, std::unique_ptr<Session>& package) noexcept {
    if (!package) return;
#if !MMD_ORIGINAL_PROFILE
    if (current.scene) current.scene->Cancel();
#endif
    RevokeMessageOwner(*package);
    const bool hooksDrained = package->effectHooks.RetireNow();
    const bool rewriteRequestsDrained = package->rewriteOwner.Retire();
    if (current.uiDepth || !hooksDrained || !rewriteRequestsDrained) {
        // A nested callback may fail while an outer frame still executes code
        // from this DLL. Revoke new work now, but keep all objects/code alive.
        package->retirePending = true;
        return;
    }
    current.active = package.get();
    SceneCall teardown(current);
    bool teardownFailed = false;
    try {
        // Original v0.01 has neither a cancel handler nor destructor cleanup.
        // Release against the last valid view before publishing a changed mode.
        if (package->object && package->originalCamera && package->cameraCapture && package->originalCamera->CameraMode()) {
            MOUSEHOOKSTRUCT mouse{}; mouse.hwnd = package->cameraCapture;
            Method<void(__cdecl*)(void*, WPARAM, MOUSEHOOKSTRUCT*)>(package->object, 245)(package->object, WM_LBUTTONUP, &mouse);
        }
        bool stopFailed = false;
        if (package->abi >= 3)
            for (size_t i = 0; i < package->startedObjects; ++i) {
                try { Method<Lifecycle>(package->objects[i], stopSlot)(package->objects[i]); }
                catch (...) { stopFailed = true; }
            }
        if (stopFailed) throw std::runtime_error("legacy stop callback failed");
        if (package->objectArray) package->destroyArray(package->objectArray);
        else if (package->object) package->destroy(package->object);
        if (package->started) {
            if (package->profile == "effekseer_v2")
                Log("Effekseer callbacks begin=" + std::to_string(package->beginCallbacks) + " draw=" + std::to_string(package->drawCallbacks));
            runtime_log::Write("LEGACY_MMD stopped and destroyed (%s)", package->id.c_str());
            runtime_log::Trace("LEGACY_MMD stopped and destroyed (%s)", package->id.c_str());
        }
    } catch (...) {
        teardownFailed = true;
        package->code.Pin();
        package->originalCamera.release();
#if !MMD_ORIGINAL_PROFILE
        if (current.scene) package->abandonedSceneStorage = current.scene->RetainStorage();
#endif
        Log("teardown threw; retaining loaded code until exit");
    }
    teardown.Finish(false);
    if (package->cameraCapture && GetCapture() == package->cameraCapture) ReleaseCapture();
    if (package->rawEffekseerMenu) DeleteMenu(GetMenu(current.window), WM_APP + 1, MF_BYCOMMAND);
    if (package->profile == "effekseer_v2") {
        if (package->ownsDrawObserver) deformed_mesh_capture::StopObserving(&effekseerDrawObserver);
        using Clear = void(__cdecl*)();
        if (package->provider)
            if (auto clear = reinterpret_cast<Clear>(GetProcAddress(package->provider, "MMSClearLegacyHookBinders"))) clear();
    }
    if (HMENU menu = GetMenu(current.window); menu && package->menuIds.Any()) {
        package->menuIds.RemoveAll([menu](unsigned id) { DeleteMenu(menu, id, MF_BYCOMMAND); });
        DrawMenuBar(current.window);
    }
    current.active = nullptr;
    // Failed teardown cannot establish that callbacks/cached pointers drained.
    // Keep the objects, getter imports and owned view together with pinned code.
    if (teardownFailed) (void)package.release();
    else package.reset();
}

bool CanDispatchUi(const Host* current) noexcept {
    return current && (!current->busy || current->uiDepth || current->effectSceneDepth) &&
        !current->stopRequested && !current->app->sceneRecoveryPending;
}

class UiDispatchScope {
    Host& current_;
    Session* previous_;
    bool wasBusy_;
    EffectCallbackScope effectCallbacks_;
public:
    explicit UiDispatchScope(Host& current) noexcept : current_(current), previous_(current.active), wasBusy_(current.busy) {
        ++current_.uiDepth;
        current_.busy = true;
    }
    ~UiDispatchScope() {
        current_.active = previous_;
        if (--current_.uiDepth || wasBusy_) return;
        // Keep busy set during teardown, so stop/destructor messages cannot
        // enter either a retiring package or another foreign callback.
        for (auto& package : current_.packages)
            if (package && package->retirePending) Retire(current_, package);
        current_.active = nullptr;
        MakeIdle(current_);
        if (current_.stopRequested) Stop();
    }
    UiDispatchScope(const UiDispatchScope&) = delete;
    UiDispatchScope& operator=(const UiDispatchScope&) = delete;
};

void DispatchObserved(const CWPSTRUCT& original) {
    auto* current = host;
    if (CanDispatchUi(current)) {
        const UiDispatchScope dispatch(*current);
        for (auto& package : current->packages) {
            if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
#if !MMD_ORIGINAL_PROFILE
            // A synchronous close from the observer must wait until it returns.
            const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
            auto message = original;
            current->active = package.get();
            SceneCall scene(*current,
#if !MMD_ORIGINAL_PROFILE
                current->scene && current->scene->UsesHistory() &&
#endif
                ExplicitSceneCommand(original.message, original.wParam));
            if (!scene.Ready()) { current->active = nullptr; continue; }
            bool failed = false;
            try {
                for (const auto object : package->objects) {
                    auto individualMessage = message;
                    Method<Observer>(object, observerSlot)(object, &individualMessage);
                    if (current->stopRequested || package->retiring) break;
                }
            } catch (...) {
                Log("window observer threw; stopping package");
                failed = true;
            }
            if (!scene.Finish(!failed)) failed = true;
            // Destroy the foreign exception before unloading its module.
            if (failed) Retire(*current, package);
            current->active = nullptr;
            if (current->stopRequested) break;
        }
    }
}

WindowResult DispatchWindow(HWND window, UINT message, WPARAM wp, LPARAM lp) noexcept {
    auto* current = host;
    if (!CanDispatchUi(current)) return {};
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    const UiDispatchScope dispatch(*current);
    WindowResult result{};
    for (auto& package : current->packages) {
        if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
        current->active = package.get();
        const bool ownedCommand = message == WM_COMMAND &&
            package->menuIds.ObservesCommand(LOWORD(wp), HIWORD(wp), lp != 0, window == current->window);
        SceneCall scene(*current, ownedCommand ||
#if !MMD_ORIGINAL_PROFILE
            (current->scene && current->scene->UsesHistory() && ExplicitSceneCommand(message, wp))
#else
            ExplicitSceneCommand(message, wp)
#endif
        );
        if (!scene.Ready()) { current->active = nullptr; continue; }
        bool failed = false;
        try {
            for (const auto object : package->objects) {
                result = CallWindow(object, window, message, wp, lp);
                if (result.first || current->stopRequested || package->retiring) break;
            }
        } catch (...) {
            Log("window result callback threw; stopping package");
            result = {};
            failed = true;
        }
        if (!scene.Finish(!failed, result.first)) failed = true;
        if (failed) result = {};
        if (failed) Retire(*current, package);
        current->active = nullptr;
        if (result.first || current->stopRequested) break;
    }
    return result;
}

LRESULT CALLBACK ObserveMainWindow(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (message == EffectRetireMessage()) {
        if (auto* current = host) {
            if (current->busy) current->effectWakePending = true;
            else {
                current->busy = true;
                for (auto& package : current->packages)
                    if (package && (package->retirePending || package->effectHooks.PendingNow()))
                        Retire(*current, package);
                MakeIdle(*current);
                if (current->stopRequested) Stop();
            }
        }
        return 0;
    }
    // CWP observation belongs to the actual thread hook. In particular,
    // DispatchMessage of a posted message must not synthesize a CWP callback.
    const auto result = DispatchWindow(window, message, wp, lp);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, ObserveMainWindow, id);
        if (host && host->window == window) host->windowSubclass = false;
        publicWindow.store(nullptr);
    }
    const auto value = result.first ? result.second : DefSubclassProc(window, message, wp, lp);
#if !MMD_ORIGINAL_PROFILE
    // Native open/new/navigation executes in the underlying window procedure,
    // after DispatchWindow has returned. It can also stop/destroy this host.
    if (auto* current = host; current && current->window == window && current->windowSubclass &&
        !current->busy && !current->stopRequested && current->scene)
        current->workerScenes->PublishHostChanges(*current->app, *current->scene);
#endif
    return value;
}

LRESULT CALLBACK ObserveMessage(int code, WPARAM sent, LPARAM data) {
    if (code == HC_ACTION && data) {
        const auto& message = *reinterpret_cast<const CWPSTRUCT*>(data);
        DispatchObserved(message);
    }
    return CallNextHookEx(nullptr, code, sent, data);
}

void DispatchQueuedMessage(unsigned slot, int code, MSG& message) noexcept {
    auto* current = host;
    if (!CanDispatchUi(current)) return;
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    const UiDispatchScope dispatch(*current);
    for (auto& package : current->packages) {
        if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
        current->active = package.get();
        SceneCall scene(*current);
        if (!scene.Ready()) { current->active = nullptr; continue; }
        bool failed = false;
        for (const auto object : package->objects) {
            const MSG before = message;
            try { Method<MessageCallback>(object, slot)(object, code, &message); }
            catch (...) {
                // A failed callback must not leave a partly rewritten message.
                message = before;
                failed = true;
            }
            if (failed || current->stopRequested || package->retiring) break;
        }
        if (!scene.Finish(!failed)) failed = true;
        // Successful changes remain visible to subsequent objects and Windows.
        // Retire only after the foreign exception has been destroyed.
        if (failed) { Log("message hook callback threw; stopping package"); Retire(*current, package); }
        current->active = nullptr;
        if (current->stopRequested) break;
    }
}

LRESULT CALLBACK FilterMessage(int code, WPARAM wp, LPARAM data) {
    if (code >= 0 && data) DispatchQueuedMessage(messageFilterSlot, code, *reinterpret_cast<MSG*>(data));
    return CallNextHookEx(nullptr, code, wp, data);
}

LRESULT CALLBACK RetrieveMessage(int code, WPARAM removal, LPARAM data) {
    if (code >= 0 && data) DispatchQueuedMessage(getMessageSlot, code, *reinterpret_cast<MSG*>(data));
    return CallNextHookEx(nullptr, code, removal, data);
}

template<class Invoke>
void DispatchInput(Invoke invoke) noexcept {
    auto* current = host;
    if (!CanDispatchUi(current)) return;
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    const UiDispatchScope dispatch(*current);
    for (auto& package : current->packages) {
        if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
        current->active = package.get();
        SceneCall scene(*current);
        if (!scene.Ready()) { current->active = nullptr; continue; }
        bool failed = false;
        try {
            for (const auto object : package->objects) {
                invoke(object);
                if (current->stopRequested || package->retiring) break;
            }
        } catch (...) { failed = true; }
        if (!scene.Finish(!failed)) failed = true;
        if (failed) { Log("input hook callback threw; stopping package"); Retire(*current, package); }
        current->active = nullptr;
        if (current->stopRequested) break;
    }
}

LRESULT CALLBACK ObserveMouse(int code, WPARAM message, LPARAM data) {
    if (code >= 0 && data) {
        auto& mouse = *reinterpret_cast<MOUSEHOOKSTRUCT*>(data);
        DispatchInput([&](void* object) {
            const auto before = mouse;
            try { Method<MouseCallback>(object, mouseSlot)(object, message, &mouse); }
            catch (...) { mouse = before; throw; }
        });
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK ObserveKeyboard(int code, WPARAM key, LPARAM flags) {
    if (code >= 0) DispatchInput([&](void* object) {
        Method<KeyboardCallback>(object, keyboardSlot)(object, key, flags);
    });
    return CallNextHookEx(nullptr, code, key, flags);
}
}

EffectCallbackScope::EffectCallbackScope() noexcept : previous_(effectBodyDepth) { effectBodyDepth = 0; }
EffectCallbackScope::~EffectCallbackScope() { effectBodyDepth = previous_; }

HRESULT CompileEffectFile(EffectFileArguments& arguments, EffectFileBody body, void* context) {
    if (!body) return E_INVALIDARG;
    // MME's cache wrapper and W -> ExW forwarding describe the same compile.
    // Only suppress the underlying compiler body, not plugin pre/post calls,
    // so a plugin can initiate a distinct nested compile from its callback.
    if (effectBodyDepth) return body(arguments, context);
    auto* current = host;
    if (!CanDispatchUi(current)) return body(arguments, context);
    const auto eligible = [](const auto& package) {
        return package && package->started && !package->retiring && package->abi == 4 &&
            package->profile == "window_observer_v4";
    };
    if (std::none_of(current->packages.begin(), current->packages.end(), eligible)) return body(arguments, context);
    const auto incomingError = GetLastError();
#if !MMD_ORIGINAL_PROFILE
    // A legacy provider can first install a method from a worker. Prepare its
    // initial CPU snapshot at the UI compile boundary as well as installation.
    if (current->scene) current->workerScenes->Publish(*current->app, *current->scene);
#endif
    DWORD compilerError = incomingError;
    HRESULT result = E_FAIL;
    {
#if !MMD_ORIGINAL_PROFILE
        const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
        const UiDispatchScope dispatch(*current);
        using Pre = void(__cdecl*)(void*, IDirect3DDevice9*&, LPCWSTR&, const _D3DXMACRO*&,
            ID3DXInclude*&, LPCSTR&, DWORD&, ID3DXEffectPool*&, ID3DXEffect**&, ID3DXBuffer**&);
        using Post = void(__cdecl*)(void*, IDirect3DDevice9*&, LPCWSTR&, const _D3DXMACRO*&,
            ID3DXInclude*&, LPCSTR&, DWORD&, ID3DXEffectPool*&, ID3DXEffect**&, ID3DXBuffer**&, HRESULT&);
        const auto dispatchCallbacks = [&](bool post) {
            for (auto& package : current->packages) {
                if (current->stopRequested) break;
                if (!eligible(package)) continue;
                current->active = package.get();
                SceneCall scene(*current);
                if (!scene.Ready()) { current->active = nullptr; continue; }
                bool failed = false;
                for (const auto object : package->objects) {
                    const auto before = arguments;
                    const auto previousResult = result;
                    try {
                        auto& a = arguments;
                        if (post) Method<Post>(object, 249)(object, a.device, a.filename, a.macros, a.include,
                            a.skipConstants, a.flags, a.pool, a.effect, a.errors, result);
                        else Method<Pre>(object, 248)(object, a.device, a.filename, a.macros, a.include,
                            a.skipConstants, a.flags, a.pool, a.effect, a.errors);
                    } catch (...) {
                        // Restore references and scalar values, not foreign COM
                        // objects or output pointees that the plugin may own.
                        arguments = before;
                        result = previousResult;
                        failed = true;
                    }
                    if (failed || current->stopRequested || package->retiring) break;
                }
                if (!scene.Finish(!failed)) failed = true;
                if (failed) {
                    Log(post ? "effect post callback threw; retiring package" : "effect pre callback threw; retiring package");
                    Retire(*current, package);
                }
            }
        };
        dispatchCallbacks(false);
        current->active = nullptr;
        SetLastError(incomingError);
        {
            struct BodyScope {
                BodyScope() { ++effectBodyDepth; }
                ~BodyScope() { --effectBodyDepth; }
            } compiling;
            result = body(arguments, context);
        }
        compilerError = GetLastError();
        dispatchCallbacks(true);
#if !MMD_ORIGINAL_PROFILE
        if (!current->stopRequested && current->uiDepth == 1 && current->scene && current->workerScenes->HasReaders())
            current->workerScenes->Publish(*current->app, *current->scene);
#endif
        // Scope destruction follows the compiler and all post callbacks, so
        // pointers supplied by a stopped/retired plugin cannot dangle mid-call.
    }
    SetLastError(compilerError);
    return result;
}

void Start(MMDApp* app) noexcept {
    if (host || !app || !app->MainWindow() || !app->Renderer() || !app->Renderer()->device) return;
    if (GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId()) return;
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*app);
#endif
    struct Errors {
        HWND window;
        std::vector<std::string> messages;
        ~Errors() {
            if (messages.empty()) return;
            if (!runtime_log::ErrorDialogsEnabled()) {
                for (const auto& message : messages) Log(message);
                return;
            }
            try {
                std::string text;
                for (const auto& message : messages) { if (text.size() > 12000) break; text += message + "\n\n"; }
                MessageBoxW(window, plugins::Wide(text).c_str(), L"MMDFacade：旧插件加载失败", MB_OK | MB_ICONERROR);
            } catch (...) {}
        }
    } errors{app->MainWindow()};
    try {
        const auto install = local_data::ExecutableDirectory();
        if (install.empty()) return;
        const auto discovered = plugins::Discover(install / L"PLUGINS");
        for (const auto& diagnostic : discovered.diagnostics) Log(diagnostic);
        errors.messages = discovered.errors;
        std::map<std::string, unsigned> counts;
        for (const auto& candidate : discovered.packages) ++counts[candidate.id];
        for (const auto& [id, count] : counts) if (count > 1 && !discovered.config.disabled.count(id))
            errors.messages.push_back(id + ": duplicate plugin identity; select one installed copy");
        std::vector<const plugins::Manifest*> packages;
        for (const auto index : plugins::Resolve(discovered, {})) {
            const auto& candidate = discovered.packages[index];
            if (candidate.kind == plugins::Manifest::Kind::LegacyMmdPlugin) packages.push_back(&candidate);
        }
        if (packages.empty()) return;

        auto current = std::make_unique<Host>();
        current->app = app;
        current->window = app->MainWindow();
#if !MMD_ORIGINAL_PROFILE
        current->sceneHistory = plugins::BoundNativePoseHistory(app);
        if (current->sceneHistory) current->scene = std::make_shared<plugins::LegacySceneSession>(*app, *current->sceneHistory);
        else if ((current->sceneHistory = plugins::NativeHistory(app)))
            current->scene = std::make_shared<plugins::LegacySceneSession>(*app, *current->sceneHistory,
                plugins::LegacySceneSession::Scope::Ordinary);
        else current->scene = std::make_shared<plugins::LegacySceneSession>(*app);
#endif
        current->packages.reserve(packages.size());
        host = current.release();
        publicWindow.store(host->window);
        host->hook = SetWindowsHookExW(WH_CALLWNDPROC, ObserveMessage, nullptr, GetCurrentThreadId());
        if (!host->hook) throw std::runtime_error("legacy MMDPlugin window observer hook failed");
        host->messageFilterHook = SetWindowsHookExW(WH_MSGFILTER, FilterMessage, nullptr, GetCurrentThreadId());
        if (!host->messageFilterHook) throw std::runtime_error("legacy MMDPlugin message filter hook failed");
        host->getMessageHook = SetWindowsHookExW(WH_GETMESSAGE, RetrieveMessage, nullptr, GetCurrentThreadId());
        if (!host->getMessageHook) throw std::runtime_error("legacy MMDPlugin message retrieval hook failed");
        host->mouseHook = SetWindowsHookExW(WH_MOUSE, ObserveMouse, nullptr, GetCurrentThreadId());
        if (!host->mouseHook) throw std::runtime_error("legacy MMDPlugin mouse hook failed");
        host->keyboardHook = SetWindowsHookExW(WH_KEYBOARD, ObserveKeyboard, nullptr, GetCurrentThreadId());
        if (!host->keyboardHook) throw std::runtime_error("legacy MMDPlugin keyboard hook failed");
        host->windowSubclass = SetWindowSubclass(host->window, ObserveMainWindow,
            reinterpret_cast<UINT_PTR>(&ObserveMainWindow), 0) != FALSE;
        if (!host->windowSubclass) throw std::runtime_error("legacy MMDPlugin main-window observer failed");
        for (const auto* manifest : packages) {
            auto& package = host->packages.emplace_back(std::make_unique<Session>());
            package->id = manifest->id;
            package->abi = manifest->major;
            package->profile = manifest->legacyProfile;
            package->messageWindow = host->window;
            host->active = package.get();
            bool failed = false;
            try {
                const auto image = plugins::PrepareLegacyMmdImage(*manifest, install);
                package->code = host->loader.Load(image.manifest, [](const std::string& message) { Log(message); }, {}, image.facade);
                if (!image.facade.empty()) {
                    for (const auto& module : package->code.modules)
                        if (plugins::Lower(module->path.filename().native()) == L"mmdfacade.dll") package->provider = module->handle;
#if !MMD_ORIGINAL_PROFILE
                    if (package->provider && plugins::AttachFacadeNativeClient(package->provider) != MMS_OK)
                        throw std::runtime_error("cannot attach Facade native services");
#endif
                    const bool bindWideHandle = MMD_ORIGINAL_PROFILE || package->profile == "first_person_camera_v4";
                    package->moduleImports.Bind(image, package->code, PrivateModules(*package, image.manifest), bindWideHandle);
                }
                RegisterMessageOwner(*package, image.manifest);
                const auto module = package->code.entry;
                for (const auto& other : host->packages)
                    if (other && other.get() != package.get() && (other->code.entry == module ||
                        ((package->profile == "effekseer_v2" || package->profile == "first_person_camera_v4") && other->profile == package->profile)))
                        throw std::runtime_error("legacy MMDPlugin DLL is already active in another package");
                BindSceneModules(*host, *package, image.manifest);
                SceneCall scene(*host);
                if (!scene.Ready()) throw std::runtime_error("legacy scene unavailable during factory");
                const auto version = reinterpret_cast<Version>(GetProcAddress(module, "version"));
                const int reportedAbi = version ? version() : 0;
                if (package->profile == "mmd_plugin_auto") {
                    if (reportedAbi < 1 || reportedAbi > 4)
                        throw std::runtime_error("unsupported legacy plugin version; expected ABI 1 through 4");
                    package->abi = unsigned(reportedAbi);
                    package->profile = reportedAbi == 1 ? "device_reset_v1" : reportedAbi == 2 ? "device_reset_v2" :
                        reportedAbi == 3 ? "window_observer_v3" : "window_observer_v4";
                }
                const auto exports = plugins::InspectLegacyExports(image.manifest.entry);
                const auto singleCreate = package->abi == 1 ? "create1" : package->abi == 2 ? "create2" : package->abi == 3 ? "create3" : "create4";
                const auto singleDestroy = package->abi == 1 ? "destroy1" : package->abi == 2 ? "destroy2" : package->abi == 3 ? "destroy3" : "destroy4";
                const auto arrayCreate = package->abi == 4 ? "createArray4" : "createArray3";
                const auto arrayDestroy = package->abi == 4 ? "destroyArray4" : "destroyArray3";
                const bool array = HasUiCallbacks(*package) && !exports.count(singleCreate) && exports.count(arrayCreate);
                const auto createArray = array ? reinterpret_cast<CreateArray>(GetProcAddress(module, arrayCreate)) : nullptr;
                package->destroyArray = array ? reinterpret_cast<DestroyArray>(GetProcAddress(module, arrayDestroy)) : nullptr;
                const auto create = reinterpret_cast<Create>(GetProcAddress(module, singleCreate));
                package->destroy = reinterpret_cast<Destroy>(GetProcAddress(module, singleDestroy));
                if (!version || (array ? (!createArray || !package->destroyArray) : (!create || !package->destroy)) || reportedAbi != int(package->abi))
                    throw std::runtime_error("legacy MMDPlugin version does not match the selected profile factory and destroy exports");
                PrepareEffectCompiler(*package);
                if (package->abi == 4 && package->profile == "first_person_camera_v4") {
                    if (manifest->legacyEntrySha256 == plugins::kOriginalFirstPersonCameraSha256 &&
                            package->profile == "first_person_camera_v4") {
                        package->originalCamera = std::make_unique<plugins::OriginalCameraMemory>();
                        package->originalCamera->Sync(CameraSnapshot(*app), app->CameraMode() != 0);
                        package->originalCamera->Bind(module);
                    } else {
                        const auto adapter = reinterpret_cast<Version>(GetProcAddress(module, "MMSLegacyCameraAdapterVersion"));
                        if (!adapter || adapter() != MMS_LEGACY_CAMERA_API_VERSION)
                            throw std::runtime_error("unsupported ABI 4 artifact: no verified original memory layout or explicit camera adapter");
                    }
                }
                if (host->stopRequested) throw std::runtime_error("host closed during plugin load");
                if (package->profile == "effekseer_v2" && GetMenuState(GetMenu(host->window), WM_APP + 1, MF_BYCOMMAND) != UINT(-1))
                    throw std::runtime_error("Effekseer status menu ID is already in use");
                package->rawEffekseerMenu = package->profile == "effekseer_v2";
                Microsoft::WRL::ComPtr<IDirect3DDevice9> renderDevice;
                auto* factoryDevice = app->Renderer()->device;
                if (package->profile == "effekseer_v2") {
                    // Effekseer submits its own shaders and draws. Give it the
                    // resource-owning device, so its draws do not re-enter the
                    // MME model-material proxy and acquire the model's shader.
                    if (FAILED(factoryDevice->QueryInterface(__uuidof(IDirect3DDevice9),
                            reinterpret_cast<void**>(renderDevice.GetAddressOf()))))
                        throw std::runtime_error("cannot acquire Effekseer render device");
                    factoryDevice = renderDevice.Get();
                }
                if (array) {
                    int count = 0;
                    package->objectArray = createArray(factoryDevice, &count);
                    if (!package->objectArray || count <= 0 || count > 4096)
                        throw std::runtime_error("legacy MMDPlugin invalid object array");
                    for (int i = 0; i < count; ++i) {
                        const auto object = package->objectArray[i];
                        if (!object || std::find(package->objects.begin(), package->objects.end(), object) != package->objects.end())
                            throw std::runtime_error("legacy MMDPlugin invalid object array");
                        package->objects.push_back(object);
                    }
                    package->object = package->objects.front();
                } else {
                    package->object = create(factoryDevice);
                    if (!package->object) throw std::runtime_error("legacy MMDPlugin factory refused the host");
                    package->objects.push_back(package->object);
                }
                if (package->profile == "effekseer_v2") {
                    std::string error;
                    if (!deformed_mesh_capture::Observe(*app, &effekseerDrawObserver, error))
                        throw std::runtime_error("cannot observe Effekseer material draws: " + error);
                    package->ownsDrawObserver = true;
                    const auto menu = GetMenu(host->window);
                    const auto id = host->menuIds.Allocate(package->menuIds, [menu](unsigned value) {
                        return GetMenuState(menu, value, MF_BYCOMMAND) != UINT(-1);
                    });
                    MENUITEMINFOW status{sizeof(status)};
                    status.fMask = MIIM_ID | MIIM_STATE; status.wID = unsigned(id); status.fState = MFS_DISABLED;
                    if (id < 0 || !SetMenuItemInfoW(menu, WM_APP + 1, FALSE, &status))
                        throw std::runtime_error("cannot adopt Effekseer status menu");
                    package->rawEffekseerMenu = false;
                    DrawMenuBar(host->window);
                }
                if (host->stopRequested) throw std::runtime_error("host closed during plugin creation");
                // A factory can load a compiler that was not in its imports.
                PrepareEffectCompiler(*package);
                if (!scene.Finish()) throw std::runtime_error("legacy factory scene writeback rejected");
            } catch (const plugins::MissingLegacyMmdProvider& error) {
                Log(manifest->id + ": " + error.what());
                failed = true;
            } catch (const std::exception& error) {
                errors.messages.push_back(manifest->id + "\n" + plugins::Utf8(manifest->entry.native()) + "\n" + error.what());
                runtime_log::Write("LEGACY_MMD startup failed: %s (%s)", error.what(), manifest->id.c_str());
                runtime_log::Trace("LEGACY_MMD startup failed: %s (%s)", error.what(), manifest->id.c_str());
                failed = true;
            } catch (...) {
                errors.messages.push_back("legacy plugin startup threw an unknown exception"); Log("startup threw");
                failed = true;
            }
            if (failed) Retire(*host, package);
            host->active = nullptr;
            if (host->stopRequested) break;
        }
        // All surviving objects must exist before any start callback can query peers.
        for (auto& package : host->packages) {
            if (!package || host->stopRequested) continue;
            host->active = package.get();
            bool failed = false;
            try {
                SceneCall scene(*host);
                if (!scene.Ready()) throw std::runtime_error("legacy scene unavailable during start");
                package->started = true;
                if (package->abi >= 3) for (const auto object : package->objects) {
                    ++package->startedObjects;
                    Method<Lifecycle>(object, startSlot)(object);
                    if (host->stopRequested) break;
                }
                if (!host->stopRequested) {
                    PrepareEffectCompiler(*package);
                    Log(package->id + " started (" + package->profile + ")");
                }
                if (!scene.Finish()) throw std::runtime_error("legacy start scene writeback rejected");
            } catch (...) { errors.messages.push_back(package->id + ": start callback failed"); Log("start callback threw; retiring package"); failed = true; }
            if (failed) Retire(*host, package);
            host->active = nullptr;
        }
        MakeIdle(*host);
        if (host->stopRequested || std::none_of(host->packages.begin(), host->packages.end(),
                                               [](const auto& package) { return bool(package); })) Stop();
    } catch (const std::exception& error) {
        errors.messages.push_back(error.what());
        runtime_log::Write("LEGACY_MMD startup failed: %s", error.what());
        runtime_log::Trace("LEGACY_MMD startup failed: %s", error.what());
        if (host) MakeIdle(*host);
        Stop();
    } catch (...) {
        errors.messages.push_back("legacy plugin startup threw an unknown exception"); Log("startup threw");
        if (host) MakeIdle(*host);
        Stop();
    }
}

HRESULT ResetDevice(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) noexcept {
    if (!parameters) return D3DERR_INVALIDCALL;
    return device_dispatch::Reset(device, parameters);
}

namespace {
thread_local unsigned deviceBodyDepth = 0;
thread_local unsigned deviceCallbackDepth = 0;

struct FrameSceneClear {
    IDirect3DDevice9* device;
    D3DCOLOR color;
    inline static thread_local const FrameSceneClear* active = nullptr;
    const FrameSceneClear* previous = active;

    FrameSceneClear(IDirect3DDevice9* device, D3DCOLOR color) : device(device), color(color) { active = this; }
    ~FrameSceneClear() { active = previous; }
};

struct EditorPresentScope {
    struct Target {
        IDirect3DDevice9* device;
        HWND window;
        const RECT* rectangle;
    };
    inline static thread_local const Target* active = nullptr;
    Target target;
    const Target* previous;
    EditorPresentScope(IDirect3DDevice9* device, HWND window, const RECT& rectangle)
        : target{device, window, &rectangle}, previous(active) { active = &target; }
    ~EditorPresentScope() { active = previous; }
};

template<class Callback>
void DeviceCallbacks(Host& current, unsigned slot, unsigned minimumAbi, bool onlyEffekseer,
        bool excludeEffekseer, Callback callback) noexcept {
    for (auto& package : current.packages) {
        if (current.stopRequested) break;
        if (!package || !package->started || package->retiring ||
                (package->deviceLost && slot != 17 && slot != 136) || package->abi < minimumAbi) continue;
        const bool effekseer = package->profile == "effekseer_v2";
        if ((onlyEffekseer && !effekseer) || (excludeEffekseer && effekseer)) continue;
        current.active = package.get();
        SceneCall scene(current);
        if (!scene.Ready()) { current.active = nullptr; continue; }
        bool failed = false;
        for (const auto object : package->objects) {
            if (slot == 42 && effekseer) ++package->beginCallbacks;
            if (slot == 83 && effekseer) ++package->drawCallbacks;
            struct CallbackScope {
                CallbackScope() { ++deviceCallbackDepth; }
                ~CallbackScope() { --deviceCallbackDepth; }
            } frame;
            try { callback(object); }
            catch (...) { failed = true; }
            if (failed || current.stopRequested || package->retiring) break;
        }
        if (!scene.Finish(!failed)) failed = true;
        if (failed) { Log("D3D callback threw; retiring package"); Retire(current, package); }
        if (!failed && slot == 136 && effekseer && !package->retiring) package->deviceLost = false;
        current.active = nullptr;
    }
}

void EffekseerDrawObserver::Indexed(IDirect3DDevice9*, D3DPRIMITIVETYPE type, INT base,
        UINT minimum, UINT vertices, UINT start, UINT count, const void* object, unsigned material) noexcept {
    auto* current = host;
    if (!current || !materialDraw || !object || material != 0 || !count || current->stopRequested ||
            deviceCallbackDepth || (current->busy && !deviceBodyDepth) || current->app->sceneRecoveryPending) return;
    const UiDispatchScope dispatch(*current);
    using Pre = void(__cdecl*)(void*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    DeviceCallbacks(*current, 83, 2, true, false, [&](void* plugin) {
        Method<Pre>(plugin, 83)(plugin, type, base, minimum, vertices, start, count);
    });
}
}
void device_dispatch::Dispatch(IDirect3DDevice9* device, Invocation& invocation) noexcept {
    auto* current = host;
    if (!current || !current->app->Renderer() || current->app->Renderer()->device != device) {
        invocation.body(invocation.frame);
        return;
    }
    const bool reset = invocation.slot == 16;
    if (current->busy || current->stopRequested || (!reset && current->app->sceneRecoveryPending)) {
        if (reset) invocation.reject(invocation.frame);
        else invocation.body(invocation.frame);
        return;
    }
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    const UiDispatchScope dispatch(*current);
    struct DrawScope {
        bool previous = materialDraw;
        explicit DrawScope(bool draw) { materialDraw = materialDraw || draw; }
        ~DrawScope() { materialDraw = previous; }
    } drawing(invocation.slot == 82);
    if (reset) for (const auto& package : current->packages)
        if (package && package->started && !package->retiring && package->profile == "effekseer_v2")
            package->deviceLost = true;
    const bool nativeDrawObserver = invocation.slot == 82;
    DeviceCallbacks(*current, invocation.slot + 1, 1, false, nativeDrawObserver, [&](void* object) {
        invocation.pre(invocation.frame, object);
    });
    {
        struct BodyScope {
            BodyScope() { ++deviceBodyDepth; }
            ~BodyScope() { --deviceBodyDepth; }
        } body;
        invocation.body(invocation.frame);
    }
    // Effekseer cannot recreate resources after a failed Reset. Its material
    // draw callback is delivered separately after MME selects the native state.
    const bool excludeEffekseer = nativeDrawObserver || (reset && !invocation.succeeded(invocation.frame));
    DeviceCallbacks(*current, invocation.slot + 120, 2, false, excludeEffekseer, [&](void* object) {
        invocation.post(invocation.frame, object);
    });
}
// A host entry point already owns the callback frame when it reaches MMHack.
// Run that wrapper body directly, including Reset, without treating it as a
// callback-initiated recursive reset or delivering notifications twice.
void DispatchWrappedDevice(IDirect3DDevice9* device, device_dispatch::Invocation& invocation) noexcept {
    if (deviceBodyDepth && !deviceCallbackDepth) invocation.body(invocation.frame);
    else device_dispatch::Dispatch(device, invocation);
}
HRESULT BeginScene(IDirect3DDevice9* device) noexcept {
    return device_dispatch::BeginScene(device);
}
HRESULT BeginFrameScene(IDirect3DDevice9* device, D3DCOLOR clearColor) noexcept {
    const FrameSceneClear scope(device, clearColor);
    return BeginScene(device);
}

extern "C" __declspec(dllexport) BOOL __cdecl MMSLegacySceneClearColorV1(
        IDirect3DDevice9* device, D3DCOLOR* color) noexcept {
    const auto* scene = FrameSceneClear::active;
    if (!scene || scene->device != device || !color) return FALSE;
    *color = scene->color;
    return TRUE;
}
static_assert(std::is_same_v<decltype(&MMSLegacySceneClearColorV1), MmsLegacySceneClearColorFnV1>);

HRESULT EndScene(IDirect3DDevice9* device) noexcept {
    return device_dispatch::EndScene(device);
}
HRESULT Clear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rectangles,
        DWORD flags, D3DCOLOR color, float depth, DWORD stencil) noexcept {
    return device_dispatch::Clear(device, count, rectangles, flags, color, depth, stencil);
}
HRESULT Present(IDirect3DDevice9* device, const RECT* source, const RECT* destination,
        HWND window, const RGNDATA* dirty) noexcept {
    return device_dispatch::Present(device, source, destination, window, dirty);
}
HRESULT PresentEditorViewport(IDirect3DDevice9* device, const RECT& viewport, HWND window, MMDApp* app) noexcept {
    if (!device || !window || IsRectEmpty(&viewport)) return D3DERR_INVALIDCALL;
    using namespace device_dispatch;
    constexpr unsigned presentSlot = 17;
    return InvokeBody<presentSlot>(&IDirect3DDevice9::Present,
        [](IDirect3DDevice9* target, Invocation* frame) noexcept { Dispatch(target, *frame); },
        [&] {
            if (app) viewport_resize_snapshot::Prepare(app, device, viewport);
            const auto* const* vtable = *reinterpret_cast<const void* const* const*>(device);
            HRESULT result;
            if (graphics_runtime::IsSystemD3D9Code(vtable[presentSlot])) {
                if (!app || !viewport_resize_snapshot::PresentPrepared(app, viewport, result))
                    result = TryPresentD3D9Viewport(device, &viewport, &viewport, window, nullptr);
            }
            else {
                // A device wrapper or vtable hook owns its Present implementation.
                const EditorPresentScope scope(device, window, viewport);
                result = device->Present(&viewport, &viewport, window, nullptr);
                if (result == D3DERR_INVALIDCALL && app)
                    viewport_resize_snapshot::PresentPrepared(app, viewport, result);
            }
            if (app) viewport_resize_snapshot::Commit(app, result == D3D_OK);
            return result;
        }, device, &viewport, &viewport, window, nullptr);
}

extern "C" __declspec(dllexport) BOOL __cdecl MMSLegacyEditorViewportPresentV1(
        IDirect3DDevice9* device, HWND window, const RECT* source, const RECT* destination) noexcept {
    const auto* target = EditorPresentScope::active;
    return target && target->device == device && target->window == window &&
        target->rectangle == source && target->rectangle == destination;
}
static_assert(std::is_same_v<decltype(&MMSLegacyEditorViewportPresentV1), MmsLegacyEditorViewportPresentFnV1>);

extern "C" __declspec(dllexport) HRESULT __cdecl MMSLegacyViewportCompositionV1(
        const void* owner, HWND window, const RECT* destination, IUnknown* content) noexcept {
    if (content) {
        const auto* target = EditorPresentScope::active;
        if (!target || target->window != window || !destination || !EqualRect(target->rectangle, destination))
            return E_INVALIDARG;
    }
    return viewport_composition::Set(owner, window, destination, content);
}
static_assert(std::is_same_v<decltype(&MMSLegacyViewportCompositionV1), MmsLegacyViewportCompositionFnV1>);
bool RecordIndexedMaterial(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base,
        UINT minimum, UINT vertices, UINT start, UINT count, HRESULT& result, const float* edgeColor) noexcept {
    if (!count) return false;
    struct Draw {
        IDirect3DDevice9* device;
        const MmsDx9GeometryV1& geometry;
    };
    const MmsDx9GeometryV1 geometry{nullptr, 0, type, base, minimum, vertices, start, count};
    Draw draw{device, geometry};
    return plugins::RecordDx9Material(g_Block, device, [](void* p) -> HRESULT {
        const auto& draw = *static_cast<const Draw*>(p);
        const auto& geometry = draw.geometry;
        return device_dispatch::DrawIndexedPrimitive(draw.device, geometry.primitiveType, geometry.baseVertexIndex,
            geometry.minimumVertex, geometry.vertexCount, geometry.startIndex, geometry.primitiveCount);
    }, &draw, geometry, result, edgeColor);
}
HRESULT DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base,
        UINT minimum, UINT vertices, UINT start, UINT count) noexcept {
    HRESULT result;
    if (RecordIndexedMaterial(device, type, base, minimum, vertices, start, count, result)) return result;
    return device_dispatch::DrawIndexedPrimitive(device, type, base, minimum, vertices, start, count);
}

int ResolveEffekseerModel(const wchar_t* path, std::wstring& templatePath) noexcept {
    templatePath.clear();
    try {
        const std::filesystem::path source(path ? path : L"");
        if (plugins::Lower(source.extension().native()) != L".efk") return 0;
        if (!std::filesystem::is_regular_file(source)) { Log("Effekseer source file is missing"); return -1; }
        if (host && !host->stopRequested) for (const auto& package : host->packages) {
            if (!package || !package->started || package->profile != "effekseer_v2") continue;
            auto custom = source; custom.replace_extension(L".pmd");
            wchar_t modulePath[32768]{};
            if (!GetModuleFileNameW(package->code.entry, modulePath, 32768)) return -1;
            templatePath = (std::filesystem::is_regular_file(custom) ? custom :
                plugins::PackageFile(std::filesystem::path(modulePath).parent_path(), "efk.pmd")).native();
            return 1;
        }
        Log("Effekseer .efk import requires an enabled effekseer_v2 package");
        return -1;
    } catch (...) { Log("Effekseer template resolution failed"); return -1; }
}
const wchar_t* EffekseerFilename(const wchar_t* modelPath) {
    if (host && host->active && host->active->profile == "effekseer_v2" &&
        modelPath && plugins::Lower(std::filesystem::path(modelPath).extension().native()) == L".efk") {
        thread_local std::wstring result;
        result = modelPath;
        result += L".pmd.efk";
        return result.c_str();
    }
    return modelPath;
}
bool EffekseerContext() noexcept {
    return host && host->active && host->active->profile == "effekseer_v2";
}
bool RequiresD3D9Rendering() noexcept {
    if (!host || host->stopRequested) return false;
    return std::any_of(host->packages.begin(), host->packages.end(), [](const auto& package) {
        return package && package->started && !package->retiring && package->profile == "effekseer_v2";
    });
}

bool HandleInput(HWND window, UINT message, WPARAM key, LPARAM data) noexcept {
    auto* current = host;
    if (!current || current->busy || current->stopRequested ||
        (window != current->window && window != current->app->FloatingWindow())) return false;
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    bool consumed = false;
    current->busy = true;
    for (auto& package : current->packages) {
        if (!package || !package->started || package->profile != "first_person_camera_v4") continue;
        const bool cancel = message == WM_CANCELMODE || message == WM_KILLFOCUS || message == WM_CAPTURECHANGED ||
            message == WM_INITMENU || message == WM_COMMAND || (message == WM_ACTIVATE && LOWORD(key) == WA_INACTIVE);
        bool release = cancel || !CameraReady(*current, *package) || (message == WM_KEYDOWN && key == VK_ESCAPE);
        const bool keyboard = message == WM_KEYDOWN || message == WM_KEYUP;
        bool dispatch = false;
        UINT mouseMessage = message;
        POINT point{short(LOWORD(data)), short(HIWORD(data))};
        if (release) { dispatch = package->cameraCapture != nullptr; mouseMessage = package->originalCamera ? WM_LBUTTONUP : WM_CANCELMODE; }
        else if (keyboard) {
            const auto focus = GetFocus();
            const bool shortcut = ((GetKeyState(VK_CONTROL) | GetKeyState(VK_MENU) |
                GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
            dispatch = !shortcut && (!focus || focus == window) && (key == 'W' || key == 'A' || key == 'S' || key == 'D');
        } else if (message == WM_LBUTTONDOWN && !package->cameraCapture) {
            RECT bounds = current->app->ViewportRect();
            if (PtInRect(&bounds, point) && !(key & (MK_CONTROL | MK_SHIFT))) {
                package->cameraCapture = window; SetFocus(window); SetCapture(window);
                dispatch = GetCapture() == window;
                if (!dispatch) package->cameraCapture = nullptr;
            }
        } else if (package->cameraCapture == window && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
            dispatch = true;
            release = message == WM_LBUTTONUP || !(key & MK_LBUTTON);
            if (release) mouseMessage = WM_LBUTTONUP;
        }
        if (dispatch) {
            current->active = package.get();
            bool failed = false;
            try {
                MmsLegacyCameraStateV1 before{};
                if (package->originalCamera && !release) {
                    before.byteSize = sizeof(before); before.version = MMS_LEGACY_CAMERA_API_VERSION;
                    if (CameraRead(&before) != MMS_OK) throw std::runtime_error("original camera snapshot unavailable");
                    package->originalCamera->Sync(before, current->app->CameraMode() != 0);
                }
                if (keyboard && !release)
                    Method<void(__cdecl*)(void*, WPARAM, LPARAM)>(package->object, 247)(package->object, key,
                        message == WM_KEYUP ? data | (LPARAM(1) << 31) : data);
                else {
                    ClientToScreen(window, &point);
                    MOUSEHOOKSTRUCT mouse{point, window, HTCLIENT, 0};
                    Method<void(__cdecl*)(void*, WPARAM, MOUSEHOOKSTRUCT*)>(package->object, 245)(package->object, mouseMessage, &mouse);
                }
                if (package->originalCamera) {
                    if (!release) {
                        auto desired = before;
                        if (!package->originalCamera->ReadChanges(desired))
                            throw std::runtime_error("original camera wrote an unsupported mode field");
                        if (!SamePose(before, desired)) {
                            const auto result = CameraEdit(&before, &desired);
                            if (result != MMS_OK) Log("original camera writeback rejected result=" + std::to_string(result));
                        }
                    }
                    package->originalCamera->Sync(CameraSnapshot(*current->app), current->app->CameraMode() != 0);
                }
            } catch (...) { Log("camera input callback threw; retiring package"); failed = true; }
            if (failed) Retire(*current, package);
            current->active = nullptr;
            consumed = !cancel;
        }
        if (package && release) {
            const auto captured = package->cameraCapture;
            package->cameraCapture = nullptr;
            if (captured && GetCapture() == captured) ReleaseCapture();
        }
        if (package && package->originalCamera)
            package->originalCamera->Sync(CameraSnapshot(*current->app), current->app->CameraMode() != 0);
        if (current->stopRequested) break;
    }
    MakeIdle(*current);
    if (current->stopRequested) Stop();
    return consumed;
}

const MmsLegacyCameraApiV1* CameraApi(uint32_t version) noexcept {
    static const MmsLegacyCameraApiV1 api{sizeof(api), MMS_LEGACY_CAMERA_API_VERSION, CameraRead, CameraEdit};
    return version == MMS_LEGACY_CAMERA_API_VERSION ? &api : nullptr;
}

void Stop() noexcept {
    auto* current = host;
    if (!current) return;
    current->stopRequested = true;
#if !MMD_ORIGINAL_PROFILE
    if (current->scene) current->scene->Cancel();
#endif
    if (current->busy) return;
    current->busy = true;
    for (auto it = current->packages.rbegin(); it != current->packages.rend(); ++it) Retire(*current, *it);
    if (std::any_of(current->packages.begin(), current->packages.end(), [](const auto& package) { return bool(package); })) {
        MakeIdle(*current);
        return;
    }
    if (current->hook) UnhookWindowsHookEx(current->hook);
    if (current->messageFilterHook) UnhookWindowsHookEx(current->messageFilterHook);
    if (current->getMessageHook) UnhookWindowsHookEx(current->getMessageHook);
    if (current->mouseHook) UnhookWindowsHookEx(current->mouseHook);
    if (current->keyboardHook) UnhookWindowsHookEx(current->keyboardHook);
    if (current->windowSubclass) RemoveWindowSubclass(current->window, ObserveMainWindow,
        reinterpret_cast<UINT_PTR>(&ObserveMainWindow));
    const HWND closingWindow = current->closingWindow;
#if !MMD_ORIGINAL_PROFILE
    if (current->scene) current->scene->Retire();
#endif
    FlushSceneEffects(*current);
    host = nullptr;
    publicWindow.store(nullptr);
    delete current;
    if (closingWindow && IsWindow(closingWindow)) {
        runtime_log::BeginShutdown();
        DefWindowProcW(closingWindow, WM_CLOSE, 0, 0);
    }
}

bool StopForClose(HWND window) noexcept {
    Stop();
    if (!host) return true;
    host->closingWindow = window;
    EnableWindow(window, FALSE);
    return false;
}
bool ClosePending() noexcept { return host && host->closingWindow; }

HWND CurrentWindow() noexcept {
    const auto window = publicWindow.load();
    return window && IsWindow(window) ? window : nullptr;
}

void* FindPlugin(const char* title) noexcept {
    auto* current = host;
    if (!current || current->stopRequested || current->findingPlugin || !title) return nullptr;
#if !MMD_ORIGINAL_PROFILE
    const ScopedSceneCloseDeferral deferClose(*current->app);
#endif
    // The borrowed object may only be obtained on its host thread. Keep foreign
    // title callbacks inside the same deferred-stop boundary as other callbacks.
    const bool wasBusy = current->busy;
    auto* previousActive = current->active;
    current->busy = true;
    current->findingPlugin = true;
    void* found = nullptr;
    try {
        for (const auto& package : current->packages) {
            if (!package || package->retiring || !package->object || package->abi < 3) continue;
            current->active = package.get();
            SceneCall scene(*current);
            if (!scene.Ready()) { current->active = nullptr; continue; }
            for (const auto object : package->objects) {
                const auto candidate = Method<const char*(__cdecl*)(const void*)>(object, 239)(object);
                if (current->stopRequested || package->retiring) break;
                if (candidate && std::strcmp(candidate, title) == 0) { found = object; break; }
            }
            if (!scene.Finish()) { found = nullptr; break; }
            if (found || current->stopRequested) break;
        }
    } catch (...) { Log("plugin title lookup threw"); }
    current->active = previousActive;
    current->findingPlugin = false;
    // Keep the foreign-call gate closed during synchronous UI refreshes.
    // MakeIdle releases it only after committed scene effects are published.
    if (!wasBusy) MakeIdle(*current);
    if (current->stopRequested) {
        if (!wasBusy) Stop();
        return nullptr;
    }
    return found;
}

int AllocateMenuId() noexcept {
    if (!host || !host->active || host->active->retiring || host->stopRequested) return -1;
    const HMENU menu = GetMenu(host->window);
    return host->menuIds.Allocate(host->active->menuIds, [menu](unsigned id) {
        return menu && GetMenuState(menu, id, MF_BYCOMMAND) != UINT(-1);
    });
}

int RequestMessageIds(const void* caller, int operation, int first, int last) noexcept {
    const auto failure = operation == 0 ? -1 : 0;
    if (operation != 0 && operation != 1) return failure;
    MEMORY_BASIC_INFORMATION memory{};
    HMODULE module = nullptr;
    if (caller && VirtualQuery(caller, &memory, sizeof(memory)) == sizeof(memory) && memory.Type == MEM_IMAGE)
        module = static_cast<HMODULE>(memory.AllocationBase);
    try {
        std::lock_guard<std::mutex> lock(messageOwnersMutex);
        Session* owner = nullptr;
        if (host && host->active) {
            if (host->stopRequested || host->active->retiring) return failure;
            // Factories and DllMain can call before module registration. The
            // current UI callback also disambiguates a shared helper module.
            owner = host->active;
        } else {
            const auto found = messageOwners.find(module);
            if (found == messageOwners.end() || found->second.size() != 1) return failure;
            owner = found->second.front();
        }
        if (owner->retiring) return failure;
        const HMENU menu = GetMenu(owner->messageWindow);
        const auto inUse = [menu](unsigned id) { return menu && GetMenuState(menu, id, MF_BYCOMMAND) != UINT(-1); };
        return operation == 0 ? lifetimeMessageIds.Allocate(owner->menuIds, inUse)
                              : int(lifetimeMessageIds.Reserve(owner->menuIds, first, last, inUse));
    } catch (...) { return failure; }
}

bool ReserveMessageIds(int first, int last) noexcept {
    if (!host || !host->active || host->active->retiring || host->stopRequested) return false;
    const HMENU menu = GetMenu(host->window);
    return host->menuIds.Reserve(host->active->menuIds, first, last, [menu](unsigned id) {
        return menu && GetMenuState(menu, id, MF_BYCOMMAND) != UINT(-1);
    });
}

void* RewriteFunction(const char* module, const char* function, void* replacement, int ordinal) noexcept {
    if (!host || !host->active || host->active->retiring || host->stopRequested ||
        host->active->profile != "effekseer_v2") return nullptr;
    // The audited plugin uses these hooks only to disguise .efk as a PMD.
    // MMS resolves .efk explicitly, preserving the real path for project saves.
    // No CRT/file/drop hook is installed; null is the upstream failure result.
    runtime_log::Write("LEGACY_MMD explicit .efk import replaces legacy file hook %s!%s",
        module ? module : "?", function ? function : "?");
    return nullptr;
}
void* RequestRewriteFunction(const void* caller, const char* module, const char* function,
        void* replacement, int ordinal) noexcept {
    auto lease = plugins::LegacyRewriteOwner::Acquire(caller, host ? host->active : nullptr);
    if (!lease) return nullptr;
    // The caller identity and request lifetime are now explicit. Production
    // installation still needs replacement-call ownership and in-flight drain;
    // a registration lease must not be mistaken for that execution boundary.
    if (!host || lease.Context() != host->active) return nullptr;
    return RewriteFunction(module, function, replacement, ordinal);
}
}

extern "C" __declspec(dllexport) HWND __cdecl MMSLegacyMmdGetWindow() {
    return mikumikustudio::legacy_mmd_plugin::CurrentWindow();
}

extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdFindPlugin(const char* title) {
    return mikumikustudio::legacy_mmd_plugin::FindPlugin(title);
}

extern "C" __declspec(dllexport) const MmsLegacyCameraApiV1* MMS_CALL MMSAcquireLegacyCameraApi(uint32_t version) {
    return mikumikustudio::legacy_mmd_plugin::CameraApi(version);
}

extern "C" __declspec(dllexport) int __cdecl MMSLegacyMmdAllocateMenuId() {
    return mikumikustudio::legacy_mmd_plugin::AllocateMenuId();
}

extern "C" __declspec(dllexport) bool __cdecl MMSLegacyMmdReserveMessageIds(int first, int last) {
    return mikumikustudio::legacy_mmd_plugin::ReserveMessageIds(first, last);
}

extern "C" __declspec(dllexport) int __cdecl MMSLegacyMmdRequestMessageIds(const void* caller, int operation, int first, int last) {
    return mikumikustudio::legacy_mmd_plugin::RequestMessageIds(caller, operation, first, last);
}

extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRewriteFunction(
        const char* module, const char* function, void* replacement, int ordinal) {
    return mikumikustudio::legacy_mmd_plugin::RewriteFunction(module, function, replacement, ordinal);
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRequestRewriteFunction(
        const void* caller, const char* module, const char* function, void* replacement, int ordinal) {
    return mikumikustudio::legacy_mmd_plugin::RequestRewriteFunction(caller, module, function, replacement, ordinal);
}

extern "C" __declspec(dllexport) void __cdecl MMSLegacyMmdDispatchDeviceV1(
        IDirect3DDevice9* device, mikumikustudio::legacy_mmd_plugin::device_dispatch::Invocation* invocation) noexcept {
    if (invocation) mikumikustudio::legacy_mmd_plugin::DispatchWrappedDevice(device, *invocation);
}
