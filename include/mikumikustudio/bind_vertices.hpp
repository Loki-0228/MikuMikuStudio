#pragma once
#include "mikumikustudio/model.hpp"
#include <cstring>

namespace mikumikustudio {
// Both the scene ABI and the GPU bind stream start from working arrays.
// Restore only their private copies, never the model being animated.
template<class Vertex>
bool RestoreBindVertices(const mdl::ModelRecord& model, Vertex* vertices) noexcept {
    if (model.morph0Count && !model.morph0Table) return false;
    for (unsigned i = 0; i < model.morph0Count; ++i) {
        const auto& base = model.morph0Table[i];
        if (base.vertexIndex >= model.vertexCount) return false;
        std::memcpy(vertices[base.vertexIndex].position, base.offset, 3 * sizeof(float));
    }
    if (model.physicsMode != 2) return true;
    for (unsigned family = 0; family < 5; ++family) {
        const auto count = model.uvMorphCounts.byFamily[family];
        const auto* table = model.uvMorphTables.byFamily[family];
        if (count < 0 || (count && !table)) return false;
        for (int i = 0; i < count; ++i) {
            const auto& base = table[i];
            if (base.vertexIndex < 0 || unsigned(base.vertexIndex) >= model.vertexCount) return false;
            auto& vertex = vertices[base.vertexIndex];
            if (!family) std::memcpy(vertex.uv, base.offset, 2 * sizeof(float));
            else if (family <= model.pmxAdditionalUvCount) {
                static_assert(sizeof(vertex.additionalUv) == 16 * sizeof(float));
                auto* extra = reinterpret_cast<unsigned char*>(&vertex.additionalUv);
                std::memcpy(extra + (family - 1) * 4 * sizeof(float), base.offset, 4 * sizeof(float));
            }
        }
    }
    return true;
}
} // namespace mikumikustudio
