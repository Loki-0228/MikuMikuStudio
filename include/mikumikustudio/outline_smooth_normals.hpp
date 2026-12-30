#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/model_vertex.hpp"

namespace mikumikustudio::outline_smooth_normals {

struct Table {
    std::vector<std::array<float, 3>> normals;
    std::vector<std::uint8_t> hasSmooth;
};

namespace detail {

struct PositionKey {
    std::int32_t material;
    std::int32_t x, y, z;
    bool operator==(const PositionKey& o) const noexcept {
        return material == o.material && x == o.x && y == o.y && z == o.z;
    }
};

struct PositionKeyHash {
    std::size_t operator()(const PositionKey& k) const noexcept {
        std::uint64_t h = static_cast<std::uint32_t>(k.material);
        h = (h * 0x9e3779b97f4a7c15ULL) ^ static_cast<std::uint32_t>(k.x);
        h = (h * 0x9e3779b97f4a7c15ULL) ^ static_cast<std::uint32_t>(k.y);
        h = (h * 0x9e3779b97f4a7c15ULL) ^ static_cast<std::uint32_t>(k.z);
        return static_cast<std::size_t>(h ^ (h >> 33));
    }
};

inline std::int32_t Quantize(float v) noexcept {
    if (!std::isfinite(v)) return 0;
    const double scaled = static_cast<double>(v) * 10000.0;
    if (scaled >= 2147483647.0) return 2147483647;
    if (scaled <= -2147483648.0) return -2147483647 - 1;
    return static_cast<std::int32_t>(std::llround(scaled));
}

struct CacheEntry {
    unsigned vertexCount = 0;
    const void* vertexData = nullptr;
    std::shared_ptr<const Table> table;
};

inline std::mutex& CacheMutex() {
    static std::mutex m;
    return m;
}

inline std::unordered_map<const mdl::ModelRecord*, CacheEntry>& CacheMap() {
    static std::unordered_map<const mdl::ModelRecord*, CacheEntry> map;
    return map;
}

}  // namespace detail

inline std::shared_ptr<const Table> Build(unsigned count,
                                          const mdl::PmdVertex* pmdVertices,
                                          const mdl::PmxVertex* pmxVertices) {
    auto out = std::make_shared<Table>();
    if (!count || (!pmdVertices && !pmxVertices)) return out;
    out->normals.resize(count);
    out->hasSmooth.assign(count, 0);

    std::unordered_map<detail::PositionKey, std::array<double, 3>, detail::PositionKeyHash> sums;
    sums.reserve(count);

    for (unsigned i = 0; i < count; ++i) {
        const float* pos = pmxVertices ? pmxVertices[i].position : pmdVertices[i].position;
        const float* norm = pmxVertices ? pmxVertices[i].normal : pmdVertices[i].normal;
        const std::int32_t mat = pmxVertices ? pmxVertices[i].materialIndex : 0;
        const detail::PositionKey key{mat, detail::Quantize(pos[0]), detail::Quantize(pos[1]), detail::Quantize(pos[2])};
        const double nx = norm[0], ny = norm[1], nz = norm[2];
        const double len2 = nx * nx + ny * ny + nz * nz;
        if (len2 > 1e-12 && std::isfinite(len2)) {
            const double inv = 1.0 / std::sqrt(len2);
            auto& acc = sums[key];
            acc[0] += nx * inv;
            acc[1] += ny * inv;
            acc[2] += nz * inv;
        }
    }

    for (unsigned i = 0; i < count; ++i) {
        const float* pos = pmxVertices ? pmxVertices[i].position : pmdVertices[i].position;
        const float* norm = pmxVertices ? pmxVertices[i].normal : pmdVertices[i].normal;
        const std::int32_t mat = pmxVertices ? pmxVertices[i].materialIndex : 0;
        out->normals[i] = {norm[0], norm[1], norm[2]};
        const detail::PositionKey key{mat, detail::Quantize(pos[0]), detail::Quantize(pos[1]), detail::Quantize(pos[2])};
        const auto it = sums.find(key);
        if (it == sums.end()) continue;
        const double sx = it->second[0], sy = it->second[1], sz = it->second[2];
        const double slen2 = sx * sx + sy * sy + sz * sz;
        if (slen2 <= 1e-12 || !std::isfinite(slen2)) continue;
        const double sinv = 1.0 / std::sqrt(slen2);
        const float snx = static_cast<float>(sx * sinv);
        const float sny = static_cast<float>(sy * sinv);
        const float snz = static_cast<float>(sz * sinv);
        const float nlen2 = norm[0] * norm[0] + norm[1] * norm[1] + norm[2] * norm[2];
        if (nlen2 <= 1e-12f || !std::isfinite(nlen2)) continue;
        const float ninv = 1.0f / std::sqrt(nlen2);
        const float d = (norm[0] * snx + norm[1] * sny + norm[2] * snz) * ninv;
        // Only adopt the welded smooth normal when it stays in the same
        // hemisphere as the shading normal (keeps dot(offset, normal) > 0 for
        // enabled-edge detection and avoids collapsing zero-thickness sheets)
        // and actually differs from the per-vertex normal.
        if (d > 0.05f && d < 0.9999f) {
            out->normals[i] = {snx, sny, snz};
            out->hasSmooth[i] = 1;
        }
    }
    return out;
}

inline std::shared_ptr<const Table> ForModel(const mdl::ModelRecord& model) {
    const bool pmx = model.physicsMode == 2;
    const void* data = pmx ? static_cast<const void*>(model.pmxVertices)
                           : static_cast<const void*>(model.rawVertices);
    if (!model.vertexCount || !data) return {};
    {
        std::lock_guard<std::mutex> lock(detail::CacheMutex());
        const auto it = detail::CacheMap().find(&model);
        if (it != detail::CacheMap().end() &&
            it->second.vertexCount == model.vertexCount &&
            it->second.vertexData == data &&
            it->second.table) {
            return it->second.table;
        }
    }
    auto built = Build(model.vertexCount, pmx ? nullptr : model.rawVertices,
                       pmx ? model.pmxVertices : nullptr);
    {
        std::lock_guard<std::mutex> lock(detail::CacheMutex());
        detail::CacheMap()[&model] = {model.vertexCount, data, built};
    }
    return built;
}

inline void Invalidate(const mdl::ModelRecord* model) noexcept {
    if (!model) return;
    std::lock_guard<std::mutex> lock(detail::CacheMutex());
    detail::CacheMap().erase(model);
}

}  // namespace mikumikustudio::outline_smooth_normals
