#pragma once

#include "mesh_hull.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class btRigidBody;

namespace mikumikustudio::mdl {
struct ModelRecord;
}

namespace mikumikustudio::mesh_hull_source {

// Immutable precomputed per-model rigid-body hull point clouds, built once
// when a model creates or rebuilds its rigid physics and reused across solver
// creation, engine switching, playback resets, and offline baking.
struct PrecomputedModel;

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
    std::shared_ptr<const PrecomputedModel> precomputed;
    std::uint64_t modelIdentity = 0;
};

// Owns the per-model binding arrays that Model entries point into.
struct ModelSet {
    std::vector<std::vector<RigidBinding>> bindings;
    std::vector<Model> models;
};

// Precomputes and caches body-local hull point clouds for every rigid body of
// one model right after its physics table is built or rebuilt.
void PrecomputeModel(const mdl::ModelRecord* record);

// Drops the cached precomputed hulls for a model when it is disposed.
void InvalidateModel(const mdl::ModelRecord* record) noexcept;

// Looks up a precomputed point cloud for one Bullet rigid body inside a
// precomputed model snapshot. Returns nullptr when the body has no valid hull.
const std::vector<float>* FindPrecomputedHull(
    const PrecomputedModel* precomputed, const btRigidBody* body) noexcept;

// Collects every model slot that has vertices and at least one rigid body bound
// to a Bullet body. Null slots are skipped.
ModelSet Build(const mdl::ModelRecord* const* models, std::size_t count);

// Publishes the model set for the current host step. The vertex arrays and
// rigid bindings stay owned by the caller and must outlive the scope. Nested
// scopes restore the previous published set on destruction.
class Scope {
public:
    explicit Scope(std::vector<Model> models) noexcept;
    // Defers Build() until Published() is actually queried (for example, when
    // an external solver creates or recreates its world). The model pointer
    // array and records must outlive the scope.
    Scope(const mdl::ModelRecord* const* models, std::size_t count) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&&) = delete;
    Scope& operator=(Scope&&) = delete;
private:
    std::vector<Model> previous_;
    const mdl::ModelRecord* const* previousLazyModels_ = nullptr;
    std::size_t previousLazyCount_ = 0;
    bool previousLazyMaterialized_ = false;
    ModelSet previousLazyStorage_;
};

// Models published by the innermost live scope; empty when no scope is active.
const std::vector<Model>& Published() noexcept;

}
