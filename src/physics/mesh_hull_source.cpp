#include "mesh_hull_source.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/subrecord_layout.hpp"

#include <mms/physics_backend.h>

#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace mikumikustudio::mesh_hull_source {

struct PrecomputedModel {
    mesh_hull::VertexFormat format = mesh_hull::VertexFormat::Pmx;
    const void* vertices = nullptr;
    std::uint32_t vertexCount = 0;
    std::uint32_t boneCount = 0;
    const mdl::RigidRecord* rigidTable = nullptr;
    std::uint32_t rigidCount = 0;
    std::unordered_map<const btRigidBody*, std::vector<float>> hullsByBody;
};

namespace {
std::mutex g_cacheMutex;
std::unordered_map<const mdl::ModelRecord*, std::shared_ptr<const PrecomputedModel>> g_precomputedCache;

thread_local std::vector<Model> published;
thread_local const mdl::ModelRecord* const* lazyModels = nullptr;
thread_local std::size_t lazyCount = 0;
thread_local bool lazyMaterialized = false;
thread_local ModelSet lazyStorage;

std::shared_ptr<const PrecomputedModel> BuildPrecomputed(const mdl::ModelRecord& record) {
    if (!record.vertexCount || !record.rigidCount || !record.rigidTable) return {};
    const bool pmx = record.pmxVertices != nullptr;
    const void* vertices = pmx ? static_cast<const void*>(record.pmxVertices)
                               : static_cast<const void*>(record.rawVertices);
    if (!vertices) return {};

    auto cached = std::make_shared<PrecomputedModel>();
    cached->format = pmx ? mesh_hull::VertexFormat::Pmx : mesh_hull::VertexFormat::Pmd;
    cached->vertices = vertices;
    cached->vertexCount = record.vertexCount;
    cached->boneCount = record.boneCount;
    cached->rigidTable = record.rigidTable;
    cached->rigidCount = record.rigidCount;

    std::vector<mesh_hull::RigidCandidate> candidates;
    std::vector<const btRigidBody*> candidateBodies;
    candidates.reserve(record.rigidCount);
    candidateBodies.reserve(record.rigidCount);
    for (std::uint32_t rigid = 0; rigid < record.rigidCount; ++rigid) {
        const auto& entry = record.rigidTable[rigid];
        if (!entry.body || entry.boneIndex < 0) continue;
        float check[16];
        if (!mesh_hull::InvertAffine(entry.invTransform, check)) continue;
        mesh_hull::RigidCandidate candidate;
        candidate.bodyIndex = static_cast<std::uint32_t>(candidateBodies.size());
        candidate.shape = MMS_PHYSICS_SHAPE_SPHERE; // Non-plane rigid body.
        candidate.boneIndex = entry.boneIndex;
        candidate.hasRestInverse = true;
        std::memcpy(candidate.restInverse, entry.invTransform, sizeof(candidate.restInverse));
        candidates.push_back(candidate);
        candidateBodies.push_back(static_cast<const btRigidBody*>(entry.body));
    }
    if (!candidates.empty()) {
        mesh_hull::ModelInput input{};
        input.format = cached->format;
        input.vertices = vertices;
        input.vertexCount = record.vertexCount;
        input.boneCount = record.boneCount;
        input.rigids = candidates.data();
        input.rigidCount = static_cast<std::uint32_t>(candidates.size());
        std::vector<mesh_hull::Hull> built;
        mesh_hull::BuildHulls(&input, 1, mesh_hull::Limits{}, built);
        cached->hullsByBody.reserve(built.size());
        for (auto& h : built) {
            if (h.bodyIndex < candidateBodies.size()) {
                cached->hullsByBody.emplace(candidateBodies[h.bodyIndex], std::move(h.points));
            }
        }
    }
    return cached;
}

bool MatchesRecord(const PrecomputedModel& cached, const mdl::ModelRecord& record,
                   const void* vertices, mesh_hull::VertexFormat format) noexcept {
    if (cached.format != format || cached.vertices != vertices ||
        cached.vertexCount != record.vertexCount || cached.boneCount != record.boneCount ||
        cached.rigidTable != record.rigidTable || cached.rigidCount != record.rigidCount) {
        return false;
    }
    for (std::uint32_t i = 0; i < record.rigidCount; ++i) {
        const auto* body = static_cast<const btRigidBody*>(record.rigidTable[i].body);
        if (!body) continue;
        if (!cached.hullsByBody.empty() && cached.hullsByBody.find(body) != cached.hullsByBody.end()) {
            return true;
        }
    }
    return cached.hullsByBody.empty();
}
}

