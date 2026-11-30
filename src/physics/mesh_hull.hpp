#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mikumikustudio::mdl {
struct PmxVertex;
struct PmdVertex;
}

namespace mikumikustudio::mesh_hull {

// Vertex layout of one model's source mesh.
enum class VertexFormat { Pmx, Pmd };

// One rigid body of the captured host world, with the initial world matrix
// that the solver receives for the same body index.
struct RigidCandidate {
    std::uint32_t bodyIndex = 0;    // index into the captured body arrays
    std::uint32_t shape = 0;        // MMS_PHYSICS_SHAPE_* of the captured body
    std::int32_t boneIndex = -1;    // rigid record's bone, negative when unbound
    float initialWorld[16] = {};    // column-major captured initial transform
    bool hasRestInverse = false;    // when true, restInverse maps rest vertices to body-local space
    float restInverse[16] = {};     // model-rest -> rigid-local inverse transform
};

// One model's vertices plus the rigid candidates that belong to that model.
struct ModelInput {
    VertexFormat format = VertexFormat::Pmx;
    const void* vertices = nullptr;
    std::uint32_t vertexCount = 0;
    std::uint32_t boneCount = 0;
    const RigidCandidate* rigids = nullptr;
    std::uint32_t rigidCount = 0;
};

struct Limits {
    std::uint32_t maximumPointsPerBody = 2048;
    std::uint64_t maximumPointsTotal = 262144;
};

// Body-local point cloud for one body. Points are xyz triples.
struct Hull {
    std::uint32_t bodyIndex = 0;
    std::vector<float> points;
};

// PMX: a vertex belongs to the bone when one of its four weights is at least
// 0.5 and that slot names the bone. PMD: BDEF1/BDEF2 assignment, bone[0] for
// weightPercent >= 50 and bone[1] below that. Indices outside the model's bone
// table are ignored.
bool PmxInfluencesBone(const mdl::PmxVertex& vertex, std::int32_t boneIndex,
                       std::uint32_t boneCount) noexcept;
bool PmdInfluencesBone(const mdl::PmdVertex& vertex, std::int32_t boneIndex,
                       std::uint32_t boneCount) noexcept;

// Builds the body-local hull point clouds for the captured world. Plane
// bodies are skipped (their analytic shape stays the collision primitive), as
// are bodies without enough finite, non-degenerate points. A body appears at
// most once. Caps are applied deterministically in input order: vertices are
// sampled with a fixed stride, and a body is dropped when the remaining global
// budget cannot hold at least four points.
void BuildHulls(const ModelInput* models, std::size_t modelCount, const Limits& limits,
                std::vector<Hull>& hulls);

// Inverse of a column-major affine 4x4 transform. False when the matrix is not
// finite or singular.
bool InvertAffine(const float matrix[16], float inverse[16]) noexcept;

}
