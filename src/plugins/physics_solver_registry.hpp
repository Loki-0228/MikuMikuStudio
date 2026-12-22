#pragma once

#include <mms/physics_backend.h>
#include <cstdint>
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
    bool WantsStepTiming() const noexcept;
    bool Step(const MmsPhysicsStepV1&) const noexcept;
    bool HasSoftStep() const noexcept;
    bool StepSoft(const MmsPhysicsSoftStepV1&) const noexcept;
    void Reset() noexcept;
private:
    friend std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1&, uint64_t, bool);
    friend struct Registration;
    friend struct WorldRetirement;
    explicit World(std::shared_ptr<Registration>);
    ~World();
    static std::shared_ptr<World> CreateScene(MmsHandle, const MmsPhysicsSceneV1*, uint64_t, bool) noexcept;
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
// Changes when the current thread registers, removes or selects a provider.
std::uint64_t RoutingRevision() noexcept;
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
// Last values accepted by this registration. Empty means plugin defaults.
std::string AppliedEngineSettings(MmsHandle);
// True when the registration advertised MMS_PHYSICS_CAP_MESH_HULLS; the host
// then populates meshHulls on MmsPhysicsSceneV1 passed to create.
bool WantsMeshHulls(MmsHandle) noexcept;
bool SupportsIncrementalSync(MmsHandle) noexcept;
bool IsRegistered(MmsHandle) noexcept;
bool SupportsOfflineBake(MmsHandle) noexcept;
bool OfflineBakeOnly(MmsHandle) noexcept;
bool HasStatelessSoftSolver() noexcept;
bool HasWorldSoftSolver() noexcept;
bool HasWorldSoftSolver(MmsHandle) noexcept;
bool StepStatelessSoft(const MmsPhysicsSoftStepV1&) noexcept;
std::vector<SolverChoice> Choices();
std::vector<SolverChoice> BakeChoices();
MmsResult SelectFromHost(MmsHandle) noexcept;
void SelectBuiltIn() noexcept;
std::shared_ptr<World> Create(MmsHandle, const MmsPhysicsSceneV1&, uint64_t required,
                              bool allowInactive = false);
}
