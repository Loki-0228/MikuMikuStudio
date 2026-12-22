#include "solver_module.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mikumikustudio::core {
namespace {
namespace fs = std::filesystem;

// The ABI is synchronous. A plugin can register and select at startup, but
// cannot nest public host operations or mutate routing from a solver call.
thread_local bool inHost = false;
thread_local bool inSolver = false;
struct Guard {
    bool& flag;
    explicit Guard(bool& value) : flag(value) { flag = true; }
    ~Guard() { flag = false; }
};

template<class F> MmsResult Boundary(F call) noexcept {
    try { return call(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}

template<class F> MmsResult InvokeSolver(F call) noexcept {
    if (inSolver) return MMS_E_BUSY;
    Guard guard(inSolver);
    return Boundary(call);
}

template<class T> MmsResult CheckHeader(const T* value) noexcept {
    if (!value || value->h.size != sizeof(T)) return MMS_E_ARGUMENT;
    return value->h.major == 1 && value->h.minor == 0 ? MMS_OK : MMS_E_VERSION;
}

bool ValidId(const std::string& id) noexcept {
    return !id.empty() && id.size() <= 128 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

struct Library {
#if defined(_WIN32)
    HMODULE module = nullptr;
#else
    void* module = nullptr;
#endif

    MmsResult Load(const fs::path& path, MmsPluginGetApiFn& entry, std::string& error) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) {
            error = "Plugin file is missing or inaccessible";
            return MMS_E_NOT_FOUND;
        }
#if defined(_WIN32)
        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            const auto code = GetLastError();
            error = "LoadLibraryExW failed (" + std::to_string(code) + ")";
            return MMS_E_FAILED;
        }
        const auto symbol = GetProcAddress(module, "MMSPluginGetApi");
        HMODULE owner = nullptr;
        const bool local = symbol && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(symbol), &owner) &&
            owner == module;
#else
        module = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!module) {
            const char* message = dlerror();
            error = message ? message : "dlopen failed";
            return MMS_E_FAILED;
        }
        // dlsym may find a dependency's entry even when the requested plugin
        // does not export one. Check the file identity, allowing symlinks.
        const auto symbol = dlsym(module, "MMSPluginGetApi");
        Dl_info info{};
        const bool local = symbol && dladdr(symbol, &info) && info.dli_fname &&
                           fs::equivalent(path, info.dli_fname, ec);
#endif
        if (!local) {
            error = "Plugin does not export its own MMSPluginGetApi";
            return MMS_E_NOT_FOUND;
        }
        static_assert(sizeof(entry) == sizeof(symbol));
        std::memcpy(&entry, &symbol, sizeof(entry));
        return MMS_OK;
    }

    MmsResult Unload() noexcept {
        if (!module) return MMS_OK;
#if defined(_WIN32)
        if (!FreeLibrary(module)) return MMS_E_FAILED;
#else
        if (dlclose(module) != 0) return MMS_E_FAILED;
#endif
        module = nullptr;
        return MMS_OK;
    }
};

template<std::size_t N> bool Finite(const float (&values)[N]) noexcept {
    for (float v : values) if (!std::isfinite(v)) return false;
    return true;
}

// Same rigid transform tolerances as physics_backend.cpp. The core has no
// Bullet dependency here: the solver can be supplied entirely by the module.
bool ValidState(const MmsPhysicsStateV1& state, std::uint64_t id) noexcept {
    if (state.id != id || !Finite(state.world) || !Finite(state.linearVelocity) ||
        !Finite(state.angularVelocity) || !Finite(state.force) || !Finite(state.torque)) return false;
    const float* m = state.world;
    if (std::abs(m[3]) > 1e-4f || std::abs(m[7]) > 1e-4f ||
        std::abs(m[11]) > 1e-4f || std::abs(m[15] - 1.f) > 1e-4f) return false;
    for (int i = 0; i < 12; i += 4) {
        for (int j = i; j < 12; j += 4) {
            const float dot = m[i]*m[j] + m[i+1]*m[j+1] + m[i+2]*m[j+2];
            if (std::abs(dot - (i == j ? 1.f : 0.f)) > .002f) return false;
        }
    }
    return (m[1]*m[6] - m[2]*m[5])*m[8] + (m[2]*m[4] - m[0]*m[6])*m[9] +
           (m[0]*m[5] - m[1]*m[4])*m[10] > 0;
}

