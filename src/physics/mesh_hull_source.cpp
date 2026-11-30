#include "mesh_hull_source.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/subrecord_layout.hpp"

#include <cstring>
#include <utility>

namespace mikumikustudio::mesh_hull_source {
namespace {
thread_local std::vector<Model> published;
}

ModelSet Build(const mdl::ModelRecord* const* models, std::size_t count) {
    ModelSet set;
    if (!models) return set;
    set.bindings.reserve(count);
    set.models.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto* record = models[index];
        if (!record || !record->vertexCount) continue;
        const bool pmx = record->pmxVertices != nullptr;
        const void* vertices = pmx ? static_cast<const void*>(record->pmxVertices)
                                   : static_cast<const void*>(record->rawVertices);
        if (!vertices || !record->rigidCount || !record->rigidTable) continue;
        std::vector<RigidBinding> bindings;
        bindings.reserve(record->rigidCount);
        for (std::uint32_t rigid = 0; rigid < record->rigidCount; ++rigid) {
            const auto& entry = record->rigidTable[rigid];
            if (!entry.body) continue;
            RigidBinding binding{static_cast<const btRigidBody*>(entry.body), entry.boneIndex};
            float check[16];
            if (mesh_hull::InvertAffine(entry.invTransform, check)) {
                binding.hasRestInverse = true;
                std::memcpy(binding.restInverse, entry.invTransform, sizeof(binding.restInverse));
            }
            bindings.push_back(binding);
        }
        if (bindings.empty()) continue;
        set.bindings.push_back(std::move(bindings));
        Model model;
        model.format = pmx ? mesh_hull::VertexFormat::Pmx : mesh_hull::VertexFormat::Pmd;
        model.vertices = vertices;
        model.vertexCount = record->vertexCount;
        model.boneCount = record->boneCount;
        model.rigidCount = static_cast<std::uint32_t>(set.bindings.back().size());
        model.rigids = set.bindings.back().data();
        set.models.push_back(model);
    }
    return set;
}

Scope::Scope(std::vector<Model> models) noexcept
    : previous_(std::exchange(published, std::move(models))) {}

Scope::~Scope() { published = std::move(previous_); }

const std::vector<Model>& Published() noexcept { return published; }

}
