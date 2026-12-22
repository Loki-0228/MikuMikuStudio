#include "draw_list.hpp"
#include "mikumikustudio/camera_projection.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mikumikustudio::core {
namespace {

// Same depth keys and stable PMX order as d3d12_sort.hlsl. An explicitly
// selected GPU sorter must succeed and never falls back here on failure.
std::vector<std::uint32_t> SortCpu(const std::vector<DrawVertex>& vertices,
                                   const std::vector<std::uint32_t>& indices,
                                   const std::array<float, 4>& transform) {
    struct Entry { float depth; std::size_t start; };
    std::vector<Entry> entries;
    entries.reserve(indices.size() / 3);
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        float depth = 0;
        for (unsigned j = 0; j < 3; ++j) {
            const auto& p = vertices[indices[i + j]].position;
            depth += (p[0] * transform[0] + p[1] * transform[1] + p[2] * transform[2] + transform[3]) / 3.f;
        }
        if (!std::isfinite(depth)) throw std::invalid_argument("non-finite triangle depth");
        entries.push_back({depth, i});
    }
    std::stable_sort(entries.begin(), entries.end(),
        [](const auto& a, const auto& b) { return a.depth > b.depth; });
    std::vector<std::uint32_t> result;
    result.reserve(indices.size());
    for (const auto& item : entries)
        result.insert(result.end(), indices.begin() + item.start, indices.begin() + item.start + 3);
    return result;
}
} // namespace

DrawList::DrawList(const Model& model, std::uint32_t width, std::uint32_t height)
    : aspect_(float(width) / std::max(1u, height)), vertexCount_(model.vertices.size()) {
    if (!width || !height) throw std::invalid_argument("empty viewport");
    if (model.indices.size() > UINT32_MAX) throw std::length_error("too many indices");
    std::vector<std::uint32_t> local(vertexCount_, UINT32_MAX);
    std::size_t cursor = 0;
    for (const auto& material : model.materials) {
        if (material.firstIndex != cursor || material.indexCount % 3 ||
            material.indexCount > model.indices.size() - cursor)
            throw std::invalid_argument("invalid material index range");
        for (const auto value : material.diffuse)
            if (!std::isfinite(value)) throw std::invalid_argument("invalid diffuse color");
        const auto first = vertices_.size();
        const float alpha = material.diffuse[3];
        auto& draw = alpha >= 1 ? indices_ : transparent_;
        const auto end = cursor + material.indexCount;
        for (; cursor < end; ++cursor) {
            const auto i = model.indices[cursor];
            if (i >= vertexCount_) throw std::invalid_argument("invalid PMX mesh index");
            if (alpha <= 0) continue;
            auto& slot = local[i];
            if (slot == UINT32_MAX || slot < first) {
                slot = static_cast<std::uint32_t>(vertices_.size());
                source_.push_back(i);
                const float face = (material.flags & 1) ? 0.f : 1.f;
                vertices_.push_back({{}, {0, 0, 0, face}, material.diffuse});
            }
            draw.push_back(slot);
        }
    }
    if (cursor != model.indices.size()) throw std::invalid_argument("incomplete PMX materials");
    opaqueCount_ = static_cast<std::uint32_t>(indices_.size());
    // Opaque depth masks the expanded back faces. Blend the shell before
    // the sorted glass so it cannot paint over a translucent front face.
    std::fill(local.begin(), local.end(), UINT32_MAX);
    for (const auto& material : model.materials) {
        if ((material.flags & 0xd0) != 0x10 || material.diffuse[3] <= 0) continue;
        if (indices_.size() + transparent_.size() + material.indexCount > UINT32_MAX)
            throw std::length_error("outline exceeds index capacity");
        for (std::size_t j = 0; j < material.indexCount; ++j) {
            const auto i = model.indices[material.firstIndex + j];
            if (local[i] == UINT32_MAX) {
                local[i] = static_cast<std::uint32_t>(vertices_.size());
                edges_.push_back({i, core::EdgeForVertex(model, i)});
                vertices_.push_back({{}, {0, 0, 0, -1}, {}});
            }
            indices_.push_back(local[i]);
        }
    }
    fixedCount_ = indices_.size();
    indices_.reserve(fixedCount_ + transparent_.size());
}

Matrix DrawList::Prepare(const Pose& pose, const CameraPose& camera, TriangleOrder* order) {
    namespace projection = camera_projection;
    if (pose.positions.size() != vertexCount_ || pose.normals.size() != vertexCount_)
        throw std::invalid_argument("pose does not match model");
    core::Matrix rotation{}, view{}, proj{}, wvp{};
    if (!std::isfinite(camera.distance) ||
        !projection::OrbitWorldLH(camera.focus.data(), camera.yaw, camera.pitch, camera.roll,
            nullptr, rotation.data(), view.data()) ||
        !(camera.orthographic ? projection::OrthographicLH(camera.distance, aspect_, proj.data())
                              : projection::PerspectiveLH(camera.fov, aspect_, proj.data())))
        throw std::invalid_argument("invalid camera");
    view[14] -= camera.distance;
    for (int row = 0; row < 16; row += 4)
        for (int col = 0; col < 4; ++col)
            for (int k = 0; k < 4; ++k)
                wvp[row + col] += view[row + k] * proj[k * 4 + col];

    for (std::size_t i = 0; i < source_.size(); ++i) {
        const auto& p = pose.positions[source_[i]];
        const auto& n = pose.normals[source_[i]];
        vertices_[i].position = {p[0], p[1], p[2], 1};
        vertices_[i].normal = {n[0], n[1], n[2], vertices_[i].normal[3]};
    }
    for (std::size_t i = 0; i < edges_.size(); ++i) {
        const auto& edge = edges_[i];
        const auto v = core::ClassicEdge(edge.style, pose.positions[edge.source],
                                         pose.normals[edge.source], camera, view);
        auto& out = vertices_[source_.size() + i];
        out.position = {v.position[0], v.position[1], v.position[2], 1};
        out.color = v.color;
    }
    const std::array<float, 4> depth{view[2], view[6], view[10], view[14]};
    const auto sorted = order ? order->Sort(vertices_, transparent_, depth)
                              : SortCpu(vertices_, transparent_, depth);
    indices_.resize(fixedCount_);
    indices_.insert(indices_.end(), sorted.begin(), sorted.end());
    return wvp;
}

} // namespace mikumikustudio::core
