#pragma once

#include "edge.hpp"
#include "mikumikustudio/draw_scene.hpp"

namespace mikumikustudio::core {

struct TriangleOrder {
    virtual ~TriangleOrder() = default;
    virtual std::vector<std::uint32_t> Sort(const std::vector<DrawVertex>& vertices,
        const std::vector<std::uint32_t>& indices, const std::array<float, 4>& transform) = 0;
};

// Immutable topology, prepared for a particular camera without changing
// the source pose. Buffers are borrowed until the next Prepare call.
class DrawList {
public:
    DrawList(const Model&, std::uint32_t width, std::uint32_t height);
    Matrix Prepare(const Pose&, const CameraPose&, TriangleOrder* order = nullptr);
    const auto& Vertices() const { return vertices_; }
    const auto& Indices() const { return indices_; }
    std::uint32_t OpaqueCount() const { return opaqueCount_; }
private:
    float aspect_;
    std::size_t vertexCount_;
    std::vector<DrawVertex> vertices_;
    std::vector<std::uint32_t> source_, indices_, transparent_;
    struct Edge { std::uint32_t source; core::EdgeStyle style; };
    std::vector<Edge> edges_;
    std::size_t fixedCount_;
    std::uint32_t opaqueCount_;
};

} // namespace mikumikustudio::core
