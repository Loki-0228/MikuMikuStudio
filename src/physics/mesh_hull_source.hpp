#pragma once

#include "mesh_hull.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

class btRigidBody;

namespace mikumikustudio::mdl {
struct ModelRecord;
}

namespace mikumikustudio::mesh_hull_source {

// One rigid record of a model bound to the host's Bullet body.
struct RigidBinding {
    const btRigidBody* body = nullptr;
    std::int32_t boneIndex = -1;
    bool hasRestInverse = false;
    float restInverse[16] = {};
};

// Vertex and rigid data borrowed from one model record.
struct Model {
    mesh_hull::VertexFormat format = mesh_hull::VertexFormat::Pmx;
    const void* vertices = nullptr;
    std::uint32_t vertexCount = 0;
    std::uint32_t boneCount = 0;
    const RigidBinding* rigids = nullptr;
    std::uint32_t rigidCount = 0;
};

// Owns the per-model binding arrays that Model entries point into.
struct ModelSet {
    std::vector<std::vector<RigidBinding>> bindings;
    std::vector<Model> models;
};

// Collects every model slot that has vertices and at least one rigid body bound
// to a Bullet body. Null slots are skipped.
ModelSet Build(const mdl::ModelRecord* const* models, std::size_t count);

// Publishes the model set for the current host step. The vertex arrays and
// rigid bindings stay owned by the caller and must outlive the scope. Nested
// scopes restore the previous published set on destruction.
class Scope {
public:
    explicit Scope(std::vector<Model> models) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&&) = delete;
    Scope& operator=(Scope&&) = delete;
private:
    std::vector<Model> previous_;
};

// Models published by the innermost live scope; empty when no scope is active.
const std::vector<Model>& Published() noexcept;

}