bool KeepsPose(const MmsPhysicsStateV1& input, const MmsPhysicsStateV1& output) noexcept {
    for (int c = 0; c < 3; ++c) {
        if (input.world[c+12] != output.world[c+12]) return false;
        for (int i = c; i < 12; i += 4)
            if (std::abs(input.world[i] - output.world[i]) > 1e-4f) return false;
    }
    return true;
}

struct Slot { std::uint64_t id; bool dynamic; };

MmsResult PrepareScene(const MmsPhysicsSceneV1& scene, std::uint64_t capabilities,
                       std::vector<Slot>& slots) {
    if (auto r = CheckHeader(&scene)) return r;
    if ((scene.bodyCount && (!scene.bodies || !scene.initialStates)) ||
        (scene.jointCount && !scene.joints) || (scene.hullCount && !scene.hulls) ||
        scene.hullCount > scene.bodyCount) return MMS_E_ARGUMENT;
    std::uint64_t required = scene.jointCount ? MMS_PHYSICS_CAP_SPRING_6DOF : 0;
    std::unordered_set<std::uint64_t> ids;
    slots.clear();
    slots.reserve(scene.bodyCount);
    for (std::uint32_t i = 0; i < scene.bodyCount; ++i) {
        const auto& b = scene.bodies[i];
        if (!b.id || !ids.insert(b.id).second || b.shape > MMS_PHYSICS_SHAPE_PLANE ||
            b.motion > MMS_PHYSICS_MOTION_KINEMATIC || !ValidState(scene.initialStates[i], b.id))
            return MMS_E_ARGUMENT;
        required |= UINT64_C(1) << b.shape;
        if (b.motion == MMS_PHYSICS_MOTION_KINEMATIC) required |= MMS_PHYSICS_CAP_KINEMATIC;
        slots.push_back({b.id, b.motion == MMS_PHYSICS_MOTION_DYNAMIC});
    }
    for (std::uint32_t i = 0; i < scene.jointCount; ++i) {
        const auto& j = scene.joints[i];
        if (j.bodyA >= scene.bodyCount || j.bodyB >= scene.bodyCount) return MMS_E_ARGUMENT;
    }
    if (scene.hullCount) {
        required |= MMS_PHYSICS_CAP_MESH_HULLS;
        std::vector<bool> seen(scene.bodyCount);
        std::uint32_t total = 0;
        for (std::uint32_t i = 0; i < scene.hullCount; ++i) {
            const auto& h = scene.hulls[i];
            if (h.bodyIndex >= scene.bodyCount || seen[h.bodyIndex] ||
                scene.bodies[h.bodyIndex].shape == MMS_PHYSICS_SHAPE_PLANE ||
                !h.points || h.pointCount < 4 || h.pointCount > 2048) return MMS_E_ARGUMENT;
            seen[h.bodyIndex] = true;
            total += h.pointCount;
            if (total > 262144) return MMS_E_ARGUMENT;
            for (std::uint32_t p = 0; p < 3*h.pointCount; ++p)
                if (!std::isfinite(h.points[p])) return MMS_E_ARGUMENT;
        }
    }
    return (required & ~capabilities) ? MMS_E_UNSUPPORTED : MMS_OK;
}
} // namespace

struct SolverModule::State {
    const std::thread::id owner = std::this_thread::get_id();
    Library library;
    std::string id, package;
    MmsCreateInfoV1 info{};
    MmsHostV1 host{};
    MmsPluginApiV1 api{};
    void* instance = nullptr;
    MmsPhysicsSolverV1 solver{};
    MmsHandle handle = 0;
    MmsPhysicsWorld world = nullptr;
    bool selected = false, defaultsApplied = false, closing = false;
    MmsResult fatal = MMS_OK;
    std::vector<Slot> slots;
    std::vector<MmsPhysicsStateV1> scratch;

