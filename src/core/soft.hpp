#pragma once

#include "mikumikustudio/core_scene.hpp"

class btRigidBody;
class btSoftRigidDynamicsWorld;

namespace mikumikustudio::core {

// Owned by one private simulation. The world and its rigid bodies must
// outlive the cloth attached to them.
class SoftWorld {
    struct Part;
    btSoftRigidDynamicsWorld* world_ = nullptr;
    std::vector<Part> parts_;
    std::size_t vertexCount_ = 0;
    unsigned captures_ = 0;
public:
    SoftWorld();
    ~SoftWorld();
    SoftWorld(const SoftWorld&) = delete;
    SoftWorld& operator=(const SoftWorld&) = delete;

    void Clear() noexcept;
    void Create(btSoftRigidDynamicsWorld&, const Model&, const std::vector<btRigidBody*>&, const Pose& initial);
    void Sync(const Pose& animated);
    void Capture();
    // Zero selects the latest fixed step. Intermediate samples never modify
    // the solver's nodes or become the next step's animation targets.
    void Apply(Pose&, double fraction) const;
};
} // namespace mikumikustudio::core
