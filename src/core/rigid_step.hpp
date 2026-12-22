#pragma once
#include "mikumikustudio/core_scene.hpp"
#include <memory>

class btRigidBody;
class btTypedConstraint;

namespace mikumikustudio::core {

// The headless sampler owns the Bullet objects even when another solver
// integrates them. The ground is slot 0, followed by the PMX bodies in file
// order. All references are borrowed only for the duration of this call.
struct RigidStep {
    virtual ~RigidStep() = default;
    virtual void Advance(const Model&, const std::vector<btRigidBody*>& slots,
                         const std::vector<std::unique_ptr<btTypedConstraint>>& joints, bool initial) = 0;
};

bool SimulateWithRigidStep(RigidStep&, const Model&, const Motion&, const std::vector<double>& frames,
                           unsigned rate, const std::function<bool(double, const Pose&)>& consume,
                           std::string& error, VertexSkinner* skinner = nullptr);

} // namespace mikumikustudio::core