    static MmsResult Check(void* context, bool mutation) noexcept {
        if (!context) return MMS_E_ARGUMENT;
        const auto& s = *static_cast<State*>(context);
        if (s.owner != std::this_thread::get_id()) return MMS_E_THREAD;
        if (s.closing) return MMS_E_NOT_READY;
        if (mutation && inSolver) return MMS_E_BUSY;
        return MMS_OK;
    }

    static MmsResult MMS_CALL Register(void* context, const MmsPhysicsSolverV1* table,
                                       MmsHandle* result) noexcept {
        if (!result) return MMS_E_ARGUMENT;
        *result = 0;
        if (auto r = Check(context, true)) return r;
        if (auto r = CheckHeader(table)) return r;
        const bool soft = (table->capabilities & MMS_PHYSICS_CAP_SOFT_BODY) != 0;
        const bool settings = (table->capabilities & MMS_PHYSICS_CAP_ENGINE_SETTINGS) != 0;
        if (!table->create || !table->step || !table->destroy || soft != bool(table->stepSoftWorld) ||
            settings != bool(table->settingsSchema) || settings != bool(table->applySettings))
            return MMS_E_ARGUMENT;
        auto& s = *static_cast<State*>(context);
        if (s.handle) return MMS_E_CONFLICT;
        // Handles must not alias another live module or a previous opening.
        static std::atomic<MmsHandle> next{1};
        auto token = next.load(std::memory_order_relaxed);
        do {
            if (!token) return MMS_E_BUSY;
        } while (!next.compare_exchange_weak(token, token + 1, std::memory_order_relaxed));
        s.solver = *table;
        s.handle = *result = token;
        return MMS_OK;
    }

    static MmsResult MMS_CALL Query(void* context, MmsHandle token, MmsPhysicsSolverInfoV1* out) noexcept {
        if (auto r = Check(context, false)) return r;
        if (auto r = CheckHeader(out)) return r;
        const auto& s = *static_cast<State*>(context);
        if (!token || token != s.handle) return MMS_E_NOT_FOUND;
        *out = {{sizeof(*out), 1, 0}, s.solver.capabilities, s.selected ? 1u : 0u, 0};
        return MMS_OK;
    }

    static MmsResult MMS_CALL Select(void* context, MmsHandle token) noexcept {
        if (auto r = Check(context, true)) return r;
        auto& s = *static_cast<State*>(context);
        if (token && token != s.handle) return MMS_E_NOT_FOUND;
        s.selected = token != 0;
        return token ? MMS_OK : s.Reset();
    }

    static MmsResult MMS_CALL Unregister(void* context, MmsHandle token) noexcept {
        if (auto r = Check(context, true)) return r;
        auto& s = *static_cast<State*>(context);
        if (!token || token != s.handle) return MMS_E_NOT_FOUND;
        return s.Revoke();
    }

    static MmsResult MMS_CALL Service(void* context, MmsString name, std::uint32_t major,
                                      std::uint32_t minor, std::uint32_t bytes, void* out) noexcept {
        if (auto r = Check(context, false)) return r;
        if (!name.data || !out) return MMS_E_ARGUMENT;
        constexpr char backend[] = MMS_PHYSICS_BACKEND_SERVICE;
        if (name.bytes != sizeof(backend)-1 || std::memcmp(name.data, backend, sizeof(backend)-1))
            return MMS_E_NOT_FOUND;
        if (major != 1 || minor != 0) return MMS_E_VERSION;
        if (bytes < sizeof(MmsPhysicsBackendApiV1)) return MMS_E_ARGUMENT;
        const MmsPhysicsBackendApiV1 table{{sizeof(table), 1, 0}, context, Register, Query, Select, Unregister};
        std::memcpy(out, &table, sizeof(table));
        return MMS_OK;
    }

