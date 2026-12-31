#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_mme_bootstrap.hpp"
#include <optional>
#include "mikumikustudio/legacy_viewport_present.hpp"
#include "mikumikustudio/viewport_composition.hpp"
#include "mikumikustudio/viewport_resize_snapshot.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/legacy_effect_callbacks.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/bone_layout.hpp"
#include "mikumikustudio/nvidia_antialias_menu.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "startup_diagnostic_text.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "legacy_dispatch_audit.hpp"
#include "legacy_mmd_menu.hpp"
#include "legacy_mmd_image.hpp"
#include "legacy_import_rewrite.hpp"
#include "legacy_module_redirect.hpp"
#include "legacy_file_callbacks.hpp"
#include "legacy_effect_vtable.hpp"
#include "legacy_device_dispatch.hpp"
#include "legacy_device_context.hpp"
#include "loader_win32.hpp"
#include "legacy_factory.hpp"
#include "legacy_native_client.hpp"
#include "legacy_ui_coord_forward.hpp"
#include "legacy_scene_session.hpp"
#include "legacy_effect_worker_scene.hpp"
#include "timeline_selection_signal.hpp"
#include "legacy_event_scene.hpp"
#include "history_runtime.hpp"
#include "legacy_main_data_binding.hpp"
#include "native_pose_scope.hpp"
#include "native_history_commands.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/deformed_mesh_capture.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/shortcut_settings.hpp"
#include "../window/interpolation_curve_handles.hpp"
#include <mms/dx9_material.h>
#include "mikumikustudio/globals.hpp"
#include <mms/legacy_viewport.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <commctrl.h>
#include <cstdio>
#include <memory>
#include <map>
#include <set>
#include <cmath>
#include <wrl/client.h>

namespace mikumikustudio { int HitTestViewportTool(MMDApp*, int x, int y); }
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
    return plugins::LegacyGetModuleFileNameW(module, output, capacity);
}

DWORD WINAPI OriginalModuleFileNameA(HMODULE module, LPSTR output, DWORD capacity) {
    {
        const std::lock_guard<std::mutex> lock(sourcePathMutex);
        const auto entry = sourcePaths.find(module);
        if (entry != sourcePaths.end() && !entry->second.ansi.empty())
            return CopyModulePath(entry->second.ansi, output, capacity);
    }
    return plugins::LegacyGetModuleFileNameA(module, output, capacity);
}

using ModuleImportRoutes = std::vector<std::unique_ptr<plugins::LegacyImportRewrite>>;
std::map<HMODULE, std::weak_ptr<ModuleImportRoutes>> moduleImportRoutes;

