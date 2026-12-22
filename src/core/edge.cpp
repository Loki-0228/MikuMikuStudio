#include "edge.hpp"
#include "mikumikustudio/camera_projection.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace mikumikustudio::core {
namespace {

float EdgeDistance(const Vec3& position, const CameraPose& camera, const Matrix& view, float scale) {
    // Match the modern PMX worker's FOV factor and its rounding to float
    // before multiplying by the per-vertex perspective distance.
    const double factor = 0.00004500000068219379 * (double(camera.fov) * 0.6000000238418579 + 1.) * scale;
    if (camera.orthographic) return float(std::abs(double(camera.distance)) * factor);
    const auto component = [&](int i) {
        return position[0] * view[i] + position[1] * view[i + 4] + position[2] * view[i + 8] + view[i + 12];
    };
    const float x = component(0), y = component(1), z = component(2);
    return std::sqrt(x * x + y * y + z * z) * float(factor);
}

float EdgeChannel(float value) {
    // PackPmxEdgeColor truncates each channel and keeps the low byte.
    const float scaled = value * 255.f;
    if (!(double(scaled) >= std::numeric_limits<std::int32_t>::min() &&
          double(scaled) <= std::numeric_limits<std::int32_t>::max()))
        throw std::invalid_argument("invalid PMX edge color");
    return std::uint8_t(std::int32_t(scaled)) / 255.f;
}

} // namespace

EdgeStyle EdgeForVertex(const Model& model, std::uint32_t source) {
    if (source >= model.vertices.size()) throw std::invalid_argument("invalid PMX edge vertex");
    const auto& vertex = model.vertices[source];
    if (vertex.materialIndex < 0 || std::size_t(vertex.materialIndex) >= model.materials.size())
        throw std::invalid_argument("invalid PMX edge material index");
    const auto& material = model.materials[vertex.materialIndex];
    if (!std::isfinite(vertex.edgeScale) || !std::isfinite(material.edgeSize))
        throw std::invalid_argument("non-finite PMX edge width");
    EdgeStyle style{vertex.edgeScale, material.edgeSize, {}, vertex.hasPmxEdgeData != 0};
    for (int i = 0; i < 4; ++i) style.color[i] = EdgeChannel(material.edgeColor[i]);
    return style;
}

EdgeVertex ClassicEdge(const EdgeStyle& style, const Vec3& position, const Vec3& normal,
                       const CameraPose& camera, const Matrix& view, float modelScale) {
    if (!std::isfinite(modelScale) || modelScale < 0 || !camera_projection::ValidPerspective(camera.fov, 1.f) ||
        !std::isfinite(camera.distance) || (camera.orthographic && camera.distance == 0))
        throw std::invalid_argument("invalid PMX edge width or camera");
    const float distance = style.hasPmxEdgeData ? EdgeDistance(position, camera, view, modelScale) : -.005f;
    EdgeVertex result{{}, style.color};
    for (int i = 0; i < 3; ++i) {
        float amount = distance * normal[i];
        if (style.hasPmxEdgeData) {
            amount *= style.edgeScale;
            amount *= style.edgeSize;
        }
        result.position[i] = position[i] + amount;
        if (!std::isfinite(result.position[i])) throw std::invalid_argument("non-finite PMX edge position");
    }
    return result;
}

EdgeVertex ClassicEdge(const Model& model, const Pose& pose, std::uint32_t source, const CameraPose& camera,
                       const Matrix& view, float modelScale) {
    if (pose.positions.size() != model.vertices.size() || pose.normals.size() != model.vertices.size())
        throw std::invalid_argument("invalid PMX edge pose");
    const auto style = EdgeForVertex(model, source);
    return ClassicEdge(style, pose.positions[source], pose.normals[source], camera, view, modelScale);
}

} // namespace mikumikustudio::core