    MmsResult Start(const fs::path& path, const std::string& pluginId, std::string& error) {
        if (!path.is_absolute() || !path.has_filename() ||
            path.native().find(fs::path::value_type{}) != fs::path::string_type::npos || !ValidId(pluginId)) {
            error = "Expected an absolute native file path and a valid MMS plugin ID";
            return MMS_E_ARGUMENT;
        }
        id = pluginId;
        const auto directory = path.parent_path().u8string();
        package.assign(reinterpret_cast<const char*>(directory.data()), directory.size());
        // A headless solve creates no persistent plugin settings directory.
        info = {{sizeof(info), 1, 0}, {id.data(), id.size()}, {package.data(), package.size()},
                {"", 0}, MMS_COMPUTE_CPU, 0};
        host = {{sizeof(host), 1, 0}, this, Service,
            [](void*, MmsString, MmsString, const void*, std::uint32_t, MmsHandle* out) -> MmsResult {
                if (out) *out = 0;
                return MMS_E_UNSUPPORTED;
            },
            [](void*, MmsHandle) -> MmsResult { return MMS_E_UNSUPPORTED; },
            [](void*, std::uint32_t, MmsString) {},
            [](void*, void (MMS_CALL *)(void*), void (MMS_CALL *)(void*), void*, MmsHandle* out) -> MmsResult {
                if (out) *out = 0;
                return MMS_E_UNSUPPORTED;
            },
            [](void*, MmsHandle) -> MmsResult { return MMS_E_UNSUPPORTED; }};
        MmsPluginGetApiFn get = nullptr;
        if (auto r = library.Load(path, get, error)) return r;
        error = "Invalid MMS plugin API 1.0";
        if (auto r = Boundary([&] { return get(1, 0, sizeof(api), &api); })) return r;
        if (auto r = CheckHeader(&api)) return r;
        if (!api.create || !api.start || !api.onEvent || !api.stop || !api.destroy) return MMS_E_ARGUMENT;

        error = "Plugin create failed";
        if (auto r = Boundary([&] { return api.create(&host, &info, &instance); })) {
            // As in the desktop host, never call destroy on a value published
            // in violation of the failed-create contract.
            if (instance) fatal = r == MMS_E_BUSY ? MMS_E_FAILED : r;
            return r;
        }
        if (!instance) return MMS_E_FAILED;
        error = "Plugin start failed";
        if (auto r = Boundary([&] { return api.start(instance); })) return r;
        if (!handle) {
            error = "Plugin started without a registered physics solver";
            return MMS_E_NOT_FOUND;
        }
        // Opening a specific solver acts as the user's choice in this host.
        selected = true;
        error.clear();
        return MMS_OK;
    }

    MmsResult Reset() noexcept {
        if (!world) return MMS_OK;
        const auto old = std::exchange(world, nullptr);
        const auto r = InvokeSolver([&] { solver.destroy(solver.user, old); return MMS_OK; });
        if (r) {
            // A throwing destroy may already have released the object.
            closing = true;
            fatal = r;
        }
        return r;
    }

    MmsResult Revoke() noexcept {
        selected = false;
        if (auto r = Reset()) return r;
        solver = {};
        handle = 0;
        defaultsApplied = false;
        return MMS_OK;
    }

    MmsResult Shutdown() noexcept {
        closing = true;
        if (fatal) return fatal;
        if (auto r = Revoke()) return r;
        if (instance) {
            if (auto r = Boundary([&] { return api.stop(instance); })) {
                if (r != MMS_E_BUSY) fatal = r;
                return r;
            }
            if (auto r = Boundary([&] { api.destroy(instance); return MMS_OK; })) {
                fatal = r;
                return r;
            }
            instance = nullptr;
        }
        return library.Unload();
    }

    MmsResult Create(const MmsPhysicsSceneV1& scene) {
        if (world) return MMS_E_BUSY;
        if (auto r = PrepareScene(scene, solver.capabilities, slots)) return r;
        scratch.resize(slots.size());
        if (!defaultsApplied && solver.applySettings) {
            if (auto r = InvokeSolver([&] { return solver.applySettings(solver.user, nullptr); })) return r;
            defaultsApplied = true;
        }
        const auto r = InvokeSolver([&] { return solver.create(solver.user, &scene, &world); });
        if (r) {
            if (auto cleanup = Reset()) return cleanup;
            return r;
        }
        return world ? MMS_OK : MMS_E_FAILED;
    }

