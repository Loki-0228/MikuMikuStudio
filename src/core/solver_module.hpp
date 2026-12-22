#pragma once

#include <mms/physics_backend.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace mikumikustudio::core {

// A synchronous host for one explicitly chosen native physics plugin and one
// world. All calls, including destruction, belong to the constructing thread.
// Close before discarding the object so MMS_E_BUSY can be retried. IsOpen()
// includes a module retained while stopping, which cannot create or step.
class SolverModule {
public:
    SolverModule() noexcept;
    ~SolverModule();
    SolverModule(const SolverModule&) = delete;
    SolverModule& operator=(const SolverModule&) = delete;

    MmsResult Open(const std::filesystem::path& absolutePath, const std::string& pluginId,
                   std::string& error) noexcept;
    MmsResult CreateWorld(const MmsPhysicsSceneV1&) noexcept;
    // Required outputs are published together. A callback failure or invalid
    // output discards the advanced world. Bad input leaves the world intact.
    MmsResult Step(const MmsPhysicsStepV1&) noexcept;
    MmsResult Reset() noexcept;
    MmsResult Close() noexcept;

    bool IsOpen() const noexcept;
    bool HasWorld() const noexcept;
    std::uint64_t Capabilities() const noexcept;

private:
    struct State;
    const std::thread::id owner_;
    std::unique_ptr<State> state_;
    MmsResult Access() const noexcept;
};

} // namespace mikumikustudio::core