class LegacyModuleImports {
public:
    bool HasSource(HMODULE module) const noexcept {
        return std::find(paths_.begin(), paths_.end(), module) != paths_.end();
    }
    void BindSources(const plugins::LegacyMmdImage& image, const plugins::LoadedPackage& code) {
        paths_.reserve(image.sourcePaths.size());
        for (const auto& [cached, original] : image.sourcePaths) {
            const auto module = std::find_if(code.modules.begin(), code.modules.end(), [&](const auto& candidate) {
                if (plugins::SamePath(candidate->path, cached)) return true;
                // A shared DLL can be both an entry and another entry's dependency.
                // NativeLoader verified identical content before reusing its handle.
                // Accept a different cache directory only for the same original.
                if (!plugins::SamePath(candidate->path.filename(), cached.filename())) return false;
                const std::lock_guard<std::mutex> lock(sourcePathMutex);
                const auto known = sourcePaths.find(candidate->handle);
                return known != sourcePaths.end() && plugins::SamePath(known->second.wide, original);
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
                if (!plugins::SamePath(entry->second.wide, original)) throw std::runtime_error("legacy module has multiple source paths");
                ++entry->second.owners;
            }
            paths_.push_back(entry->first);
        }
    }
    void Bind(const std::vector<HMODULE>& modules, bool bindHandles) {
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
            }
            plugins::BindLegacyModuleLookups(module, bindHandles, *routes);
            plugins::detail::DynamicModuleRoutes<plugins::LegacyImportRewrite>::Instance().MarkExternal(module);
            known = routes;
            routes_.push_back(std::move(routes));
        }
    }

    ~LegacyModuleImports() {
        routes_.clear();
        for (auto it = moduleImportRoutes.begin(); it != moduleImportRoutes.end();) {
            if (it->second.expired()) {
                plugins::detail::DynamicModuleRoutes<plugins::LegacyImportRewrite>::Instance().UnmarkExternal(it->first);
                it = moduleImportRoutes.erase(it);
            } else ++it;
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
    DeviceClient deviceClient;
    plugins::LegacyRewriteOwner rewriteOwner;
    plugins::LegacyMmdVersion layoutVersion = plugins::LegacyMmdVersion::V932;
    std::vector<std::shared_ptr<plugins::LegacyMainDataBinding>> sceneBindings;
    bool readMainData = false;
    bool missingMainData = false;
    std::bitset<256> cameraKeysDown;
    size_t pressedObjects = 0, releasedObjects = 0;
    const DWORD ownerThread = GetCurrentThreadId();
    std::shared_ptr<EffectWorkerScenes> workerScenes;
    EffectWorkerScenes::Package workerPackage;
    LegacyEventScene eventScene;
    std::shared_ptr<void> abandonedSceneStorage;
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
    Session* nextResident = nullptr;

    // A plugin can keep the first getter result for its entire lifetime.
    // A later successful read cannot repair a null pointer it already cached.
    void CheckStartupScene() const {
        if (missingMainData)
            throw std::runtime_error("legacy scene unavailable to startup getter");
    }
};

// Only the UI owner visits this list, during startup and retirement. There is
// no safe host-side delete or second factory call for a process-owned object.
// Keep the module, cached pointers and bindings alive through process detach.
Session* residentSessions = nullptr;
bool IsResident(HMODULE entry) noexcept {
    for (auto* p = residentSessions; p; p = p->nextResident)
        if (p->code.entry == entry) return true;
    return false;
}

bool HasUiCallbacks(const Session& package) noexcept {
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

std::vector<HMODULE> PrivateModules(const Session& owner, const plugins::Manifest& manifest,
                                     const std::set<std::wstring>* entryPaths = nullptr) {
    const auto facade = GetModuleHandleW(L"MMDFacade.dll");
    std::vector<HMODULE> privateModules;
    for (const auto& module : owner.code.modules) {
        if (module->handle == owner.provider || module->handle == facade) continue;
        const bool privateCode = module->handle == owner.code.entry || owner.moduleImports.HasSource(module->handle) ||
            plugins::SamePath(module->path.parent_path(), manifest.entry.parent_path()) ||
            std::any_of(manifest.nativeDependencies.begin(), manifest.nativeDependencies.end(),
                [&](const auto& path) { return plugins::SamePath(module->path, path); });
        if (!privateCode) continue;
        // Import and scene bindings use shared references. Callback ownership
        // belongs to the DLL's own session when it is also an active entry,
        // regardless of which dependent DLL the loader visits first.
        if (entryPaths && module->handle != owner.code.entry) {
            const std::lock_guard<std::mutex> lock(sourcePathMutex);
            const auto source = sourcePaths.find(module->handle);
            const auto& path = source == sourcePaths.end() ? module->path.native() : source->second.wide;
            if (entryPaths->count(plugins::Lower(path))) continue;
        }
        privateModules.push_back(module->handle);
    }
    return privateModules;
}
void RegisterMessageOwner(Session& owner, const plugins::Manifest& manifest,
                          const std::set<std::wstring>& entryPaths) {
    const auto privateModules = PrivateModules(owner, manifest, &entryPaths);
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
    bool pendingRetirements = false;
    files::Routes fileRoutes;
    MenuIdAllocator& menuIds = lifetimeMessageIds;
    bool busy = true;
    unsigned uiDepth = 0;
    unsigned nativeInputs = 0;
    unsigned effectSceneDepth = 0;
    bool stopRequested = false;
    bool findingPlugin = false;
    bool effectWakePending = false;
    HWND closingWindow = nullptr;
    static constexpr size_t LayoutIndex(plugins::LegacyMmdVersion v) noexcept {
        return v == plugins::LegacyMmdVersion::V926 ? 1u : 0u;
    }
    std::shared_ptr<plugins::LegacySceneSession> scenes[2];
    std::shared_ptr<plugins::LegacySceneSession> mmeReadScenes[2];
    struct MmeReadSignature {
        uint64_t sceneGeneration = 0;
        uint64_t sceneRevision = 0;
        int currentFrame = 0;
        uint8_t slotIdx = 0;
        uint8_t cameraMode = 0;
        uint32_t comboSelection = 0;
        bool valid = false;
        bool operator==(const MmeReadSignature& o) const noexcept {
            return valid == o.valid && sceneGeneration == o.sceneGeneration &&
                sceneRevision == o.sceneRevision && currentFrame == o.currentFrame &&
                slotIdx == o.slotIdx && cameraMode == o.cameraMode &&
                comboSelection == o.comboSelection;
        }
    };
    bool mmeReadQueried[2] = {};
    bool refreshingMmeRead = false;
    MmeReadSignature mmeReadSignatures[2] = {};
    std::shared_ptr<void> mmeReadRoots[2];
    std::wstring mmeDirectory;
    std::map<std::wstring, std::set<std::string>> mmeExportFailures;
    plugins::LegacyMmdVersion layoutVersion = plugins::LegacyMmdVersion::V932;
    plugins::LegacyMmdVersion mmeLayoutVersion = plugins::LegacyMmdVersion::V932;
    plugins::LegacySceneSession::Scope sceneScope = plugins::LegacySceneSession::Scope::Ordinary;
    bool cameraDrag = false, releasingCamera = false, ignoreLateRelease = false;
    MOUSEHOOKSTRUCT lastMouse{};
    bool cancelCamera = false;
    std::shared_ptr<EffectWorkerScenes> workerScenes[2] = {
        std::make_shared<EffectWorkerScenes>(), std::make_shared<EffectWorkerScenes>()};
    std::optional<plugins::TimelineMarqueeCells> lastMarquee;
    plugins::SharedHistory* sceneHistory = nullptr;
    std::map<HMODULE, std::weak_ptr<plugins::LegacyMainDataBinding>> sceneModules;
    std::shared_ptr<plugins::LegacyMainDataBinding> mmeBinding;
    plugins::HistoryEffects sceneEffects = plugins::HistoryEffects::None;
    bool scenePhysics = false;
    bool publishingSceneEffects = false;

    plugins::LegacyMmdVersion ActiveLayoutVersion() const noexcept {
        return active ? active->layoutVersion : layoutVersion;
    }
    std::shared_ptr<plugins::LegacySceneSession> SceneFor(plugins::LegacyMmdVersion v) {
        auto& slot = scenes[LayoutIndex(v)];
        if (!slot && app)
            slot = std::make_shared<plugins::LegacySceneSession>(*app, sceneHistory, sceneScope, plugins::LegacyMmdLayout{v});
        return slot;
    }
    std::shared_ptr<plugins::LegacySceneSession> ExistingSceneFor(plugins::LegacyMmdVersion v) const noexcept {
        return scenes[LayoutIndex(v)];
    }
    std::shared_ptr<plugins::LegacySceneSession> MmeReadSceneFor(plugins::LegacyMmdVersion v) {
        auto& slot = mmeReadScenes[LayoutIndex(v)];
        if (!slot && app)
            slot = std::make_shared<plugins::LegacySceneSession>(*app, nullptr, plugins::LegacySceneSession::Scope::Ordinary, plugins::LegacyMmdLayout{v});
        return slot;
    }
    std::shared_ptr<EffectWorkerScenes>& WorkerScenesFor(plugins::LegacyMmdVersion v) noexcept {
        return workerScenes[LayoutIndex(v)];
    }
    bool AnyScene() const noexcept { return bool(scenes[0]) || bool(scenes[1]); }
    bool AnySceneUsesHistory() const noexcept {
        return (scenes[0] && scenes[0]->UsesHistory()) || (scenes[1] && scenes[1]->UsesHistory());
    }
    bool AnyCameraDragCurrent() const noexcept {
        return (scenes[0] && scenes[0]->CameraDragCurrent()) || (scenes[1] && scenes[1]->CameraDragCurrent());
    }
    bool AnyWorkerTracking() const noexcept {
        return workerScenes[0]->Tracking() || workerScenes[1]->Tracking();
    }
    bool AnyWorkerHasReaders() const noexcept {
        return workerScenes[0]->HasReaders() || workerScenes[1]->HasReaders();
    }
    void CancelAllScenes() noexcept {
        for (auto& s : scenes) if (s) s->Cancel();
    }
    void RetireAllScenes() noexcept {
        for (size_t i = 0; i < 2; ++i) {
            mmeReadRoots[i].reset();
            mmeReadQueried[i] = false;
            mmeReadSignatures[i] = {};
            if (mmeReadScenes[i]) mmeReadScenes[i]->Retire();
        }
        for (auto& s : scenes) if (s) s->Retire();
    }
    void PublishAllWorkers(bool onlyIfTrackingOrReaders = false) noexcept {
        if (!app) return;
        for (size_t i = 0; i < 2; ++i) {
            if (!scenes[i]) continue;
            if (onlyIfTrackingOrReaders && !workerScenes[i]->Tracking() && !workerScenes[i]->HasReaders()) continue;
            workerScenes[i]->Publish(*app, *scenes[i]);
        }
    }
    MmeReadSignature CurrentMmeReadSignature() const noexcept {
        if (!app) return {};
        return {app->SceneGeneration(), app->SceneRevision(), app->CurrentFrame(),
                app->SelectedModelSlot(), app->CameraMode(),
                app->state.mainModelComboSelection, true};
    }
    void RefreshMmeReadScenes() noexcept {
        if (!app || stopRequested || busy || refreshingMmeRead) return;
        const auto signature = CurrentMmeReadSignature();
        if (!signature.valid) return;
        refreshingMmeRead = true;
        for (size_t i = 0; i < 2; ++i) {
            if (!mmeReadQueried[i] || !mmeReadScenes[i]) continue;
            if (mmeReadSignatures[i] == signature) continue;
            if (mmeReadScenes[i]->Begin() != MMS_OK) continue;
            auto root = mmeReadScenes[i]->Acquire();
            const bool ok = mmeReadScenes[i]->End().result == MMS_OK && bool(root);
            if (ok) {
                mmeReadSignatures[i] = signature;
                mmeReadRoots[i] = std::move(root);
            }
        }
        refreshingMmeRead = false;
    }
    plugins::LegacyMcpPipeServer mcpPipe;
    void PublishAllHostChanges() noexcept {
        if (!app) return;
        for (size_t i = 0; i < 2; ++i)
            if (scenes[i]) workerScenes[i]->PublishHostChanges(*app, *scenes[i]);
        RefreshMmeReadScenes();
    }
};
thread_local Host* host;
thread_local unsigned effectBodyDepth = 0;
void FlushSceneEffects(Host&) noexcept;
void ReleaseCameraDrag(Host&) noexcept;
void MakeIdle(Host& current) noexcept {
    if (current.cameraDrag && (current.cancelCamera || !current.AnyCameraDragCurrent()))
        ReleaseCameraDrag(current);
    FlushSceneEffects(current);
    if (!current.stopRequested && current.AnyScene())
        current.PublishAllHostChanges();
    current.busy = false;
    if (current.effectWakePending) {
        current.effectWakePending = false;
        PostMessageW(current.window, EffectRetireMessage(), 0, 0);
    }
}
void Log(const char* message) noexcept {
    runtime_log::Write("LEGACY_MMD %s", message);
    runtime_log::Trace("LEGACY_MMD %s", message);
}

void Log(const std::string& message) noexcept {
    Log(message.c_str());
}

void FlushSceneEffects(Host& current) noexcept {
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
}
// The loader can reject a lookup before consuming the caller's whole string.
// Keep diagnostic reads bounded, printable and on one line.
const char* ExportNameForLog(LPCSTR name, char (&buffer)[132]) noexcept {
    __try {
        for (size_t i = 0; i < 128; ++i) {
            const unsigned char c = name[i];
            if (!c) { buffer[i] = 0; return buffer; }
            if (c == '/' || c == '\\' || c == ':') return "<redacted>";
            buffer[i] = c >= 33 && c <= 126 ? char(c) : '?';
        }
        std::memcpy(buffer + 128, "...", 4);
        return buffer;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return "<unreadable>"; }
}

void LogMmeExportFailure(const void* caller, HMODULE module, LPCSTR name, DWORD error) noexcept try {
    if (!host || host->stopRequested || host->mmeDirectory.empty() || !module) return;
    const auto facade = GetModuleHandleW(L"MMDFacade.dll");
    const char* target = module == GetModuleHandleW(nullptr) ? "EXE" :
        module == facade ? "MMDFacade.dll" : module == plugins::HackAliasHandle(facade) ? "MMHack.dll(alias)" : nullptr;
    if (!target) return;
    MEMORY_BASIC_INFORMATION info{};
    if (!caller || VirtualQuery(caller, &info, sizeof(info)) != sizeof(info) || info.Type != MEM_IMAGE) return;
    const auto path = plugins::detail::ModulePathLower(static_cast<HMODULE>(info.AllocationBase));
    if (path.compare(0, host->mmeDirectory.size(), host->mmeDirectory) != 0) return;
    const auto relative = path.substr(host->mmeDirectory.size());
    auto& seen = host->mmeExportFailures[relative];
    constexpr size_t limit = 16;
    if (seen.size() > limit) return;
    const auto rva = static_cast<DWORD>(reinterpret_cast<uintptr_t>(caller) - reinterpret_cast<uintptr_t>(info.AllocationBase));
    char symbol[132]{};
    const bool ordinal = IS_INTRESOURCE(name);
    if (ordinal) std::snprintf(symbol, sizeof(symbol), "%u", unsigned(LOWORD(name)));
    char message[256]{};
    std::snprintf(message, sizeof(message), "GetProcAddress failed callerRva=0x%lX target=%s %s=%s error=%lu",
        rva, target, ordinal ? "ordinal" : "name", ordinal ? symbol : ExportNameForLog(name, symbol), error);
    if (!seen.emplace(message).second) return;
    const char* layout = host->mmeLayoutVersion == plugins::LegacyMmdVersion::V926 ? "9.26" : "9.32";
    plugins::LogLegacyMmeBinding(relative, layout, seen.size() <= limit ? message :
        "GetProcAddress failure log limit reached (16 unique failures)");
} catch (...) {}

std::shared_ptr<plugins::LegacyMainDataBinding> BindLoadedModule(Host& current, HMODULE module) {
    if (auto existing = current.sceneModules[module].lock()) return existing;
    const auto path = plugins::detail::ModulePathLower(module);
    const bool inMme = !current.mmeDirectory.empty() &&
        path.compare(0, current.mmeDirectory.size(), current.mmeDirectory) == 0;
    plugins::LegacyMmdVersion moduleVersion = current.ActiveLayoutVersion();
    if (inMme) moduleVersion = current.mmeLayoutVersion;
    else if (path.find(L"\\legacy926\\") != std::wstring::npos) moduleVersion = plugins::LegacyMmdVersion::V926;
    else if (path.find(L"\\legacy932\\") != std::wstring::npos) moduleVersion = plugins::LegacyMmdVersion::V932;
    // The effect behind a wrapper has the same process lifetime as the
    // primary effect. Its device callbacks can outlive the wrapper's own
    // reference during Cleanup. Ordinary extensions remain unloadable.
    if (inMme && module != LegacyMmeModule() && GetProcAddress(module, "OnCreateModel") &&
        !plugins::MissingMmeCallback(plugins::InspectLegacyExports(path))) {
        HMODULE pinned = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(module), &pinned))
            throw std::runtime_error("cannot retain nested MME callbacks");
        Log("nested MME callbacks retained for device lifetime");
    }
    plugins::LegacyMainDataBinding::QueryLog report;
    if (inMme) {
        const auto layout = moduleVersion == plugins::LegacyMmdVersion::V926 ? "9.26" : "9.32";
        report = [relative = path.substr(current.mmeDirectory.size()), layout](const char* message) noexcept {
            plugins::LogLegacyMmeBinding(relative, layout, message);
        };
    }
    std::shared_ptr<plugins::LegacyMainDataBinding> binding;
    try {
        using VersionRead = plugins::LegacyMainDataBinding::VersionRead;
        binding = std::make_shared<plugins::LegacyMainDataBinding>(module, true, true, moduleVersion,
            inMme ? VersionRead::WithOwnerScene : VersionRead::Isolated, report);
    } catch (const std::exception& error) {
        if (report) report(error.what());
        throw;
    }
    if (!binding->IsBound()) {
        plugins::RegisterLegacyModuleVersion(module, moduleVersion);
        if (report) report("no GetModuleHandleA/W import");
        return {};
    }
    std::weak_ptr<plugins::LegacySceneSession> scene = current.SceneFor(moduleVersion);
    std::weak_ptr<plugins::LegacySceneSession> mmeReader = inMme ? current.MmeReadSceneFor(moduleVersion)
                                                                 : std::shared_ptr<plugins::LegacySceneSession>{};
    binding->SetResolver([scene, mmeReader, inMme, module, moduleVersion]() -> std::shared_ptr<void> {
        const auto owner = scene.lock();
        if (!owner || !host || host->ExistingSceneFor(moduleVersion) != owner || host->stopRequested) return {};
        if (!inMme || (host->active && host->active->code.entry == module)) return owner->Acquire();

        // MME Initialize and private extension callbacks run outside the
        // MMDPlugin factory/event scopes. Capture only when a getter asks.
        // Use an independent, history-free view so these reads cannot open
        // a write transaction or modify another plugin's cached scene.
        if (host) {
            const auto idx = Host::LayoutIndex(moduleVersion);
            const auto signature = host->CurrentMmeReadSignature();
            if (host->mmeReadQueried[idx] && host->mmeReadRoots[idx] &&
                host->mmeReadSignatures[idx] == signature)
                return host->mmeReadRoots[idx];
        }
        const auto reader = mmeReader.lock();
        if (!reader || reader->Begin() != MMS_OK) return {};
        auto root = reader->Acquire();
        if (reader->End().result != MMS_OK) return {};
        if (host && root) {
            const auto idx = Host::LayoutIndex(moduleVersion);
            host->mmeReadQueried[idx] = true;
            host->mmeReadSignatures[idx] = host->CurrentMmeReadSignature();
            host->mmeReadRoots[idx] = root;
        }
        return root;
    });
    current.sceneModules[module] = binding;
    if (report) report("legacy scene queries bound");
    return binding;
}

