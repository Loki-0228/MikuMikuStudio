#include "mesh_hull.hpp"
#include "mikumikustudio/subrecord_layout.hpp"

#include <mms/physics_backend.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mikumikustudio::mesh_hull {
namespace {

bool Finite(float value) noexcept { return std::isfinite(value); }

bool FinitePosition(const float position[3]) noexcept {
    return Finite(position[0]) && Finite(position[1]) && Finite(position[2]);
}

bool ValidBone(std::int32_t bone, std::uint32_t boneCount) noexcept {
    return bone >= 0 && static_cast<std::uint32_t>(bone) < boneCount;
}

void TransformPoint(const float inverse[16], const float position[3], float out[3]) noexcept {
    for (int row = 0; row < 3; ++row)
        out[row] = inverse[row] * position[0] + inverse[4 + row] * position[1] +
            inverse[8 + row] * position[2] + inverse[12 + row];
}

bool AllFinite(const float values[16]) noexcept {
    for (int i = 0; i < 16; ++i)
        if (!Finite(values[i])) return false;
    return true;
}

// Deterministic spread test: coincident or collinear point sets cannot define
// a volumetric hull, so the body keeps its analytic primitive instead.
bool Degenerate(const std::vector<float>& points) noexcept {
    const std::size_t count = points.size() / 3;
    if (count < 4) return true;
    double centroid[3] = {0, 0, 0};
    for (std::size_t i = 0; i < count; ++i)
        for (int axis = 0; axis < 3; ++axis) centroid[axis] += points[i * 3 + axis];
    for (int axis = 0; axis < 3; ++axis) centroid[axis] /= double(count);
    const auto distance2 = [&](std::size_t index, const double point[3]) {
        double sum = 0;
        for (int axis = 0; axis < 3; ++axis) {
            const double delta = double(points[index * 3 + axis]) - point[axis];
            sum += delta * delta;
        }
        return sum;
    };
    // Farthest point from the centroid, then the farthest point from that one.
    std::size_t first = 0;
    double radius2 = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double d = distance2(i, centroid);
        if (d > radius2) { radius2 = d; first = i; }
    }
    const double scale = std::max(1.0, std::abs(centroid[0]) + std::abs(centroid[1]) +
        std::abs(centroid[2]));
    if (std::sqrt(radius2) <= 1e-5 * scale) return true;
    double anchor[3] = {points[first * 3], points[first * 3 + 1], points[first * 3 + 2]};
    std::size_t second = 0;
    double span2 = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double d = distance2(i, anchor);
        if (d > span2) { span2 = d; second = i; }
    }
    const double span = std::sqrt(span2);
    if (span <= 1e-5 * scale) return true;
    const double direction[3] = {
        double(points[second * 3]) - anchor[0],
        double(points[second * 3 + 1]) - anchor[1],
        double(points[second * 3 + 2]) - anchor[2]};
    double maximumOffset = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double offset[3] = {
            double(points[i * 3]) - anchor[0],
            double(points[i * 3 + 1]) - anchor[1],
            double(points[i * 3 + 2]) - anchor[2]};
        // Perpendicular distance to the anchor-second line.
        const double cross[3] = {
            offset[1] * direction[2] - offset[2] * direction[1],
            offset[2] * direction[0] - offset[0] * direction[2],
            offset[0] * direction[1] - offset[1] * direction[0]};
        const double offsetLength = std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] +
            cross[2] * cross[2]) / span;
        maximumOffset = std::max(maximumOffset, offsetLength);
    }
    return maximumOffset <= 1e-4 * span;
}

}  // namespace

