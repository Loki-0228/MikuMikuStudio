#include "physics_solver_registry.hpp"
#include "common.hpp"
#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mikumikustudio::physics_solver {
struct Registration {
    const void* owner;
    MmsPhysicsSolverV1 api;
    uint64_t capabilities = 0;
    decltype(MmsPhysicsSolverV1_1::stepSoft) stepSoft = nullptr;
    decltype(MmsPhysicsSolverV1_2::stepSoftWorld) stepSoftWorld = nullptr;
    decltype(MmsPhysicsSolverWithSettingsV1::settingsSchema) settingsSchema = nullptr;
    decltype(MmsPhysicsSolverWithSettingsV1::applySettings) applySettings = nullptr;
    std::wstring name;
    std::vector<std::weak_ptr<World>> worlds;

    void Retire() noexcept {
        for (const auto& entry : worlds)
            if (auto world = entry.lock()) world->Reset();
        worlds.clear();
    }
};

struct WorldRetirement {
    static void Enqueue(World* world) noexcept;
    static void Drain() noexcept;
};

namespace {
thread_local bool busy = false;
thread_local bool drainingRetirements = false;
thread_local World* firstRetired = nullptr;
thread_local World* lastRetired = nullptr;
thread_local MmsHandle next = 1, active = 0;
thread_local std::map<MmsHandle, std::shared_ptr<Registration>> registrations;

template<class Callback> MmsResult Invoke(Callback call) noexcept {
    if (busy) return MMS_E_BUSY;
    busy = true;
    struct EndCallback {
        ~EndCallback() {
            busy = false;
            WorldRetirement::Drain();
        }
    } end;
    try { return call(); }
    catch (...) { return MMS_E_FAILED; }
}

Registration* Find(const void* owner, MmsHandle handle) noexcept {
    const auto found = registrations.find(handle);
    return found != registrations.end() && found->second->owner == owner ? found->second.get() : nullptr;
}
}

void WorldRetirement::Enqueue(World* world) noexcept {
    // Keep the world and its registration alive until the current callback
    // returns. The world doubles as its queue node so release cannot allocate.
    if (lastRetired) lastRetired->nextRetired_ = world;
    else firstRetired = world;
    lastRetired = world;
    Drain();
}

void WorldRetirement::Drain() noexcept {
    if (busy || drainingRetirements) return;
    drainingRetirements = true;
    while (auto* world = firstRetired) {
        firstRetired = world->nextRetired_;
        if (!firstRetired) lastRetired = nullptr;
        delete world;
    }
    drainingRetirements = false;
}

World::World(std::shared_ptr<Registration> provider) : registration_(std::move(provider)) {}
World::~World() { Reset(); }
void World::Reset() noexcept {
    const auto handle = std::exchange(handle_, nullptr);
    if (handle) Invoke([&] { registration_->api.destroy(registration_->api.user, handle); return MMS_OK; });
}
bool World::WantsStepTiming() const noexcept {
    return handle_ && (registration_->capabilities & MMS_PHYSICS_CAP_STEP_TIMING) != 0;
}
bool World::Step(const MmsPhysicsStepV1& step) const noexcept {
    return handle_ && Invoke([&] { return registration_->api.step(registration_->api.user, handle_, &step); }) == MMS_OK;
}
bool World::Step(const MmsPhysicsStepV1_1& extended) const noexcept {
    if (!handle_) return false;
    if (WantsStepTiming())
        return Invoke([&] { return registration_->api.step(registration_->api.user, handle_, &extended.base); }) == MMS_OK;
    // The solver never negotiated the capability. Give it the exact 1.0 record
    // it expects instead of the 1.3 header around the same base fields.
    MmsPhysicsStepV1 legacy = extended.base;
    legacy.h = {sizeof(MmsPhysicsStepV1), 1, 0};
    return Invoke([&] { return registration_->api.step(registration_->api.user, handle_, &legacy); }) == MMS_OK;
}
bool World::HasSoftStep() const noexcept {
    return handle_ && registration_->stepSoftWorld;
}
bool World::StepSoft(const MmsPhysicsSoftStepV1& step) const noexcept {
    return HasSoftStep() &&
        Invoke([&] { return registration_->stepSoftWorld(registration_->api.user, handle_, &step); }) == MMS_OK;
}

