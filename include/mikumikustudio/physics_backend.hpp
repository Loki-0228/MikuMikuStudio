#pragma once

#include <cstddef>
#include <cstdint>

class btDiscreteDynamicsWorld;

namespace mikumikustudio::mdl { struct ModelRecord; }

namespace mikumikustudio::physics_backend {
enum class Engine { Bullet275 };

inline constexpr std::uint64_t kModelSolverFollowGlobal = 0;
inline constexpr std::uint64_t kModelSolverBuiltin = ~std::uint64_t{0};

enum class StepResult {
    NotHandled,
    HandledAll,
    HandledPartialHybrid
};

// Attributes of the host time base, forwarded to an external solver that
// advertises MMS_PHYSICS_CAP_STEP_TIMING. They let one solver keep a single
// behaviour across playback frame rates: one wall-clock second carries
// timelineSpeed authored seconds dispatched as stepRateHz solver steps, while
// the host calibrates ERP/CFM and soft damping at referenceRateHz. The step
// record's own seconds stay authored (30 fps timeline) seconds, so
// seconds / timelineSpeed == 1 / stepRateHz.
struct StepTiming {
    float timelineSpeed = 1.f;
    std::uint32_t stepRateHz = 60;
    std::uint32_t referenceRateHz = 60;
    // Wall-clock seconds one playback catch-up pass may spend on physics.
    // Zero for offline simulation or callers without a frame budget.
    float frameBudgetSeconds = 0.f;
};

struct EngineOverride {
    bool active = false;
    Engine builtin = Engine::Bullet275;
    std::uint64_t solver = 0;
    // True when the caller already applied custom engine settings for this world.
    bool skipPersistedSettings = false;
};

void Select(Engine engine);
Engine Selected();
const wchar_t* Name();
// Use KeyPoolIdentity(model.displayKeys). This survives key growth, retained
// undo objects and offline scene copies. Zero denotes an unmanaged model.
void SetModelSolver(std::uint64_t modelIdentity, std::uint64_t solver);
std::uint64_t GetModelSolver(std::uint64_t modelIdentity);
void ClearModelSolvers();
bool HasHybridAssignments();

// Lightweight per-frame model publication for hybrid physics routing.
// Avoids triggering mesh_hull_source::Build() / InvertAffine() every frame.
class LiveModelScope {
public:
    LiveModelScope(const mdl::ModelRecord* const* models, std::size_t count) noexcept;
    ~LiveModelScope() noexcept;
    LiveModelScope(const LiveModelScope&) = delete;
    LiveModelScope& operator=(const LiveModelScope&) = delete;
private:
    const mdl::ModelRecord* const* prevModels_ = nullptr;
    std::size_t prevCount_ = 0;
};

bool Step(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing,
          const EngineOverride& engineOverride);
bool Step(btDiscreteDynamicsWorld& world, float seconds, const StepTiming& timing);
// Pre-1.3 call: the solver sees the default timing (1, 60, 60).
bool Step(btDiscreteDynamicsWorld& world, float seconds);
// Pre-creates the active external solver world for the current scene without
// advancing simulation time, avoiding first-frame creation stalls during audio.
bool PrepareWorld(btDiscreteDynamicsWorld& world);
void Release(btDiscreteDynamicsWorld& world);
}
