#pragma once

#include "mikumikustudio/core_camera.hpp"

namespace mikumikustudio::core {

struct EdgeVertex {
    Vec3 position;
    std::array<float, 4> color;
};

// The draw material gates the shell. The original PMX vertex selects its
// width and straight RGBA, including where several materials share a seam.
struct EdgeStyle {
    float edgeScale, edgeSize;
    std::array<float, 4> color;
    bool hasPmxEdgeData;
};

EdgeStyle EdgeForVertex(const Model&, std::uint32_t source);

// The row-vector view already includes the orbit target and eye translation.
EdgeVertex ClassicEdge(const EdgeStyle&, const Vec3& position, const Vec3& normal,
                       const CameraPose&, const Matrix& view, float modelScale = 1.f);
EdgeVertex ClassicEdge(const Model&, const Pose&, std::uint32_t source, const CameraPose&,
                       const Matrix& view, float modelScale = 1.f);

} // namespace mikumikustudio::core