bool __cdecl BeginEffectScene(void*, void**) noexcept;
bool __cdecl EndEffectScene(void*, bool) noexcept;
void __cdecl PrepareEffectWorkerScene(void* token) noexcept {
    // The provider can also install on a foreign thread. Only a verified
    // package of the current UI host may publish a new scene generation.
    auto* current = host;
    if (!current || !current->AnyScene() || current->stopRequested) return;
    const auto found = std::find_if(current->packages.begin(), current->packages.end(),
        [token](const auto& package) { return package.get() == token; });
    if (found == current->packages.end() || !*found || (*found)->retiring) return;
    const auto version = (*found)->layoutVersion;
    const auto scene = current->ExistingSceneFor(version);
    if (!scene || !current->WorkerScenesFor(version)->Publish(*current->app, *scene))
        Log("Effect worker scene unavailable during hook installation");
}
void BindSceneModules(Host& current, Session& package, const plugins::Manifest& manifest) {
    const auto version = package.layoutVersion;
    const auto activeScene = current.SceneFor(version);
    if (!activeScene) return;
    auto& workers = current.WorkerScenesFor(version);
    for (const auto module : PrivateModules(package, manifest)) {
        auto binding = current.sceneModules[module].lock();
        if (!binding) {
            binding = std::make_shared<plugins::LegacyMainDataBinding>(
                module, true, package.provider != nullptr || GetModuleHandleW(L"MMDFacade.dll") != nullptr,
                version);
            if (!binding->IsBound()) {
                plugins::RegisterLegacyModuleVersion(module, version);
                continue;
            }
            std::weak_ptr<plugins::LegacySceneSession> scene = activeScene;
            binding->SetResolver([scene, version] {
                const auto owner = scene.lock();
                auto root = owner ? owner->Acquire() : std::shared_ptr<void>{};
                if (host && host->ExistingSceneFor(version) == owner && host->active) {
                    if (root) host->active->readMainData = true;
                    else host->active->missingMainData = true;
                }
                return root;
            });
            current.sceneModules[module] = binding;
        }
        if (module == package.code.entry)
            package.eventScene.Bind(module, *binding, workers, current.window, EffectRetireMessage());
        package.sceneBindings.push_back(std::move(binding));
    }
    package.workerScenes = workers;
    if (package.provider && !package.effectHooks.SetCallbackBoundary(BeginEffectScene, EndEffectScene, PrepareEffectWorkerScene))
        throw std::runtime_error("cannot bind legacy Effect scene callback boundary");
}
class SceneCall {
    Host& current_;
    std::shared_ptr<plugins::LegacySceneSession> session_;
    std::shared_ptr<EffectWorkerScenes> workers_;
    bool ready_ = true, entered_ = false, ended_ = false;
public:
    explicit SceneCall(Host& current, bool explicitCommit = false,
                       std::optional<plugins::LegacyMmdVersion> layoutOverride = std::nullopt) noexcept : current_(current) {
        const auto version = layoutOverride.value_or(current.ActiveLayoutVersion());
        session_ = current.ExistingSceneFor(version);
        workers_ = current.WorkerScenesFor(version);
        if (session_) {
            entered_ = session_->Begin(explicitCommit ? plugins::SharedHistory::NativeIntent::ExplicitCommit :
                plugins::SharedHistory::NativeIntent::Adjustment) == MMS_OK;
            // Ordinary observers still receive their notifications while the
            // scene cannot be read, such as during project replacement.
            ready_ = entered_ || !session_->UsesHistory();
        }
    }
    ~SceneCall() { if (!ended_) Finish(false); }
    SceneCall(const SceneCall&) = delete;
    SceneCall& operator=(const SceneCall&) = delete;
    bool Ready() const noexcept { return ready_; }
    bool Finish(bool accept = true, bool handled = true, bool publishWorkerDraft = false) noexcept {
        if (ended_) return false;
        ended_ = true;
        if (entered_ && session_) {
            const auto outcome = session_->End(accept && !current_.stopRequested &&
                (!current_.active || !current_.active->retiring), handled);
            if (outcome.committed && !outcome.effectsAppliedByProvider) {
                current_.sceneEffects = current_.sceneEffects | outcome.effects;
                current_.scenePhysics |= outcome.physicsReset;
            }
            // A private edit is visible only after the outer End commits. A
            // worker invoked immediately after this callback must see that
            // edit even when no other UI Effect method is called first.
            if (!current_.stopRequested) {
                if (outcome.committed && current_.AnyWorkerTracking())
                    current_.PublishAllWorkers(true);
                else if (publishWorkerDraft && accept && !outcome.result && outcome.finishedOuterCallback && workers_)
                    workers_->Publish(*current_.app, *session_);
            }
            if (outcome.result && accept) {
                runtime_log::Write("LEGACY_MMD scene callback writeback failed: %d (committed=%d)", outcome.result, outcome.committed);
                runtime_log::Trace("LEGACY_MMD scene callback writeback failed: %d (committed=%d)", outcome.result, outcome.committed);
            }
            // A rejected ordinary light edit is a scene validation result.
            // The plugin's message callback and subsequent reads still work.
            return outcome.result == MMS_OK || (accept && !session_->UsesHistory());
        }
        return ready_;
    }
};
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
        return scene.Finish(accept, true, current.effectSceneDepth == 1 && current.AnyWorkerHasReaders());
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
    if (!current || !current->AnyScene() || current->stopRequested || current->publishingSceneEffects) return false;
    const auto found = std::find_if(current->packages.begin(), current->packages.end(),
        [token](const auto& package) { return package.get() == token; });
    if (found == current->packages.end() || !*found || (*found)->retiring || (*found)->effectHooks.PendingNow()) return false;
    try {
        // The method may itself start and join a worker. Such a worker needs
        // the state on entry; the outer Finish publishes any subsequent edit.
        if (!current->effectSceneDepth && current->AnyWorkerHasReaders())
            current->PublishAllWorkers(true);
        auto frame = std::make_unique<EffectSceneFrame>(*current, **found);
        if (!frame->scene.Ready()) return false;
        *cookie = static_cast<EffectBoundaryFrame*>(frame.release()); return true;
    } catch (...) { return false; }
}
bool __cdecl EndEffectScene(void* cookie, bool accept) noexcept {
    std::unique_ptr<EffectBoundaryFrame> frame(static_cast<EffectBoundaryFrame*>(cookie));
    return frame && frame->Finish(accept);
}
bool ExplicitSceneCommand(UINT message, WPARAM parameter) noexcept {
    return message == WM_COMMAND && HIWORD(parameter) <= 1 && LOWORD(parameter) >= WM_APP && LOWORD(parameter) < 0xc000;
}

// Balance the callbacks that received the press. No application input or
// capture is synthesized. A mode switch must not strand a hidden cursor.
void ReleaseCameraDrag(Host& current) noexcept {
    if (!current.cameraDrag) return;
    current.cameraDrag = current.cancelCamera = false;
    current.ignoreLateRelease = true;
    current.releasingCamera = true;
    for (auto& s : current.scenes) if (s) s->CancelCameraDrag();
    auto* previous = current.active;
    for (auto& package : current.packages) {
        if (!package || !package->pressedObjects) continue;
        current.active = package.get();
        SceneCall scene(current);
        if (const auto activeScene = current.ExistingSceneFor(package->layoutVersion))
            activeScene->PrepareMouseCancel();
        auto mouse = current.lastMouse;
        const auto first = package->releasedObjects;
        const auto count = package->pressedObjects;
        package->pressedObjects = package->releasedObjects = 0;
        for (size_t i = first; i < count; ++i) {
            try { Method<MouseCallback>(package->objects[i], mouseSlot)(package->objects[i], WM_LBUTTONUP, &mouse); }
            catch (...) { Log("camera cancellation callback failed"); }
        }
        scene.Finish(false);
    }
    current.active = previous;
    current.releasingCamera = false;
}