void PrecomputeModel(const mdl::ModelRecord* record) {
    if (!record) return;
    auto built = BuildPrecomputed(*record);
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (built) g_precomputedCache[record] = std::move(built);
    else g_precomputedCache.erase(record);
}

void InvalidateModel(const mdl::ModelRecord* record) noexcept {
    if (!record) return;
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    g_precomputedCache.erase(record);
}

const std::vector<float>* FindPrecomputedHull(
    const PrecomputedModel* precomputed, const btRigidBody* body) noexcept {
    if (!precomputed || !body) return nullptr;
    const auto it = precomputed->hullsByBody.find(body);
    return it == precomputed->hullsByBody.end() ? nullptr : &it->second;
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
        const auto format = pmx ? mesh_hull::VertexFormat::Pmx : mesh_hull::VertexFormat::Pmd;
        std::shared_ptr<const PrecomputedModel> cached;
        {
            std::lock_guard<std::mutex> lock(g_cacheMutex);
            const auto it = g_precomputedCache.find(record);
            if (it != g_precomputedCache.end() && it->second &&
                MatchesRecord(*it->second, *record, vertices, format)) {
                cached = it->second;
            }
        }
        if (!cached) {
            cached = BuildPrecomputed(*record);
            if (cached) {
                std::lock_guard<std::mutex> lock(g_cacheMutex);
                g_precomputedCache[record] = cached;
            }
        }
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
        model.modelIdentity = mdl::KeyPoolIdentity(record->displayKeys);
        model.format = format;
        model.vertices = vertices;
        model.vertexCount = record->vertexCount;
        model.boneCount = record->boneCount;
        model.rigidCount = static_cast<std::uint32_t>(set.bindings.back().size());
        model.rigids = set.bindings.back().data();
        model.precomputed = std::move(cached);
        set.models.push_back(std::move(model));
    }
    return set;
}

Scope::Scope(std::vector<Model> models) noexcept
    : previous_(std::exchange(published, std::move(models))),
      previousLazyModels_(std::exchange(lazyModels, nullptr)),
      previousLazyCount_(std::exchange(lazyCount, 0)),
      previousLazyMaterialized_(std::exchange(lazyMaterialized, false)),
      previousLazyStorage_(std::exchange(lazyStorage, ModelSet{})) {}

Scope::Scope(const mdl::ModelRecord* const* models, std::size_t count) noexcept
    : previous_(std::exchange(published, {})),
      previousLazyModels_(std::exchange(lazyModels, models)),
      previousLazyCount_(std::exchange(lazyCount, count)),
      previousLazyMaterialized_(std::exchange(lazyMaterialized, false)),
      previousLazyStorage_(std::exchange(lazyStorage, ModelSet{})) {}

Scope::~Scope() {
    published = std::move(previous_);
    lazyModels = previousLazyModels_;
    lazyCount = previousLazyCount_;
    lazyMaterialized = previousLazyMaterialized_;
    lazyStorage = std::move(previousLazyStorage_);
}

const std::vector<Model>& Published() noexcept {
    if (lazyModels && !lazyMaterialized) {
        lazyStorage = Build(lazyModels, lazyCount);
        published = lazyStorage.models;
        lazyMaterialized = true;
    }
    return published;
}

}