    MmsResult Step(const MmsPhysicsStepV1& step) noexcept {
        if (auto r = CheckHeader(&step)) return r;
        if (step.stateCount != slots.size() || (step.stateCount && (!step.input || !step.output)) ||
            !std::isfinite(step.seconds) || step.seconds <= 0 || !std::isfinite(step.erp) ||
            !std::isfinite(step.cfm) || !std::isfinite(step.timelineSpeed) || step.timelineSpeed <= 0 ||
            !step.stepRateHz || !step.referenceRateHz || !std::isfinite(step.frameBudgetSeconds) ||
            step.frameBudgetSeconds < 0) return MMS_E_ARGUMENT;
        const bool indexed = step.outputMode == MMS_PHYSICS_OUTPUT_DYNAMIC_INDEXED;
        if (!indexed && step.outputMode != MMS_PHYSICS_OUTPUT_FULL) return MMS_E_ARGUMENT;
        if (indexed && !(solver.capabilities & MMS_PHYSICS_CAP_INCREMENTAL_SYNC)) return MMS_E_UNSUPPORTED;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (!ValidState(step.input[i], slots[i].id)) return MMS_E_ARGUMENT;
            scratch[i] = {};
        }
        auto request = step;
        request.output = scratch.data();
        auto result = InvokeSolver([&] { return solver.step(solver.user, world, &request); });
        if (!result) {
            for (std::size_t i = 0; i < slots.size(); ++i) {
                if (indexed && !slots[i].dynamic) continue;
                if (!ValidState(scratch[i], slots[i].id) ||
                    (!slots[i].dynamic && !KeepsPose(step.input[i], scratch[i]))) {
                    result = MMS_E_FAILED;
                    break;
                }
            }
        }
        if (result) {
            if (auto cleanup = Reset()) return cleanup;
            return result;
        }
        for (std::size_t i = 0; i < slots.size(); ++i)
            if (!indexed || slots[i].dynamic) step.output[i] = scratch[i];
        return MMS_OK;
    }
};

SolverModule::SolverModule() noexcept : owner_(std::this_thread::get_id()) {}

SolverModule::~SolverModule() {
    // Pending or failed shutdown can leave plugin workers using host pointers.
    // Preserve both code and backing storage until process exit in that case.
    if (Close() != MMS_OK) state_.release();
}

MmsResult SolverModule::Access() const noexcept {
    if (owner_ != std::this_thread::get_id()) return MMS_E_THREAD;
    return inHost || inSolver ? MMS_E_BUSY : MMS_OK;
}

MmsResult SolverModule::Open(const fs::path& path, const std::string& pluginId, std::string& error) noexcept {
    if (auto r = Access()) return r;
    if (state_) return MMS_E_BUSY;
    Guard guard(inHost);
    const auto r = Boundary([&] {
        state_ = std::make_unique<State>();
        return state_->Start(path, pluginId, error);
    });
    if (r && state_) {
        if (auto cleanup = state_->Shutdown()) return cleanup;
        state_.reset();
    }
    return r;
}

MmsResult SolverModule::CreateWorld(const MmsPhysicsSceneV1& scene) noexcept {
    if (auto r = Access()) return r;
    if (!state_ || state_->closing || !state_->selected) return MMS_E_NOT_READY;
    Guard guard(inHost);
    return Boundary([&] { return state_->Create(scene); });
}

MmsResult SolverModule::Step(const MmsPhysicsStepV1& step) noexcept {
    if (auto r = Access()) return r;
    if (!HasWorld()) return MMS_E_NOT_READY;
    Guard guard(inHost);
    return state_->Step(step);
}

MmsResult SolverModule::Reset() noexcept {
    if (auto r = Access()) return r;
    if (!state_ || state_->closing) return MMS_E_NOT_READY;
    Guard guard(inHost);
    return state_->Reset();
}

MmsResult SolverModule::Close() noexcept {
    if (auto r = Access()) return r;
    if (!state_) return MMS_OK;
    Guard guard(inHost);
    if (auto r = state_->Shutdown()) return r;
    state_.reset();
    return MMS_OK;
}

bool SolverModule::IsOpen() const noexcept {
    return owner_ == std::this_thread::get_id() && state_ && state_->library.module;
}

bool SolverModule::HasWorld() const noexcept {
    return IsOpen() && !state_->closing && state_->world;
}

std::uint64_t SolverModule::Capabilities() const noexcept {
    return IsOpen() && !state_->closing ? state_->solver.capabilities : 0;
}

} // namespace mikumikustudio::core