void RemoveObserverHooks(Host& current) noexcept;

void Retire(Host& current, std::unique_ptr<Session>& package) noexcept {
    if (!package) return;
    package->eventScene.Revoke();
    if (const auto s = current.ExistingSceneFor(package->layoutVersion)) s->Cancel();
    RevokeMessageOwner(*package);
    current.fileRoutes.Withdraw(package.get());
    const bool hooksDrained = package->effectHooks.RetireNow();
    const bool rewriteRequestsDrained = package->rewriteOwner.Retire();
    if (current.uiDepth || current.nativeInputs || !hooksDrained || !rewriteRequestsDrained) {
        // A nested callback may fail while an outer frame still executes code
        // from this DLL. Revoke new work now, but keep all objects/code alive.
        current.pendingRetirements = true;
        package->retirePending = true;
        return;
    }
    if (package->pressedObjects) ReleaseCameraDrag(current);
    current.active = package.get();
    SceneCall teardown(current);
    const bool processOwned = (package->object && !package->objectArray && !package->destroy) ||
                              package->profile == "dll_entry";
    bool teardownFailed = false, liveListener = false;
    try {
        bool stopFailed = false;
        if (package->abi >= 3)
            for (size_t i = 0; i < package->startedObjects; ++i) {
                try { Method<Lifecycle>(package->objects[i], stopSlot)(package->objects[i]); }
                catch (...) { stopFailed = true; }
            }
        if (stopFailed) throw std::runtime_error("legacy stop callback failed");
        // A cooperative stop can join its listener. If it did not, destroying
        // the object or unmapping code under that thread would invalidate both.
        liveListener = package->eventScene.HasReaders();
        if (liveListener) {
            runtime_log::Write("LEGACY_MMD retired with live background reader (%s)", package->id.c_str());
            runtime_log::Trace("LEGACY_MMD retired with live background reader (%s)", package->id.c_str());
        } else if (package->objectArray) package->destroyArray(package->objectArray);
        else if (package->object && package->destroy) package->destroy(package->object);
        if (processOwned) {
            runtime_log::Write("LEGACY_MMD retired process-owned object (%s)", package->id.c_str());
            runtime_log::Trace("LEGACY_MMD retired process-owned object (%s)", package->id.c_str());
        } else if (!liveListener && package->started) {
            runtime_log::Write("LEGACY_MMD stopped and destroyed (%s)", package->id.c_str());
            runtime_log::Trace("LEGACY_MMD stopped and destroyed (%s)", package->id.c_str());
        }
    } catch (...) {
        teardownFailed = true;
        Log("teardown threw; retaining loaded code until exit");
    }
    const bool retain = teardownFailed || processOwned || liveListener;
    if (retain) {
        package->code.Pin();
        // Reader TLS keeps its own detached graph. Once hooks have drained
        // a resident DLL must not pin the host's entire snapshot cache.
        package->workerScenes.reset();
        if (const auto s = current.ExistingSceneFor(package->layoutVersion); s && (teardownFailed || package->readMainData))
            package->abandonedSceneStorage = s->RetainStorage();
    }
    teardown.Finish(false);
    if (HMENU menu = GetMenu(current.window); menu && package->menuIds.Any()) {
        package->menuIds.RemoveAll([menu](unsigned id) { DeleteMenu(menu, id, MF_BYCOMMAND); });
        DrawMenuBar(current.window);
    }
    current.active = nullptr;
    const bool observer = HasUiCallbacks(*package);
    if (retain) {
        package->nextResident = residentSessions;
        residentSessions = package.release();
    } else package.reset();
    // A factory, start or runtime failure can leave only device clients.
    if (observer && current.hook && !current.stopRequested &&
        std::none_of(current.packages.begin(), current.packages.end(),
                     [](const auto& p) { return p && HasUiCallbacks(*p); }))
        RemoveObserverHooks(current);
}