bool InvertAffine(const float matrix[16], float inverse[16]) noexcept {
    if (!AllFinite(matrix)) return false;
    const float a = matrix[0], b = matrix[4], c = matrix[8];
    const float d = matrix[1], e = matrix[5], f = matrix[9];
    const float g = matrix[2], h = matrix[6], i = matrix[10];
    const double determinant =
        double(a) * (double(e) * i - double(f) * h) -
        double(b) * (double(d) * i - double(f) * g) +
        double(c) * (double(d) * h - double(e) * g);
    if (!std::isfinite(determinant) || std::abs(determinant) <= 1e-9) return false;
    const double scale = 1.0 / determinant;
    inverse[0] = float((double(e) * i - double(f) * h) * scale);
    inverse[1] = float((double(f) * g - double(d) * i) * scale);
    inverse[2] = float((double(d) * h - double(e) * g) * scale);
    inverse[3] = 0;
    inverse[4] = float((double(c) * h - double(b) * i) * scale);
    inverse[5] = float((double(a) * i - double(c) * g) * scale);
    inverse[6] = float((double(b) * g - double(a) * h) * scale);
    inverse[7] = 0;
    inverse[8] = float((double(b) * f - double(c) * e) * scale);
    inverse[9] = float((double(c) * d - double(a) * f) * scale);
    inverse[10] = float((double(a) * e - double(b) * d) * scale);
    inverse[11] = 0;
    inverse[12] = -(inverse[0] * matrix[12] + inverse[4] * matrix[13] + inverse[8] * matrix[14]);
    inverse[13] = -(inverse[1] * matrix[12] + inverse[5] * matrix[13] + inverse[9] * matrix[14]);
    inverse[14] = -(inverse[2] * matrix[12] + inverse[6] * matrix[13] + inverse[10] * matrix[14]);
    inverse[15] = 1;
    for (int value = 0; value < 16; ++value)
        if (!Finite(inverse[value])) return false;
    return true;
}

bool PmxInfluencesBone(const mdl::PmxVertex& vertex, std::int32_t boneIndex,
                       std::uint32_t boneCount) noexcept {
    if (!ValidBone(boneIndex, boneCount)) return false;
    for (int slot = 0; slot < 4; ++slot) {
        if (vertex.bone[slot] != boneIndex) continue;
        if (!Finite(vertex.weight[slot])) continue;
        if (vertex.weight[slot] >= 0.5f) return true;
    }
    return false;
}

bool PmdInfluencesBone(const mdl::PmdVertex& vertex, std::int32_t boneIndex,
                       std::uint32_t boneCount) noexcept {
    if (!ValidBone(boneIndex, boneCount)) return false;
    const int percent = int(vertex.weightPercent);
    if (percent >= 50)
        return vertex.bone[0] == boneIndex && ValidBone(vertex.bone[0], boneCount);
    return vertex.bone[1] == boneIndex && ValidBone(vertex.bone[1], boneCount);
}