MmsResult Register(const void* owner, const MmsPhysicsSolverV1* table, MmsHandle* out, std::wstring_view name) noexcept {
    if (!out) return MMS_E_ARGUMENT;
    *out = 0;
    if (busy) return MMS_E_BUSY;
    if (!owner || !table || table->h.size < sizeof(*table)) return MMS_E_ARGUMENT;
    if (table->h.major != 1) return MMS_E_VERSION;
    // Registering the engine-settings table (service 1.4) is independent of the
    // soft-body table; 1.3 had no table of its own.
    const auto minor = table->h.minor;
    if (minor != 0 && minor != MMS_PHYSICS_BACKEND_SOFT_MINOR &&
        minor != MMS_PHYSICS_BACKEND_SOFT_WORLD_MINOR &&
        minor != MMS_PHYSICS_BACKEND_SETTINGS_MINOR) return MMS_E_VERSION;
    if (!table->create || !table->step || !table->destroy) return MMS_E_ARGUMENT;
    decltype(MmsPhysicsSolverV1_1::stepSoft) stepSoft = nullptr;
    decltype(MmsPhysicsSolverV1_2::stepSoftWorld) stepSoftWorld = nullptr;
    decltype(MmsPhysicsSolverWithSettingsV1::settingsSchema) settingsSchema = nullptr;
    decltype(MmsPhysicsSolverWithSettingsV1::applySettings) applySettings = nullptr;
    if (minor == MMS_PHYSICS_BACKEND_SOFT_MINOR) {
        if (table->h.size < sizeof(MmsPhysicsSolverV1_1)) return MMS_E_ARGUMENT;
        stepSoft = reinterpret_cast<const MmsPhysicsSolverV1_1*>(table)->stepSoft;
    } else if (minor == MMS_PHYSICS_BACKEND_SOFT_WORLD_MINOR) {
        if (table->h.size < sizeof(MmsPhysicsSolverV1_2)) return MMS_E_ARGUMENT;
        stepSoftWorld = reinterpret_cast<const MmsPhysicsSolverV1_2*>(table)->stepSoftWorld;
    } else if (minor == MMS_PHYSICS_BACKEND_SETTINGS_MINOR) {
        if (table->h.size < sizeof(MmsPhysicsSolverWithSettingsV1)) return MMS_E_ARGUMENT;
        const auto* settings = reinterpret_cast<const MmsPhysicsSolverWithSettingsV1*>(table);
        settingsSchema = settings->settingsSchema;
        applySettings = settings->applySettings;
    }
    if (bool(table->capabilities & MMS_PHYSICS_CAP_SOFT_BODY) != (stepSoft || stepSoftWorld)) return MMS_E_ARGUMENT;
    if (bool(table->capabilities & MMS_PHYSICS_CAP_ENGINE_SETTINGS) != (settingsSchema && applySettings)) return MMS_E_ARGUMENT;
    if (next == 0) return MMS_E_BUSY;
    try {
        auto entry = std::make_shared<Registration>();
        entry->owner = owner;
        entry->api = *table;
        entry->capabilities = table->capabilities;
        entry->stepSoft = stepSoft;
        entry->stepSoftWorld = stepSoftWorld;
        entry->settingsSchema = settingsSchema;
        entry->applySettings = applySettings;
        entry->name = name;
        registrations.emplace(next, std::move(entry));
        *out = next++;
        return MMS_OK;
    } catch (...) { return MMS_E_MEMORY; }
}
MmsResult Query(const void* owner, MmsHandle handle, MmsPhysicsSolverInfoV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
    const auto* registration = Find(owner, handle);
    if (!registration) return MMS_E_NOT_FOUND;
    *out = {{sizeof(*out), 1, 0}, registration->capabilities, active == handle, 0};
    return MMS_OK;
}
MmsResult Select(const void* owner, MmsHandle handle) noexcept {
    if (busy) return MMS_E_BUSY;
    if ((!handle && active && !Find(owner, active)) || (handle && !Find(owner, handle)))
        return MMS_E_NOT_FOUND;
    return SelectFromHost(handle);
}

