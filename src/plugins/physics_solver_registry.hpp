#pragma once

#include <mms/physics_backend.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mikumikustudio::physics_solver {
struct Registration;
struct WorldRetirement;

// Owned by a native host world. The registry can revoke its provider handle
// while the host world continues running with another solver.
class World {
public:
    bool Available() const noexcept { return handle_ != nullptr; }
    // True when the solver advertised MMS_PHYSICS_CAP_STEP_TIMING when it
    // registered; the host then offers MmsPhysicsStepV1_1 records.
    bool WantsStepTiming() const noexcept;
    bool Step(const MmsPhysicsStepV1&) const noexcept;
    // Delivers the extended record to a timing-aware solver, and exactly the
    // 1.0 record (48-byte header, minor 0) to every other solver.
    bool Step(const MmsPhysicsStepV1_1&) const noexcept;
    bool HasSoftStep() const noexcept;
    bool StepSoft(const MmsPhysicsSoftStepV1&) const noexcept;
    void Reset() noexcept;
private:
    friend std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1&, uint64_t);
    friend std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1_1&, uint64_t);
    friend struct Registration;
    friend struct WorldRetirement;
    explicit World(std::shared_ptr<Registration>);
    ~World();
    static std::shared_ptr<World> CreateScene(MmsHandle, const MmsPhysicsSceneV1*, uint64_t) noexcept;
    std::shared_ptr<Registration> registration_;
    MmsPhysicsWorld handle_ = nullptr;
    World* nextRetired_ = nullptr;
};

struct SolverChoice {
    MmsHandle handle;
    std::wstring name;
};

MmsResult Register(const void* owner, const MmsPhysicsSolverV1*, MmsHandle*, std::wstring_view name = {}) noexcept;
MmsResult Query(const void* owner, MmsHandle, MmsPhysicsSolverInfoV1*) noexcept;
MmsResult Select(const void* owner, MmsHandle) noexcept;
MmsResult Unregister(const void* owner, MmsHandle) noexcept;
bool RevokeOwner(const void* owner) noexcept;
bool Busy() noexcept;
MmsHandle Active() noexcept;
// Engine-specific settings (service 1.4). Solvers that registered an
// MmsPhysicsSolverWithSettingsV1 table and advertised
// MMS_PHYSICS_CAP_ENGINE_SETTINGS expose a schema document and accept a values
// object before their first world creation.
bool HasEngineSettings(MmsHandle) noexcept;
// UTF-8 display name of the registration; empty for an unnamed solver.
std::string EngineNameUtf8(MmsHandle);
// Copy of the solver's UTF-8 schema document; empty when the solver has none.
std::string EngineSettingsSchemaJson(MmsHandle);
// Calls applySettings(user, json). Empty json passes NULL and resets the
// solver to its defaults. Returns MMS_E_BUSY inside another solver callback.
MmsResult ApplyEngineSettings(MmsHandle, std::string_view json) noexcept;
// True when the registration advertised MMS_PHYSICS_CAP_MESH_HULLS; the host
// then sends MmsPhysicsSceneV1_1 to create.
bool WantsMeshHulls(MmsHandle) noexcept;
bool HasStatelessSoftSolver() noexcept;
bool HasWorldSoftSolver() noexcept;
bool StepStatelessSoft(const MmsPhysicsSoftStepV1&) noexcept;
std::vector<SolverChoice> Choices();
MmsResult SelectFromHost(MmsHandle) noexcept;
void SelectBuiltIn() noexcept;
std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1&, uint64_t required);
// Extended create scene (service 1.5). The solver observes the header through
// the base pointer and must read it before using the hull fields.
std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1_1&, uint64_t required);
}