bool CanDispatchUi(const Host* current) noexcept {
    if (current && current->releasingCamera) return false;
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
        if (current_.pendingRetirements) {
            current_.pendingRetirements = false;
            for (auto& package : current_.packages)
                if (package && package->retirePending) Retire(current_, package);
        }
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
        const legacy_dispatch_audit::Scope timing(&legacy_dispatch_audit::Sample::observed, !current->uiDepth);
        const UiDispatchScope dispatch(*current);
        for (auto& package : current->packages) {
            if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
            // A synchronous close from the observer must wait until it returns.
            const ScopedSceneCloseDeferral deferClose(*current->app);
            auto message = original;
            current->active = package.get();
            SceneCall scene(*current,
                current->ExistingSceneFor(package->layoutVersion) && current->ExistingSceneFor(package->layoutVersion)->UsesHistory() &&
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
    if (!CanDispatchUi(current) || !current->hook) return {};
    const legacy_dispatch_audit::Scope timing(&legacy_dispatch_audit::Sample::windows, !current->uiDepth);
    const ScopedSceneCloseDeferral deferClose(*current->app);
    const UiDispatchScope dispatch(*current);
    WindowResult result{};
    for (auto& package : current->packages) {
        if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
        current->active = package.get();
        const bool ownedCommand = message == WM_COMMAND &&
            package->menuIds.ObservesCommand(LOWORD(wp), HIWORD(wp), lp != 0, window == current->window);
        SceneCall scene(*current, ownedCommand ||
            (current->ExistingSceneFor(package->layoutVersion) && current->ExistingSceneFor(package->layoutVersion)->UsesHistory() && ExplicitSceneCommand(message, wp))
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

UINT McpQueryMessage() noexcept {
    static const UINT message = RegisterWindowMessageW(L"MikuMikuStudio.LegacyMcpQuery");
    return message;
}

std::string LegacySjisToUtf8(const char* raw, size_t maxLen) {
    if (!raw || !maxLen) return {};
    size_t len = 0;
    while (len < maxLen && raw[len] != '\0') ++len;
    if (!len) return {};
    const int wlen = MultiByteToWideChar(932, 0, raw, static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(932, 0, raw, static_cast<int>(len), wide.data(), wlen);
    const int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return {};
    std::string out(static_cast<size_t>(ulen), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, out.data(), ulen, nullptr, nullptr);
    return out;
}

std::string LegacyWidePtrToUtf8(const wchar_t* wide) {
    if (!wide || !*wide) return {};
    const int ulen = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (ulen <= 1) return {};
    std::string out(static_cast<size_t>(ulen - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), ulen, nullptr, nullptr);
    return out;
}

std::string BuildMcpSceneSummaryJson(MMDApp* app, std::string_view op) {
    if (!app) return "{\"ok\":false}\n";
    const DWORD pid = GetCurrentProcessId();
    const auto hwndVal = reinterpret_cast<std::uintptr_t>(app->MainWindow());
    const bool english = app->IsEnglishUI();
    const int frame = app->CurrentFrame();
    if (op == "ping") {
        return "{\"ok\":true,\"pid\":" + std::to_string(pid) +
               ",\"hwnd\":" + std::to_string(hwndVal) +
               ",\"english\":" + (english ? "true" : "false") +
               ",\"frame\":" + std::to_string(frame) + "}\n";
    }
    std::string json;
    json.reserve(4096);
    json += "{\"ok\":true,\"pid\":";
    json += std::to_string(pid);
    json += ",\"hwnd\":";
    json += std::to_string(hwndVal);
    json += ",\"english\":";
    json += english ? "true" : "false";
    json += ",\"frame\":";
    json += std::to_string(frame);
    json += ",\"selected_model\":";
    json += std::to_string(static_cast<int>(app->SelectedModelSlot()));
    json += ",\"operation_mode\":0,\"models\":[";
    bool firstModel = true;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* raw = app->ModelSlot(slot);
        if (!raw) continue;
        const auto* model = reinterpret_cast<const mdl::ModelRecord*>(raw);
        std::string nameJa = LegacyWidePtrToUtf8(model->pmxTextBuffers[0]);
        if (nameJa.empty()) nameJa = LegacySjisToUtf8(model->name, sizeof(model->name));
        std::string nameEn = LegacyWidePtrToUtf8(model->pmxTextBuffers[1]);
        if (nameEn.empty()) nameEn = LegacySjisToUtf8(model->nameEn, sizeof(model->nameEn));
        if (!firstModel) json += ',';
        firstModel = false;
        json += "{\"index\":";
        json += std::to_string(slot);
        json += ",\"name_ja\":\"";
        json += plugins::detail::JsonEscapeMcp(nameJa);
        json += "\",\"name_en\":\"";
        json += plugins::detail::JsonEscapeMcp(nameEn);
        json += "\",\"selected_bone\":";
        json += std::to_string(model->selectedBone);
        json += ",\"bones\":[";
        if (model->boneTable && model->boneCount > 0 && model->boneCount <= 65535) {
            for (std::uint32_t b = 0; b < model->boneCount; ++b) {
                if (b) json += ',';
                const auto& bone = model->boneTable[b];
                std::string bname = english ? LegacyWidePtrToUtf8(bone.enText) : LegacyWidePtrToUtf8(bone.jpText);
                if (bname.empty()) bname = LegacyWidePtrToUtf8(bone.jpText);
                if (bname.empty()) bname = english ? LegacySjisToUtf8(bone.nameEn, sizeof(bone.nameEn)) : LegacySjisToUtf8(bone.name, sizeof(bone.name));
                if (bname.empty()) bname = LegacySjisToUtf8(bone.name, sizeof(bone.name));
                json += '"';
                json += plugins::detail::JsonEscapeMcp(bname);
                json += '"';
            }
        }
        json += "]}";
    }
    json += "]}\n";
    return json;
}

struct McpUiQueryRequest {
    std::string_view op;
    std::string response;
};

LRESULT CALLBACK ObserveMainWindow(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (host && host->cameraDrag && host->window == window &&
        (message == WM_KILLFOCUS || message == WM_CANCELMODE || message == WM_ENTERMENULOOP ||
         message == WM_NCDESTROY || message == WM_CLOSE || message == WM_COMMAND ||
         (message == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || (message == WM_ACTIVATEAPP && !wp) ||
         (message == WM_CAPTURECHANGED && GetCapture() != window) ||
         (message == WM_KEYDOWN && wp == VK_ESCAPE))) {
        host->cancelCamera = true;
        if (host->busy) {
            host->CancelAllScenes();
        } else {
            const UiDispatchScope dispatch(*host);
            ReleaseCameraDrag(*host);
        }
    }
    if (message == WM_KILLFOCUS || message == WM_CANCELMODE || (message == WM_ACTIVATEAPP && !wp)) {
        if (host && window == host->window)
            for (auto& package : host->packages)
                if (package) package->cameraKeysDown.reset();
    }
    if (message == McpQueryMessage()) {
        if (auto* req = reinterpret_cast<McpUiQueryRequest*>(lp); req && host && host->app && !host->stopRequested) {
            try { req->response = BuildMcpSceneSummaryJson(host->app, req->op); }
            catch (...) { req->response = "{\"ok\":false}\n"; }
            return 1;
        }
        return 0;
    }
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
    const bool pointerClaimed = host && host->window == window && plugins::UiPointerActive(host->app);
    const bool nativeTerminal = message == WM_LBUTTONUP || message == WM_CANCELMODE ||
        message == WM_KILLFOCUS || (message == WM_CAPTURECHANGED && GetCapture() != window) ||
        (message == WM_KEYDOWN && wp == VK_ESCAPE) || (message == WM_ACTIVATEAPP && !wp);
    const bool curveClaimed = nativeTerminal && host && host->window == window &&
        (curve_host::ValueDragActive(*host->app) || host->app->PendingTimelineSelectionRow() != TimelineSelectionRow::None);
    const auto result = DispatchWindow(window, message, wp, lp);
    // A legacy consumer can veto the terminal message before MainWndProc.
    // Cancel an existing host gesture without offering a second press or
    // committing a release the consumer suppressed.
    if (result.first && pointerClaimed && host && host->window == window &&
        plugins::UiPointerActive(host->app) && message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK)
        plugins::HandleUiPointer(host->app, window, message, wp, lp, false);
    if (result.first && curveClaimed && host && host->window == window)
        curve_host::CancelNativeCurveDrag(*host->app);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, ObserveMainWindow, id);
        if (host && host->window == window) host->windowSubclass = false;
        publicWindow.store(nullptr);
    }
    const auto value = result.first ? result.second : DefSubclassProc(window, message, wp, lp);
    // Native open/new/navigation executes in the underlying window procedure,
    // after DispatchWindow has returned. It can also stop/destroy this host.
    if (auto* current = host; current && current->window == window && current->windowSubclass &&
        !current->busy && !current->stopRequested && current->AnyScene())
        current->PublishAllHostChanges();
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
    const legacy_dispatch_audit::Scope timing(&legacy_dispatch_audit::Sample::queued, !current->uiDepth);
    const ScopedSceneCloseDeferral deferClose(*current->app);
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

// A thread mouse hook describes one action for the whole MMD window.
// All observers see the same live projection and make one atomic adjustment.
template<class Invoke>
bool DispatchCameraMouse(Host& current, int code, WPARAM message, const MOUSEHOOKSTRUCT& mouse, Invoke& invoke) noexcept {
    using Action = plugins::LegacySceneSession::MouseAction;
    if (!current.sceneHistory || current.AnySceneUsesHistory() ||
        (message != WM_LBUTTONDOWN && message != WM_MOUSEMOVE && message != WM_LBUTTONUP)) return false;
    const bool press = message == WM_LBUTTONDOWN;
    if (message == WM_LBUTTONUP && current.ignoreLateRelease) {
        if (code == HC_ACTION) current.ignoreLateRelease = false;
        return true;
    }
    if (press && code == HC_ACTION) current.ignoreLateRelease = false;
    if (!press && !current.cameraDrag) return false;
    if (press) {
        bool anyRetained = false;
        for (auto& s : current.scenes) if (s && s->RetainStorage()) anyRetained = true;
        if (!anyRetained) return false;
    }
    // MouseProc has no hook-code argument. A peek must not start, advance or
    // finish a drag twice. Nested input cancels the outer uncommitted sample.
    if (code != HC_ACTION) return true;
    if (current.uiDepth != 1 || current.effectSceneDepth || current.cancelCamera || (press && current.cameraDrag)) {
        if (current.cameraDrag) { current.cancelCamera = true; current.CancelAllScenes(); }
        return true;
    }
    auto* app = current.app;
    const auto window = current.window;
    bool eligible = mouse.hwnd == window && GetFocus() == window && IsWindowEnabled(window) &&
        !app->FloatingWindow() && !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000);
    if (press && eligible) {
        POINT point = mouse.pt;
        eligible = mouse.wHitTestCode == HTCLIENT && !GetCapture() && ScreenToClient(window, &point) &&
            PtInRect(&app->ViewportRect(), point) && !HitTestViewportTool(app, point.x, point.y);
        if (eligible && !app->CameraMode() && !app->PlaybackActive() &&
            shortcut_settings::MatchesSurfacePick(VK_LBUTTON, (GetKeyState(VK_SHIFT) & 0x8000) ? MK_SHIFT : 0))
            eligible = false;
    }
    const auto action = press ? Action::Press : message == WM_MOUSEMOVE ? Action::Move : Action::Release;
    current.lastMouse = mouse;
    bool anyAdmitted = false;
    bool valid = true;
    constexpr plugins::LegacyMmdVersion kLayouts[2] = {
        plugins::LegacyMmdVersion::V932, plugins::LegacyMmdVersion::V926};
    for (const auto layoutVer : kLayouts) {
        const auto activeScene = current.ExistingSceneFor(layoutVer);
        if (!activeScene) continue;
        const bool hasLayoutPackage = std::any_of(current.packages.begin(), current.packages.end(),
            [layoutVer](const auto& pkg) {
                return pkg && pkg->started && !pkg->retiring && HasUiCallbacks(*pkg) &&
                       pkg->layoutVersion == layoutVer;
            });
        if (!hasLayoutPackage) continue;
        SceneCall scene(current, false, layoutVer);
        const bool admitted = activeScene->PrepareMouseInput(action, eligible);
        if (!admitted && !press) {
            current.cancelCamera = true;
            scene.Finish(false);
            break;
        }
        anyAdmitted |= admitted;
        if (admitted) current.cameraDrag = true;
        for (auto& package : current.packages) {
            if (!package || !package->started || package->retiring || !HasUiCallbacks(*package) ||
                package->layoutVersion != layoutVer) continue;
            current.active = package.get();
            try {
                for (auto object : package->objects) {
                    if (press && admitted) ++package->pressedObjects;
                    if (action == Action::Release) ++package->releasedObjects;
                    invoke(object);
                    if (current.stopRequested || package->retiring) break;
                }
            } catch (...) {
                valid = false;
                Log("mouse callback threw; stopping package");
            }
            if (!valid) Retire(current, package);
            current.active = nullptr;
            if (!valid || current.stopRequested || current.cancelCamera) break;
        }
        scene.Finish(admitted && valid && !current.cancelCamera);
        if (!valid || current.stopRequested || current.cancelCamera) break;
    }
    if (press) current.cameraDrag = anyAdmitted && valid && !current.cancelCamera;
    if (action == Action::Release) {
        if (!valid || current.stopRequested || current.cancelCamera) {
            ReleaseCameraDrag(current);
            current.ignoreLateRelease = false;
        } else {
            for (auto& package : current.packages)
                if (package) package->pressedObjects = package->releasedObjects = 0;
            current.cameraDrag = false;
        }
    }
    return true;
}

template<class Invoke>
void DispatchInput(Invoke invoke, int code, WPARAM key, LPARAM flags, MOUSEHOOKSTRUCT* mouse = nullptr) noexcept {
    auto* current = host;
    if (!CanDispatchUi(current)) return;
    const legacy_dispatch_audit::Scope timing(&legacy_dispatch_audit::Sample::input, !current->uiDepth);
    const ScopedSceneCloseDeferral deferClose(*current->app);
    const UiDispatchScope dispatch(*current);
    if (mouse && DispatchCameraMouse(*current, code, key, *mouse, invoke)) return;
    for (auto& package : current->packages) {
        if (!package || !package->started || package->retiring || !HasUiCallbacks(*package)) continue;
        current->active = package.get();
        SceneCall scene(*current);
        if (!scene.Ready()) { current->active = nullptr; continue; }
        if (!mouse && package->readMainData && current->ExistingSceneFor(package->layoutVersion)) {
            // A shortcut or edit-control keystroke can be released after the
            // modifier or focus has changed. Only continue an admitted press.
            auto& down = package->cameraKeysDown;
            const bool action = code == HC_ACTION && key < down.size();
            const bool release = (HIWORD(flags) & KF_UP) != 0;
            const bool continuation = release || (HIWORD(flags) & KF_REPEAT) != 0;
            const bool eligible = action && (!continuation || down[key]) && GetFocus() == current->window &&
                IsWindowEnabled(current->window) && !(GetKeyState(VK_CONTROL) & 0x8000) &&
                !(GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_LWIN) & 0x8000) &&
                !(GetKeyState(VK_RWIN) & 0x8000);
            const bool allowed = current->ExistingSceneFor(package->layoutVersion)->PrepareKeyboardInput(eligible);
            if (action) down[key] = allowed && !release;
        }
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
        MOUSEHOOKSTRUCT legacyMouse = mouse;
        bool useLegacyCopy = false;
        if (auto* current = host; current && current->app && mouse.hwnd == current->window &&
            (current->app->shellActive || current->app->hiddenWorkspaceRegions != 0 ||
             ui_scale::Percent() != 100 || current->app->SidebarWidth() != 242)) {
            POINT clientPt = mouse.pt;
            RECT client{};
            if (ScreenToClient(current->window, &clientPt) &&
                GetClientRect(current->window, &client) && client.right > 0 && client.bottom > 0) {
                MmsUiGeometryApiV1 geo{}; MmsUiTimelineApiV1 tl{};
                MmsUiCurveApiV1 curve{}; MmsUiCanvasGeometryApiV1 canvas{};
                plugins::LegacyCoordTargetBundle bundle{};
                if (plugins::ReadFacadeUiCoordApis(&geo, &tl, &curve, &canvas) == MMS_OK) {
                    bundle.geometry = &geo;
                    bundle.timeline = &tl;
                    bundle.curve = &curve;
                    bundle.canvasGeometry = &canvas;
                }
                bundle.viewportRect = current->app->ViewportRect();
                bundle.viewportVisible = !IsRectEmpty(&bundle.viewportRect) &&
                                         (!current->app->shellActive || current->app->shellViewportVisible);
                plugins::ClassicMmdLayoutRef ref{};
                ref.clientWidth = client.right;
                ref.clientHeight = client.bottom;
                ref.firstFrame = current->app->TimelineStartFrame();
                plugins::LegacyResolvedInverse inv{};
                if (plugins::ResolveLegacyCoordInverse(
                        bundle, ref, {double(clientPt.x), double(clientPt.y)}, inv) ==
                    plugins::LegacyCoordStatus::Ok) {
                    POINT mapped{static_cast<LONG>(std::lround(inv.classicClientPx.x)),
                                 static_cast<LONG>(std::lround(inv.classicClientPx.y))};
                    if (ClientToScreen(current->window, &mapped)) {
                        legacyMouse.pt = mapped;
                        useLegacyCopy = true;
                    }
                }
            }
        }
        auto& targetMouse = useLegacyCopy ? legacyMouse : mouse;
        DispatchInput([&](void* object) {
            const auto before = targetMouse;
            try { Method<MouseCallback>(object, mouseSlot)(object, message, &targetMouse); }
            catch (...) { targetMouse = before; throw; }
        }, code, message, data, &targetMouse);
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK ObserveKeyboard(int code, WPARAM key, LPARAM flags) {
    if (code >= 0) DispatchInput([&](void* object) {
        Method<KeyboardCallback>(object, keyboardSlot)(object, key, flags);
    }, code, key, flags);
    return CallNextHookEx(nullptr, code, key, flags);
}

// Only MMDPluginDLL3 and derived interfaces have Windows observer slots.
// Device-only installations still need the main-window subclass for lifetime
// and effect retirement messages, but do not need five thread hooks.
void RemoveObserverHooks(Host& current) noexcept {
    for (auto* slot : {&current.hook, &current.messageFilterHook, &current.getMessageHook,
                       &current.mouseHook, &current.keyboardHook}) {
        if (*slot) UnhookWindowsHookEx(*slot);
        *slot = nullptr;
    }
}
void InstallObserverHooks(Host& current) {
    if (current.hook) return;
    try {
        current.hook = SetWindowsHookExW(WH_CALLWNDPROC, ObserveMessage, nullptr, GetCurrentThreadId());
        if (!current.hook) throw std::runtime_error("legacy MMDPlugin window observer hook failed");
        current.messageFilterHook = SetWindowsHookExW(WH_MSGFILTER, FilterMessage, nullptr, GetCurrentThreadId());
        if (!current.messageFilterHook) throw std::runtime_error("legacy MMDPlugin message filter hook failed");
        current.getMessageHook = SetWindowsHookExW(WH_GETMESSAGE, RetrieveMessage, nullptr, GetCurrentThreadId());
        if (!current.getMessageHook) throw std::runtime_error("legacy MMDPlugin message retrieval hook failed");
        current.mouseHook = SetWindowsHookExW(WH_MOUSE, ObserveMouse, nullptr, GetCurrentThreadId());
        if (!current.mouseHook) throw std::runtime_error("legacy MMDPlugin mouse hook failed");
        current.keyboardHook = SetWindowsHookExW(WH_KEYBOARD, ObserveKeyboard, nullptr, GetCurrentThreadId());
        if (!current.keyboardHook) throw std::runtime_error("legacy MMDPlugin keyboard hook failed");
    } catch (...) {
        RemoveObserverHooks(current);
        throw;
    }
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
    // A legacy provider can first install a method from a worker. Prepare its
    // initial CPU snapshot at the UI compile boundary as well as installation.
    if (current->AnyScene()) current->PublishAllWorkers(false);
    DWORD compilerError = incomingError;
    HRESULT result = E_FAIL;
    {
        const ScopedSceneCloseDeferral deferClose(*current->app);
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
        if (!current->stopRequested && current->uiDepth == 1 && current->AnyScene() && current->AnyWorkerHasReaders())
            current->PublishAllWorkers(true);
        // Scope destruction follows the compiler and all post callbacks, so
        // pointers supplied by a stopped/retired plugin cannot dangle mid-call.
    }
    SetLastError(compilerError);
    return result;
}

void Start(MMDApp* app) noexcept {
    if (host || !app || !app->MainWindow() || !app->Renderer() || !app->Renderer()->device) return;
    if (GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId()) return;
    const ScopedSceneCloseDeferral deferClose(*app);
    struct Errors {
        MMDApp* app;
        HWND window;
        struct Entry { std::string context, reason; };
        std::vector<Entry> messages;
        void Add(std::string reason, std::string context = {}) {
            messages.push_back({std::move(context), std::move(reason)});
        }
        ~Errors() {
            if (messages.empty() || !runtime_log::ErrorDialogsEnabled()) return;
            try {
                std::wstring text;
                for (const auto& entry : messages) {
                    if (text.size() > 12000) break;
                    if (!text.empty()) text += L"\n\n";
                    text += plugins::Wide(entry.context);
                    text += plugins::StartupDiagnosticText(app->EnglishUI(), entry.reason);
                }
                ShowUiMessageBox(app, window, text.c_str(),
                            UiText3(app, L"MMDFacade：旧プラグインの読み込みに失敗しました",
                                    L"MMDFacade: Failed to load legacy plugin",
                                    L"MMDFacade：旧插件加载失败"),
                            MB_OK | MB_ICONERROR);
            } catch (...) {}
        }
    } errors{app, app->MainWindow()};
    try {
        const auto install = local_data::ExecutableDirectory();
        if (install.empty()) return;
        const auto discovered = plugins::Discover(install / L"plugins");
        for (const auto& diagnostic : discovered.diagnostics) Log(diagnostic);
        for (const auto& message : discovered.errors) {
            // Discovery prepends the absolute manifest/DLL path to the diagnostic.
            const auto split = message.find(": ");
            if (split != std::string::npos && (message[1] == ':' || message.rfind("\\\\", 0) == 0))
                errors.Add(message.substr(split + 2), message.substr(0, split + 2));
            else errors.Add(message);
        }
        std::vector<std::string> duplicates;
        const auto order = plugins::Resolve(discovered, {}, &duplicates);
        for (const auto& id : duplicates) {
            constexpr auto reason = "duplicate plugin identity; select one installed copy";
            Log(id + ": " + reason);
            errors.Add(reason, id + ": ");
        }
        std::vector<const plugins::Manifest*> packages;
        for (const auto index : order) {
            const auto& candidate = discovered.packages[index];
            if (candidate.kind == plugins::Manifest::Kind::LegacyMmdPlugin) packages.push_back(&candidate);
        }
        const HMODULE mmeModule = LegacyMmeModule();
        if (packages.empty() && !mmeModule) return;
        std::set<std::wstring> entryPaths;
        for (const auto* package : packages) entryPaths.insert(plugins::Lower(package->entry.native()));

        auto current = std::make_unique<Host>();
        current->app = app;
        current->window = app->MainWindow();
        current->sceneHistory = plugins::BoundNativePoseHistory(app);
        const auto scope = current->sceneHistory ? plugins::LegacySceneSession::Scope::Migration :
            plugins::LegacySceneSession::Scope::Ordinary;
        if (!current->sceneHistory) current->sceneHistory = plugins::NativeHistory(app);
        current->sceneScope = scope;
        current->layoutVersion = discovered.config.legacyMmdVersion;
        bool has926 = false, has932 = false;
        for (const auto* pkg : packages) {
            if (pkg->legacyMmdVersion == plugins::LegacyMmdVersion::V926) has926 = true;
            else has932 = true;
        }
        if (mmeModule) {
            const auto path = plugins::detail::ModulePathLower(mmeModule);
            const auto separator = path.find_last_of(L'\\');
            if (separator != std::wstring::npos) current->mmeDirectory = path.substr(0, separator + 1);
            const auto& mmeStatus = plugins::LegacyMmeStatus();
            const auto mmeSourcePath = plugins::Lower(mmeStatus.packageEntry.native());
            if (mmeSourcePath.find(L"\\legacy926\\") != std::wstring::npos ||
                path.find(L"\\legacy926\\") != std::wstring::npos)
                current->mmeLayoutVersion = plugins::LegacyMmdVersion::V926;
            else if (mmeSourcePath.find(L"\\legacy932\\") != std::wstring::npos ||
                     path.find(L"\\legacy932\\") != std::wstring::npos)
                current->mmeLayoutVersion = plugins::LegacyMmdVersion::V932;
            else
                current->mmeLayoutVersion = current->layoutVersion;
            if (current->mmeLayoutVersion == plugins::LegacyMmdVersion::V926) has926 = true;
            else has932 = true;
            (void)current->MmeReadSceneFor(current->mmeLayoutVersion);
        }
        if (has932 || !has926) (void)current->SceneFor(plugins::LegacyMmdVersion::V932);
        if (has926) (void)current->SceneFor(plugins::LegacyMmdVersion::V926);
        if (has926 && has932) Log("MMD x64 dual layouts 9.26 + 9.32");
        else Log(has926 ? "MMD x64 layout 9.26" : "MMD x64 layout 9.32");
        current->packages.reserve(packages.size());
        host = current.release();
        publicWindow.store(host->window);
        if (!host->mmeDirectory.empty()) plugins::legacyExportFailureObserver = LogMmeExportFailure;
        plugins::SetLegacyDynamicModuleObserver([](HMODULE module) noexcept -> std::shared_ptr<plugins::LegacyMainDataBinding> {
            auto* currentHost = host;
            if (!currentHost || !currentHost->AnyScene() || currentHost->stopRequested || !module) return {};
            try {
                return BindLoadedModule(*currentHost, module);
            } catch (const std::exception& e) {
                Log(std::string("dynamic legacy module scene binding skipped: ") + e.what());
                return {};
            } catch (...) {
                return {};
            }
        });
        host->windowSubclass = SetWindowSubclass(host->window, ObserveMainWindow,
            reinterpret_cast<UINT_PTR>(&ObserveMainWindow), 0) != FALSE;
        if (!host->windowSubclass) throw std::runtime_error("legacy MMDPlugin main-window observer failed");
        {
            const std::wstring pipeName = L"\\\\.\\pipe\\mms-legacy-mcp-" + std::to_wstring(GetCurrentProcessId());
            const HWND targetWindow = host->window;
            host->mcpPipe.Start(pipeName, [targetWindow](std::string_view op) -> std::string {
                McpUiQueryRequest req{op, "{\"ok\":false}\n"};
                DWORD_PTR ignored = 0;
                if (IsWindow(targetWindow) &&
                    SendMessageTimeoutW(targetWindow, McpQueryMessage(), 0,
                                        reinterpret_cast<LPARAM>(&req),
                                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &ignored) != 0) {
                    return req.response;
                }
                return "{\"ok\":false}\n";
            });
            plugins::SetLegacyMcpBridgeActive(host->window, install / L"cache" / L"mmd_mcp_shim", pipeName);
        }
        if (mmeModule) {
            if (const HMODULE facade = GetModuleHandleW(L"MMDFacade.dll")) {
                if (plugins::AttachFacadeNativeClient(facade) != MMS_OK)
                    Log("cannot attach Facade native services for loaded MME module");
            }
            plugins::ReleaseLegacyMmeHandleRoutes();
            try {
                host->mmeBinding = BindLoadedModule(*host, mmeModule);
                if (!host->mmeBinding) plugins::RestoreLegacyMmeHandleRoutes();
            } catch (const std::exception& e) {
                plugins::RestoreLegacyMmeHandleRoutes();
                Log(std::string("loaded MME scene binding skipped: ") + e.what());
            }
        }
        if (mmeModule && !IsResident(mmeModule) && GetProcAddress(mmeModule, "version")) {
            const auto& mmeStatus = plugins::LegacyMmeStatus();
            if (!mmeStatus.packageEntry.empty()) {
                try {
                    const auto mmeExports = plugins::InspectLegacyExports(mmeStatus.packageEntry);
                    if (plugins::HasUsableLegacyFactory(mmeExports)) {
                        auto& package = host->packages.emplace_back(std::make_unique<Session>());
                        package->id = mmeStatus.id.empty() ? "org.mikumikustudio.legacy.mme" : mmeStatus.id;
                        package->layoutVersion = host->mmeLayoutVersion;
                        package->abi = 0;
                        package->profile = "mmd_plugin_auto";
                        package->messageWindow = host->window;
                        package->code.entry = mmeModule;
                        package->provider = GetModuleHandleW(L"MMDFacade.dll");
                        host->active = package.get();
                        bool failed = false;
                        try {
                            package->deviceClient.Bind(mmeModule);
                            SceneCall scene(*host);
                            if (!scene.Ready()) throw std::runtime_error("legacy scene unavailable during hybrid MME factory");
                            const auto version = reinterpret_cast<Version>(GetProcAddress(mmeModule, "version"));
                            const int reportedAbi = version ? version() : 0;
                            package->CheckStartupScene();
                            if (reportedAbi < 1 || reportedAbi > 4)
                                throw std::runtime_error("unsupported hybrid legacy plugin version; expected ABI 1 through 4");
                            package->abi = unsigned(reportedAbi);
                            package->profile = reportedAbi == 1 ? "device_reset_v1" : reportedAbi == 2 ? "device_reset_v2" :
                                reportedAbi == 3 ? "window_observer_v3" : "window_observer_v4";
                            const auto factory = plugins::SelectLegacyFactory(mmeExports, package->abi);
                            if (!factory.Available(mmeExports))
                                throw std::runtime_error("hybrid legacy plugin version does not match factory exports");
                            const auto create = GetProcAddress(mmeModule, factory.create);
                            const auto destroy = factory.destroy ? GetProcAddress(mmeModule, factory.destroy) : nullptr;
                            if (!create || (factory.destroy && !destroy))
                                throw std::runtime_error("hybrid legacy plugin missing factory entry");
                            PrepareEffectCompiler(*package);
                            if (host->stopRequested) throw std::runtime_error("host closed during hybrid plugin load");
                            if (HasUiCallbacks(*package)) InstallObserverHooks(*host);
                            auto* factoryDevice = app->Renderer()->device;
                            if (factory.array) {
                                package->destroyArray = reinterpret_cast<DestroyArray>(destroy);
                                int count = 0;
                                package->objectArray = reinterpret_cast<CreateArray>(create)(factoryDevice, &count);
                                if (!package->objectArray || count <= 0 || count > 4096)
                                    throw std::runtime_error("hybrid factory returned invalid object array");
                                for (int i = 0; i < count; ++i) {
                                    const auto object = package->objectArray[i];
                                    if (!object || std::find(package->objects.begin(), package->objects.end(), object) != package->objects.end())
                                        throw std::runtime_error("hybrid factory returned invalid object array");
                                    package->objects.push_back(object);
                                }
                                package->object = package->objects.front();
                            } else {
                                package->destroy = reinterpret_cast<Destroy>(destroy);
                                package->object = reinterpret_cast<Create>(create)(factoryDevice);
                                if (!package->object) throw std::runtime_error("hybrid factory returned null");
                                package->objects.push_back(package->object);
                            }
                            if (host->stopRequested) throw std::runtime_error("host closed during hybrid plugin creation");
                            package->CheckStartupScene();
                            PrepareEffectCompiler(*package);
                            if (!scene.Finish()) throw std::runtime_error("hybrid factory scene writeback rejected");
                            Log(package->id + " hybrid MMDPlugin interface attached on loaded MME module");
                        } catch (const std::exception& e) {
                            failed = true;
                            Log(package->id + " hybrid MMDPlugin startup failed: " + e.what());
                        } catch (...) {
                            failed = true;
                            Log(package->id + " hybrid MMDPlugin startup failed");
                        }
                        host->active = nullptr;
                        if (failed) {
                            package->code.entry = nullptr;
                            Retire(*host, package);
                        }
                    }
                } catch (const std::exception& e) {
                    Log(std::string("hybrid MME export inspection skipped: ") + e.what());
                }
            }
        }
        for (const auto* manifest : packages) {
            auto& package = host->packages.emplace_back(std::make_unique<Session>());
            package->id = manifest->id;
            package->layoutVersion = manifest->legacyMmdVersion;
            package->abi = manifest->major;
            package->profile = manifest->legacyProfile;
            package->messageWindow = host->window;
            host->active = package.get();
            bool failed = false;
            try {
                const auto image = plugins::PrepareLegacyMmdImage(*manifest, install);
                package->code = host->loader.Load(image.manifest, [](const std::string& message) { Log(message); }, {}, image.facade);
                if (IsResident(package->code.entry)) {
                    Log(package->id + " already retired; restart the process to load it again");
                    host->active = nullptr;
                    package.reset();
                    continue;
                }
                if (!image.facade.empty()) {
                    for (const auto& module : package->code.modules)
                        if (plugins::Lower(module->path.filename().native()) == L"mmdfacade.dll") package->provider = module->handle;
                    if (package->provider && plugins::AttachFacadeNativeClient(package->provider) != MMS_OK)
                        throw std::runtime_error("cannot attach Facade native services");
                    package->moduleImports.BindSources(image, package->code);
                    package->moduleImports.Bind(PrivateModules(*package, image.manifest), false);
                }
                RegisterMessageOwner(*package, image.manifest, entryPaths);
                const auto module = package->code.entry;
                package->deviceClient.Bind(module);
                for (const auto& other : host->packages)
                    if (other && other.get() != package.get() && other->code.entry == module)
                        throw std::runtime_error("legacy MMDPlugin DLL is already active in another package");
                BindSceneModules(*host, *package, image.manifest);
                if (package->profile == "dll_entry") {
                    if (host->stopRequested) throw std::runtime_error("host closed during plugin load");
                    PrepareEffectCompiler(*package);
                    Log(package->id + " loaded (dll_entry)");
                } else {
                SceneCall scene(*host);
                if (!scene.Ready()) throw std::runtime_error("legacy scene unavailable during factory");
                const auto version = reinterpret_cast<Version>(GetProcAddress(module, "version"));
                const int reportedAbi = version ? version() : 0;
                package->CheckStartupScene();
                if (package->profile == "mmd_plugin_auto") {
                    if (reportedAbi < 1 || reportedAbi > 4)
                        throw std::runtime_error("unsupported legacy plugin version; expected ABI 1 through 4");
                    package->abi = unsigned(reportedAbi);
                    package->profile = reportedAbi == 1 ? "device_reset_v1" : reportedAbi == 2 ? "device_reset_v2" :
                        reportedAbi == 3 ? "window_observer_v3" : "window_observer_v4";
                }
                const auto exports = plugins::InspectLegacyExports(image.manifest.entry);
                const auto factory = plugins::SelectLegacyFactory(exports, package->abi);
                constexpr auto mismatch = "legacy MMDPlugin version does not match the selected profile factory and destroy exports";
                if (!version || reportedAbi != int(package->abi) || !factory.Available(exports))
                    throw std::runtime_error(mismatch);
                const auto create = GetProcAddress(module, factory.create);
                const auto destroy = factory.destroy ? GetProcAddress(module, factory.destroy) : nullptr;
                if (!create || (factory.destroy && !destroy)) throw std::runtime_error(mismatch);
                PrepareEffectCompiler(*package);
                if (host->stopRequested) throw std::runtime_error("host closed during plugin load");
                if (HasUiCallbacks(*package)) InstallObserverHooks(*host);
                auto* factoryDevice = app->Renderer()->device;
                if (factory.array) {
                    package->destroyArray = reinterpret_cast<DestroyArray>(destroy);
                    int count = 0;
                    package->objectArray = reinterpret_cast<CreateArray>(create)(factoryDevice, &count);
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
                    package->destroy = reinterpret_cast<Destroy>(destroy);
                    package->object = reinterpret_cast<Create>(create)(factoryDevice);
                    if (!package->object) throw std::runtime_error("legacy MMDPlugin factory refused the host");
                    package->objects.push_back(package->object);
                }
                if (host->stopRequested) throw std::runtime_error("host closed during plugin creation");
                package->CheckStartupScene();
                // A factory can load a compiler that was not in its imports.
                PrepareEffectCompiler(*package);
                if (!scene.Finish()) throw std::runtime_error("legacy factory scene writeback rejected");
                }
            } catch (const plugins::MissingLegacyMmdProvider& error) {
                Log(manifest->id + ": " + error.what());
                failed = true;
            } catch (const std::exception& error) {
                errors.Add(error.what(), manifest->id + "\n" + plugins::Utf8(manifest->entry.native()) + "\n");
                runtime_log::Write("LEGACY_MMD startup failed: %s (%s)", error.what(), manifest->id.c_str());
                runtime_log::Trace("LEGACY_MMD startup failed: %s (%s)", error.what(), manifest->id.c_str());
                failed = true;
            } catch (...) {
                errors.Add("legacy plugin startup threw an unknown exception", manifest->id + ": "); Log("startup threw");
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
                    package->CheckStartupScene();
                    if (host->stopRequested) break;
                }
                if (!host->stopRequested) {
                    PrepareEffectCompiler(*package);
                    Log(package->id + " started (" + package->profile + ")");
                }
                if (!scene.Finish()) throw std::runtime_error("legacy start scene writeback rejected");
            } catch (...) {
                errors.Add("start callback failed", package->id + ": ");
                Log(package->id + ": start callback failed");
                Log("start callback threw; retiring package"); failed = true;
            }
            if (failed) Retire(*host, package);
            host->active = nullptr;
        }
        MakeIdle(*host);
        // An MME wrapper can load its first extension in BeginScene, after
        // Start returns, without exporting any MMDPlugin factory.
        if (host->stopRequested || (!mmeModule && std::none_of(host->packages.begin(), host->packages.end(),
                                               [](const auto& package) { return bool(package); }))) Stop();
    } catch (const std::exception& error) {
        errors.Add(error.what());
        runtime_log::Write("LEGACY_MMD startup failed: %s", error.what());
        runtime_log::Trace("LEGACY_MMD startup failed: %s", error.what());
        if (host) MakeIdle(*host);
        Stop();
    } catch (...) {
        errors.Add("legacy plugin startup threw an unknown exception"); Log("startup threw");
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
void DeviceCallbacks(Host& current, unsigned minimumAbi, Callback callback) noexcept {
    for (auto& package : current.packages) {
        if (current.stopRequested) break;
        if (!package || !package->started || package->retiring || package->abi < minimumAbi) continue;
        current.active = package.get();
        SceneCall scene(current);
        if (!scene.Ready()) { current.active = nullptr; continue; }
        bool failed = false;
        for (const auto object : package->objects) {
            const DeviceCallbackScope frame(package->deviceClient);
            try { callback(object); }
            catch (...) { failed = true; }
            if (failed || current.stopRequested || package->retiring) break;
        }
        if (!scene.Finish(!failed)) failed = true;
        if (failed) { Log("D3D callback threw; retiring package"); Retire(current, package); }
        current.active = nullptr;
    }
}
}
void device_dispatch::Dispatch(IDirect3DDevice9* device, Invocation& invocation) noexcept {
    auto* current = host;
    if (!current || current->packages.empty() || !current->app->Renderer() || current->app->Renderer()->device != device) {
        invocation.body(invocation.frame);
        return;
    }
    const bool reset = invocation.slot == 16;
    if (current->busy || current->stopRequested || (!reset && current->app->sceneRecoveryPending)) {
        if (reset) invocation.reject(invocation.frame);
        else invocation.body(invocation.frame);
        return;
    }
    const ScopedSceneCloseDeferral deferClose(*current->app);
    const UiDispatchScope dispatch(*current);
    DeviceCallbacks(*current, 1, [&](void* object) {
        invocation.pre(invocation.frame, object);
    });
    {
        struct BodyScope {
            BodyScope() { ++deviceBodyDepth; }
            ~BodyScope() { --deviceBodyDepth; }
        } body;
        invocation.body(invocation.frame);
    }
    DeviceCallbacks(*current, 2, [&](void* object) {
        invocation.post(invocation.frame, object);
    });
}
// A host entry point already owns the callback frame when it reaches MMHack.
// Run that wrapper body directly, including Reset, without treating it as a
// callback-initiated recursive reset or delivering notifications twice.
void DispatchWrappedDevice(IDirect3DDevice9* device, device_dispatch::Invocation& invocation) noexcept {
    if (deviceBodyDepth && !DeviceCallbackScope::Active()) invocation.body(invocation.frame);
    else device_dispatch::Dispatch(device, invocation);
}
// The bridge is a separate DLL. Query the thread-local callback owner in
// the host so a plugin's own draw never inherits the host material pass.
extern "C" __declspec(dllexport) BOOL __cdecl MMSLegacyMmdDeviceCallbackActiveV1(IDirect3DDevice9* device) noexcept {
    if (!DeviceCallbackScope::Active() || !host) return FALSE;
    const auto* renderer = host->app->Renderer();
    return renderer && renderer->device == device;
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

void Stop() noexcept {
    auto* current = host;
    if (!current) return;
    current->stopRequested = true;
    current->CancelAllScenes();
    if (current->busy) return;
    current->busy = true;
    for (auto it = current->packages.rbegin(); it != current->packages.rend(); ++it) Retire(*current, *it);
    if (std::any_of(current->packages.begin(), current->packages.end(), [](const auto& package) { return bool(package); })) {
        MakeIdle(*current);
        return;
    }
    plugins::ClearLegacyMcpBridgeActive();
    current->mcpPipe.Stop();
    RemoveObserverHooks(*current);
    if (current->windowSubclass) RemoveWindowSubclass(current->window, ObserveMainWindow,
        reinterpret_cast<UINT_PTR>(&ObserveMainWindow));
    const HWND closingWindow = current->closingWindow;
    plugins::legacyExportFailureObserver = nullptr;
    plugins::SetLegacyDynamicModuleObserver(nullptr);
    current->mmeBinding.reset();
    if (LegacyMmeModule()) plugins::RestoreLegacyMmeHandleRoutes();
    current->RetireAllScenes();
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
    const ScopedSceneCloseDeferral deferClose(*current->app);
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

// A native file call can run a nested window loop before returning. It has
// no SDK owner token, so do not unload any session until the operation ends.
bool files::NativeInput::Begin(Kind kind) noexcept {
    if (active_ || !host || host->stopRequested) return false;
    if (kind == Kind::Model) {
        for (const auto entry : {Entry::Open, Entry::Read, Entry::Close})
            if (!host->fileRoutes.slots[static_cast<unsigned>(entry)].empty()) return false;
    }
    for (const auto& package : host->packages) {
        if (!package || !package->started || package->retiring) continue;
        ++host->nativeInputs;
        active_ = true;
        return true;
    }
    return false;
}

bool files::NativeInput::Aborted() const noexcept {
    return active_ && host->stopRequested;
}

files::NativeInput::~NativeInput() {
    if (!active_ || --host->nativeInputs) return;
    if (host->stopRequested || host->pendingRetirements)
        PostMessageW(host->window, EffectRetireMessage(), 0, 0);
}

files::Chain files::Enter(Entry entry) noexcept {
    if (!host || host->stopRequested) return {};
    return host->fileRoutes.Enter(entry, [](void* context) {
        const auto* owner = static_cast<const Session*>(context);
        return owner->started && !owner->retiring;
    });
}

bool files::Cancelled(const Owner::Execution& call) noexcept {
    return call && (!host || host->stopRequested || static_cast<const Session*>(call.Context())->retiring);
}

void files::Failed(const Owner::Execution& call) noexcept {
    if (!host) return;
    for (auto& package : host->packages) {
        if (!package || package.get() != call.Context() || package->retiring) continue;
        Log("file callback failed; retiring package");
        // The operation's execution lease keeps teardown deferred until the
        // final read/close or drop/finish pair has left the client.
        Retire(*host, package);
        return;
    }
}

void* RewriteFunction(const char*, const char*, void*, int) noexcept {
    // The old host entry supplies no verified calling module.
    return nullptr;
}
void* RequestRewriteFunction(const void* caller, const char* module, const char* function,
        void* replacement, int ordinal) noexcept {
    // Only the UI thread owns the file routes. Do not log or initialize
    // provider state from an unbound DLL's static construction or destruction.
    if (!host || host->stopRequested) return nullptr;
    auto* active = host->active;
    if (active && (!active->code.entry || active->retiring)) return nullptr;
    auto lease = plugins::LegacyRewriteOwner::Acquire(caller, active);
    if (!lease || (active && lease.Context() != active)) return nullptr;
    if (!active) {
        for (const auto& package : host->packages)
            if (package && package.get() == lease.Context()) { active = package.get(); break; }
        if (!active || active->retiring) return nullptr;
    }
    void* result = nullptr;
    try { result = host->fileRoutes.Bind(lease, module, function, replacement, ordinal); }
    catch (...) { Log("file callback registration failed"); }
    runtime_log::Trace("LEGACY_MMD SDK request owner=active stage=%s module=%.96s api=%.96s ordinal=%d target=%d result=%d",
        !active->object ? "factory" : !active->started ? "created" : "running",
        module ? module : "-", ordinal == -1 && function ? function : "-", ordinal,
        int(replacement != nullptr), int(result != nullptr));
    return result;
}
}

bool mikumikustudio::plugins::TrackingTimelineSnapshots(const MMDApp* app) noexcept {
    const auto* current = legacy_mmd_plugin::host;
    return current && current->app == app && !current->stopRequested && current->AnyWorkerTracking();
}
void mikumikustudio::plugins::InvalidateTimelineSnapshot(MMDApp* app, const TimelineMarqueeCells* cells) noexcept {
    // The editor owner thread only marks its own cache. The next safe
    // boundary reads the new projection through the normal ABI service.
    if (!TrackingTimelineSnapshots(app)) return;
    auto* current = legacy_mmd_plugin::host;
    if (!cells) current->lastMarquee.reset();
    else {
        if (current->lastMarquee && *current->lastMarquee == *cells) return;
        current->lastMarquee = *cells;
    }
    for (auto& w : current->workerScenes) w->InvalidateTimeline();
}

extern "C" __declspec(dllexport) HWND __cdecl MMSLegacyMmdGetWindow() {
    return mikumikustudio::legacy_mmd_plugin::CurrentWindow();
}

extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdFindPlugin(const char* title) {
    return mikumikustudio::legacy_mmd_plugin::FindPlugin(title);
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