void BuildHulls(const ModelInput* models, std::size_t modelCount, const Limits& limits,
                std::vector<Hull>& hulls) {
    hulls.clear();
    if (!models || limits.maximumPointsPerBody < 4 || limits.maximumPointsTotal < 4) return;
    std::uint64_t used = 0;
    std::vector<std::uint32_t> seen;
    for (std::size_t model = 0; model < modelCount; ++model) {
        const auto& input = models[model];
        if (!input.vertices || !input.vertexCount || !input.rigids || !input.rigidCount || !input.boneCount) continue;
        const bool pmx = input.format == VertexFormat::Pmx;

        // Pre-validate candidates and mark referenced bones so we scan the mesh
        // vertices exactly once in O(V) instead of O(R * V * 2).
        std::vector<std::uint8_t> neededBone(input.boneCount, 0);
        std::vector<std::uint8_t> validCandidate(input.rigidCount, 0);
        std::vector<std::array<float, 16>> candidateInverse(input.rigidCount);
        bool anyNeeded = false;
        for (std::uint32_t rigid = 0; rigid < input.rigidCount; ++rigid) {
            const auto& candidate = input.rigids[rigid];
            if (candidate.shape == MMS_PHYSICS_SHAPE_PLANE) continue;
            if (!ValidBone(candidate.boneIndex, input.boneCount)) continue;
            float* inverse = candidateInverse[rigid].data();
            if (candidate.hasRestInverse) {
                float check[16];
                if (!InvertAffine(candidate.restInverse, check)) continue;
                for (int value = 0; value < 16; ++value) inverse[value] = candidate.restInverse[value];
            } else if (!InvertAffine(candidate.initialWorld, inverse)) {
                continue;
            }
            validCandidate[rigid] = 1;
            neededBone[static_cast<std::size_t>(candidate.boneIndex)] = 1;
            anyNeeded = true;
        }
        if (!anyNeeded) continue;

        std::vector<std::vector<std::uint32_t>> boneVertices(input.boneCount);
        if (pmx) {
            const auto* verts = static_cast<const mdl::PmxVertex*>(input.vertices);
            for (std::uint32_t vertex = 0; vertex < input.vertexCount; ++vertex) {
                const auto& v = verts[vertex];
                if (!FinitePosition(v.position)) continue;
                std::int32_t matched[4] = {-1, -1, -1, -1};
                int matchedCount = 0;
                for (int slot = 0; slot < 4; ++slot) {
                    const std::int32_t b = v.bone[slot];
                    if (!ValidBone(b, input.boneCount) || !neededBone[static_cast<std::size_t>(b)]) continue;
                    if (!Finite(v.weight[slot]) || v.weight[slot] < 0.5f) continue;
                    bool dup = false;
                    for (int k = 0; k < matchedCount; ++k) {
                        if (matched[k] == b) { dup = true; break; }
                    }
                    if (!dup) {
                        matched[matchedCount++] = b;
                        boneVertices[static_cast<std::size_t>(b)].push_back(vertex);
                    }
                }
            }
        } else {
            const auto* verts = static_cast<const mdl::PmdVertex*>(input.vertices);
            for (std::uint32_t vertex = 0; vertex < input.vertexCount; ++vertex) {
                const auto& v = verts[vertex];
                if (!FinitePosition(v.position)) continue;
                const std::int32_t b = (int(v.weightPercent) >= 50) ? v.bone[0] : v.bone[1];
                if (!ValidBone(b, input.boneCount) || !neededBone[static_cast<std::size_t>(b)]) continue;
                boneVertices[static_cast<std::size_t>(b)].push_back(vertex);
            }
        }

        const auto position = [&](std::uint32_t vertex) -> const float* {
            return pmx
                ? static_cast<const mdl::PmxVertex*>(input.vertices)[vertex].position
                : static_cast<const mdl::PmdVertex*>(input.vertices)[vertex].position;
        };

        for (std::uint32_t rigid = 0; rigid < input.rigidCount; ++rigid) {
            if (!validCandidate[rigid]) continue;
            const auto& candidate = input.rigids[rigid];
            if (std::find(seen.begin(), seen.end(), candidate.bodyIndex) != seen.end()) continue;
            const auto& verts = boneVertices[static_cast<std::size_t>(candidate.boneIndex)];
            const std::uint32_t accepted = static_cast<std::uint32_t>(verts.size());
            if (accepted < 4) continue;
            const std::uint64_t remaining = limits.maximumPointsTotal - used;
            if (remaining < 4) break;
            const std::uint64_t cap = std::min<std::uint64_t>(limits.maximumPointsPerBody, remaining);
            const std::uint32_t stride = std::uint32_t(
                (std::uint64_t(accepted) + cap - 1) / cap);
            const float* inverse = candidateInverse[rigid].data();
            std::vector<float> points;
            points.reserve(std::size_t(cap) * 3);
            for (std::uint32_t idx = 0; idx < accepted; idx += stride) {
                const float* modelPosition = position(verts[idx]);
                float local[3];
                TransformPoint(inverse, modelPosition, local);
                if (!FinitePosition(local)) continue;
                points.push_back(local[0]);
                points.push_back(local[1]);
                points.push_back(local[2]);
            }
            const std::size_t count = points.size() / 3;
            if (count < 4 || count > cap) continue;
            if (Degenerate(points)) continue;
            used += count;
            seen.push_back(candidate.bodyIndex);
            hulls.push_back({candidate.bodyIndex, std::move(points)});
        }
    }
}

}
