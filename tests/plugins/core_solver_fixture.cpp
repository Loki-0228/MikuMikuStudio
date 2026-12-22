#include <mms/physics_backend.h>

#include <limits>
#include <new>
#include <string_view>

#if defined(_WIN32)
#define FIXTURE_EXPORT __declspec(dllexport)
#else
#define FIXTURE_EXPORT __attribute__((visibility("default")))
#endif

namespace {
// The test pins this library to observe cleanup even after Open fails.
char events[64]{};
unsigned used = 0;
void Record(char event) noexcept {
    if (used < sizeof(events) - 1) events[used++] = event;
    events[used] = '\0';
}

struct Plugin {
    MmsPhysicsBackendApiV1 backend{};
    MmsHandle handle = 0;
    bool failStart = false, busy = false, live = false;
    unsigned steps = 0;
};

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    *out = nullptr;
    if (!host || !host->queryService || host->h.size != sizeof(*host) ||
        host->h.major != 1 || host->h.minor || !info || !info->pluginId.data) return MMS_E_ARGUMENT;
    Plugin p;
    constexpr char name[] = MMS_PHYSICS_BACKEND_SERVICE;
    const auto query = [&](unsigned major, unsigned minor, unsigned size) {
        return host->queryService(host->context, {name, sizeof(name)-1}, major, minor, size, &p.backend);
    };
    constexpr unsigned size = sizeof(p.backend);
    if (query(1, 1, size) != MMS_E_VERSION || query(2, 0, size) != MMS_E_VERSION ||
        query(1, 0, size - 1) != MMS_E_ARGUMENT || query(1, 0, size) != MMS_OK ||
        p.backend.h.size != size || p.backend.h.major != 1 || p.backend.h.minor ||
        !p.backend.registerSolver || !p.backend.querySolver || !p.backend.selectSolver ||
        !p.backend.unregisterSolver) return MMS_E_FAILED;
    const std::string_view id(info->pluginId.data, info->pluginId.bytes);
    p.failStart = id == "test.fail";
    p.busy = id == "test.busy";
    *out = new (std::nothrow) Plugin(p);
    if (!*out) return MMS_E_MEMORY;
    Record('C');
    return MMS_OK;
}

MmsResult MMS_CALL CreateWorld(void* user, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) {
    auto& p = *static_cast<Plugin*>(user);
    if (p.live || scene->bodyCount != 2) return MMS_E_ARGUMENT;
    p.live = true;
    *out = reinterpret_cast<MmsPhysicsWorld>(&p);
    Record('W');
    return MMS_OK;
}

MmsResult MMS_CALL Step(void* user, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) {
    auto& p = *static_cast<Plugin*>(user);
    if (!p.live || world != reinterpret_cast<MmsPhysicsWorld>(&p) || step->stateCount != 2 ||
        p.backend.selectSolver(p.backend.context, 0) != MMS_E_BUSY) return MMS_E_ARGUMENT;
    Record('P');
    step->output[0] = step->input[0];
    // Seed both scratch slots on failure. The next step omits a dynamic
    // output and must not be allowed to reuse its previous ID.
    if (++p.steps == 2) return MMS_OK;
    step->output[1] = step->input[1];
    if (p.steps == 1) return MMS_E_CANCELLED;
    if (p.steps == 3) step->output[1].world[13] = std::numeric_limits<float>::infinity();
    if (p.steps == 4) step->output[0].world[12] += 1; // Static body moved.
    return MMS_OK;
}

void MMS_CALL DestroyWorld(void* user, MmsPhysicsWorld world) {
    auto& p = *static_cast<Plugin*>(user);
    Record(p.live && world == reinterpret_cast<MmsPhysicsWorld>(&p) ? 'X' : '!');
    p.live = false;
}

MmsResult MMS_CALL Start(void* user) {
    auto& p = *static_cast<Plugin*>(user);
    const auto& api = p.backend;
    MmsPhysicsSolverV1 solver{};
    solver.h = {sizeof(solver), 1, 0};
    solver.capabilities = MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_PLANE;
    solver.user = user;
    solver.create = CreateWorld;
    solver.step = Step;
    solver.destroy = DestroyWorld;
    MmsPhysicsSolverInfoV1 info{};
    info.h = {sizeof(info), 1, 0};
    if (api.registerSolver(api.context, &solver, &p.handle) != MMS_OK || !p.handle ||
        api.querySolver(api.context, p.handle, &info) != MMS_OK || info.active ||
        info.capabilities != solver.capabilities) return MMS_E_FAILED;
    Record('R');
    return p.failStart ? MMS_E_CANCELLED : MMS_OK;
}

void MMS_CALL Event(void*, const MmsEventV1*) {}

MmsResult MMS_CALL Stop(void* user) {
    auto& p = *static_cast<Plugin*>(user);
    const auto status = p.backend.unregisterSolver(p.backend.context, p.handle);
    Record(!p.live && (status == MMS_E_NOT_READY || status == MMS_E_NOT_FOUND) ? 'S' : '!');
    if (!p.busy) return MMS_OK;
    p.busy = false;
    return MMS_E_BUSY;
}

void MMS_CALL Destroy(void* user) {
    Record('D');
    delete static_cast<Plugin*>(user);
}
} // namespace

extern "C" FIXTURE_EXPORT const char* MMS_CALL MmsCoreSolverTrace() {
    return events;
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
