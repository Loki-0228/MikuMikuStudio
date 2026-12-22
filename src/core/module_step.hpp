#pragma once
#include "mikumikustudio/core_scene.hpp"

namespace mikumikustudio::core {
class SolverModule;

// The caller owns the open module. This operation creates private worlds,
// resets on seek or motion-type changes, and never falls back to native
// integration if the selected solver rejects a scene or a step.
bool SimulateWithSolver(SolverModule&, const Model&, const Motion&, const std::vector<double>& frames,
                        unsigned rate, const std::function<bool(double, const Pose&)>& consume,
                        std::string& error, VertexSkinner* skinner = nullptr);

} // namespace mikumikustudio::core