MmsResult SelectFromHost(MmsHandle handle) noexcept {
    if (busy) return MMS_E_BUSY;
    if (handle && registrations.find(handle) == registrations.end()) return MMS_E_NOT_FOUND;
    if (active == handle) return MMS_OK;
    const auto previous = active;
    active = handle;
    if (previous) registrations.find(previous)->second->Retire();
    return MMS_OK;
}
MmsResult Unregister(const void* owner, MmsHandle handle) noexcept {
    if (busy) return MMS_E_BUSY;
    auto* registration = Find(owner, handle);
    if (!registration) return MMS_E_NOT_FOUND;
    if (active == handle) active = 0;
    registration->Retire();
    registrations.erase(handle);
    return MMS_OK;
}
bool RevokeOwner(const void* owner) noexcept {
    if (busy) return false;
    for (auto item = registrations.begin(); item != registrations.end();) {
        const auto& entry = item->second;
        if (entry->owner != owner) { ++item; continue; }
        if (active == item->first) active = 0;
        entry->Retire();
        item = registrations.erase(item);
    }
    return true;
}
bool Busy() noexcept { return busy; }
MmsHandle Active() noexcept { return active; }
bool HasStatelessSoftSolver() noexcept {
    const auto found = registrations.find(active);
    return !busy && found != registrations.end() && found->second->stepSoft;
}
bool HasWorldSoftSolver() noexcept {
    const auto found = registrations.find(active);
    return !busy && found != registrations.end() && found->second->stepSoftWorld;
}
bool StepStatelessSoft(const MmsPhysicsSoftStepV1& step) noexcept {
    const auto found = registrations.find(active);
    if (busy || found == registrations.end() || !found->second->stepSoft) return false;
    const auto registration = found->second;
    return Invoke([&] { return registration->stepSoft(registration->api.user, &step); }) == MMS_OK;
}
bool HasEngineSettings(MmsHandle handle) noexcept {
    const auto found = registrations.find(handle);
    return !busy && found != registrations.end() && found->second->settingsSchema &&
        found->second->applySettings;
}
std::string EngineNameUtf8(MmsHandle handle) {
    const auto found = registrations.find(handle);
    if (found == registrations.end() || found->second->name.empty()) return {};
    try { return plugins::Utf8(found->second->name); } catch (...) { return {}; }
}
std::string EngineSettingsSchemaJson(MmsHandle handle) {
    if (busy) return {};
    const auto found = registrations.find(handle);
    if (found == registrations.end() || !found->second->settingsSchema) return {};
    const auto registration = found->second;
    std::string output;
    const auto result = Invoke([&] {
        const char* schema = registration->settingsSchema(registration->api.user);
        if (!schema) return MMS_OK;
        // The pointer stays valid for the solver's lifetime, but it is a bare C
        // string: copy it within a bound instead of trusting an unknown length.
        constexpr std::size_t limit = 64 * 1024;
        std::size_t size = 0;
        while (size < limit && schema[size]) ++size;
        if (size == limit) throw std::invalid_argument("engine settings schema exceeds the limit");
        output.assign(schema, size);
        return MMS_OK;
    });
    return result == MMS_OK ? std::move(output) : std::string();
}
MmsResult ApplyEngineSettings(MmsHandle handle, std::string_view json) noexcept {
    if (busy) return MMS_E_BUSY;
    const auto found = registrations.find(handle);
    if (found == registrations.end() || !found->second->applySettings) return MMS_E_NOT_FOUND;
    if (json.size() > 64 * 1024) return MMS_E_ARGUMENT;
    const auto registration = found->second;
    try {
        std::string text(json);
        return Invoke([&] {
            return registration->applySettings(registration->api.user, text.empty() ? nullptr : text.c_str());
        });
    } catch (...) { return MMS_E_FAILED; }
}
bool WantsMeshHulls(MmsHandle handle) noexcept {
    const auto found = registrations.find(handle);
    return !busy && found != registrations.end() &&
        (found->second->capabilities & MMS_PHYSICS_CAP_MESH_HULLS) != 0;
}
std::vector<SolverChoice> Choices() {
    std::vector<SolverChoice> choices;
    choices.reserve(registrations.size());
    for (const auto& [handle, registration] : registrations)
        if (!registration->name.empty()) choices.push_back({handle, registration->name});
    return choices;
}
void SelectBuiltIn() noexcept {
    SelectFromHost(0);
}
std::shared_ptr<World> World::CreateScene(MmsHandle handle, const MmsPhysicsSceneV1* scene,
                                            uint64_t required) noexcept {
    if (busy || !handle || !scene || handle != active) return {};
    const auto provider = registrations.find(handle)->second;
    if ((provider->capabilities & required) != required) return {};
    auto world = std::shared_ptr<World>(new World(provider), WorldRetirement::Enqueue);
    auto& instances = provider->worlds;
    instances.erase(std::remove_if(instances.begin(), instances.end(),
        [](const auto& item) { return item.expired(); }), instances.end());
    instances.emplace_back(world);
    if (Invoke([&] { return provider->api.create(provider->api.user, scene, &world->handle_); }) != MMS_OK ||
        !world->handle_) return {};
    return world;
}
std::shared_ptr<World> Create(MmsHandle handle, const MmsPhysicsSceneV1& scene, uint64_t required) {
    return World::CreateScene(handle, &scene, required);
}
std::shared_ptr<World> Create(MmsHandle handle, const MmsPhysicsSceneV1_1& scene, uint64_t required) {
    return World::CreateScene(handle, reinterpret_cast<const MmsPhysicsSceneV1*>(&scene), required);
}
}
