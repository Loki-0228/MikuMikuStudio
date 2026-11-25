#include <mms/physics_backend.h>
#include <new>
#include <string>

namespace {
struct Solver {
    MmsPhysicsBackendApiV1 service{};
    MmsHandle registration = 0;
    unsigned worlds = 0, steps = 0, applies = 0;
    bool appliedBeforeCreate = false;
    std::string schema;
    std::string applied;
};
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** output) {
    *output = nullptr;
    auto* solver = new (std::nothrow) Solver;
    if (!solver) return MMS_E_MEMORY;
    static constexpr char name[] = MMS_PHYSICS_BACKEND_SERVICE;
    constexpr MmsString service{name, sizeof(name) - 1};
    const auto bytes = sizeof(solver->service);
    if (host->queryService(host->context, service, 2, 0, bytes, &solver->service) != MMS_E_VERSION ||
        host->queryService(host->context, service, 1, 5, bytes, &solver->service) != MMS_E_VERSION ||
        host->queryService(host->context, service, 1, 4, bytes, &solver->service) != MMS_OK ||
        solver->service.h.minor != 4 ||
        host->queryService(host->context, service, 1, 3, bytes, &solver->service) != MMS_OK ||
        solver->service.h.minor != 3 ||
        host->queryService(host->context, service, 1, 2, bytes, &solver->service) != MMS_OK ||
        solver->service.h.minor != 2 ||
        host->queryService(host->context, service, 1, 1, bytes, &solver->service) != MMS_OK ||
        solver->service.h.minor != 1 ||
        host->queryService(host->context, service, 1, 0, bytes, &solver->service) != MMS_OK ||
        solver->service.h.size != bytes || solver->service.h.major != 1 || solver->service.h.minor != 0) {
        delete solver;
        return MMS_E_FAILED;
    }
    *output = solver;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* user) {
    auto& solver = *static_cast<Solver*>(user);
    static constexpr char schema[] =
        "{\"schemaVersion\":1,\"items\":["
        "{\"id\":\"device\",\"kind\":\"enum\","
        "\"label\":{\"zh\":\"设备\",\"en\":\"Device\",\"ja\":\"デバイス\"},"
        "\"default\":\"cpu\",\"options\":["
        "{\"value\":\"cpu\",\"label\":{\"zh\":\"CPU\",\"en\":\"CPU\",\"ja\":\"CPU\"}},"
        "{\"value\":\"gpu\",\"label\":{\"zh\":\"GPU\",\"en\":\"GPU\",\"ja\":\"GPU\"},\"available\":false}]},"
        "{\"id\":\"substeps\",\"kind\":\"int\","
        "\"label\":{\"zh\":\"子步\",\"en\":\"Substeps\",\"ja\":\"サブステップ\"},"
        "\"default\":2,\"min\":1,\"max\":8}]}";
    solver.schema = schema;
    const MmsPhysicsSolverWithSettingsV1 table{
        {{sizeof(MmsPhysicsSolverWithSettingsV1), 1, MMS_PHYSICS_BACKEND_SETTINGS_MINOR},
            MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_ENGINE_SETTINGS, user,
            [](void* context, const MmsPhysicsSceneV1* scene, MmsPhysicsWorld* out) -> MmsResult {
                auto& solver = *static_cast<Solver*>(context);
                if (scene->h.major != 1 || scene->bodyCount != 1 || scene->jointCount ||
                    scene->bodies[0].shape != MMS_PHYSICS_SHAPE_SPHERE ||
                    scene->initialStates[0].id != 1)
                    return MMS_E_ARGUMENT;
                const auto body = new (std::nothrow) uint64_t(scene->bodies[0].id);
                if (!body) return MMS_E_MEMORY;
                *out = reinterpret_cast<MmsPhysicsWorld>(body);
                ++solver.worlds;
                solver.appliedBeforeCreate = solver.applies != 0;
                return MMS_OK;
            }, [](void* context, MmsPhysicsWorld world, const MmsPhysicsStepV1* step) -> MmsResult {
                if (step->h.major != 1 || step->stateCount != 1 ||
                    step->input[0].id != *reinterpret_cast<uint64_t*>(world))
                    return MMS_E_ARGUMENT;
                auto& solver = *static_cast<Solver*>(context);
                if (solver.service.selectSolver(solver.service.context, 0) != MMS_E_BUSY)
                    return MMS_E_FAILED;
                step->output[0] = step->input[0];
                step->output[0].world[13] += 7.f;
                ++solver.steps;
                return MMS_OK;
            }, [](void* context, MmsPhysicsWorld world) {
                --static_cast<Solver*>(context)->worlds;
                delete reinterpret_cast<uint64_t*>(world);
            }},
        [](void* user) -> const char* {
            return static_cast<Solver*>(user)->schema.c_str();
        },
        [](void* context, const char* json) -> MmsResult {
            auto& solver = *static_cast<Solver*>(context);
            ++solver.applies;
            solver.applied = json ? json : "";
            return MMS_OK;
        }};
    auto& service = solver.service;
    if (service.registerSolver(service.context, &table.base, &solver.registration) != MMS_OK)
        return MMS_E_FAILED;
    MmsPhysicsSolverInfoV1 info{{sizeof(info), 1, 0}};
    if (service.querySolver(service.context, solver.registration, &info) != MMS_OK ||
        info.active || info.capabilities != table.base.capabilities) return MMS_E_FAILED;
    return service.selectSolver(service.context, solver.registration);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* user) {
    const auto& solver = *static_cast<Solver*>(user);
    return solver.worlds == 0 && solver.steps >= 1 && solver.applies >= 1 &&
        solver.appliedBeforeCreate ? MMS_OK : MMS_E_FAILED;
}
void MMS_CALL Destroy(void* user) { delete static_cast<Solver*>(user); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor) return MMS_E_VERSION;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
