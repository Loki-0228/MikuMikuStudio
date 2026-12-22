#pragma once
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "viewport_preparation_worker.hpp"
#include "../model/model_index_storage.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace mikumikustudio {

struct ViewportModelIndices {
    unsigned slot;
    unsigned vertices;
    unsigned count;
    bool pmx;
    const void* source;
};

inline ViewportModelIndices ModelIndices(unsigned slot, const mdl::ModelRecord& model) {
    return {slot, model.vertexCount, model.indexCount, model.physicsMode == 2, model.indices};
}

inline bool AppendViewportModelIndices(std::vector<unsigned>& target, const ViewportModelIndices& input,
                                       unsigned base, const std::atomic<bool>* stopping = nullptr) {
    if (input.count && !input.source) throw std::runtime_error("Native missing model indices");
    if (input.vertices > (std::numeric_limits<unsigned>::max)() - base ||
        input.count > (std::numeric_limits<unsigned>::max)() - target.size())
        throw std::runtime_error("Native model index capacity exceeded");

    // PMX stores normalized 32-bit indices. The first half of each PMD
    // record is the 16-bit index; its other half belongs to the legacy layout.
    const auto* source = static_cast<const unsigned char*>(input.source);
    const auto start = target.size();
    target.resize(start + input.count);
    for (unsigned i = 0; i < input.count; ++i) {
        if (stopping && i % 4096 == 0 && stopping->load(std::memory_order_relaxed)) return false;
        const auto* record = source + sizeof(std::uint32_t) * size_t(i);
        std::uint32_t index;
        if (input.pmx) {
            std::memcpy(&index, record, sizeof(index));
        } else {
            std::uint16_t narrow;
            std::memcpy(&narrow, record, sizeof(narrow));
            index = narrow;
        }
        if (index >= input.vertices) throw std::runtime_error("Native invalid model index");
        target[start + i] = base + index;
    }
    return true;
}

class ViewportIndexPreparation {
    struct Model {
        unsigned slot, vertices;
        bool pmx;
        std::vector<std::uint32_t> records;
        std::uint64_t observation = 0;
    };
public:
    struct Topology {
        std::array<unsigned, kModelSlotCount> first{};
        std::vector<unsigned> indices;
        std::uint64_t revision = 0;

        bool Matches(const std::vector<ViewportModelIndices>& current, std::uint64_t* skippedBytes) {
            if (models.size() != current.size()) return false;
            for (size_t i = 0; i < models.size(); ++i) {
                auto& copy = models[i];
                const auto& live = current[i];
                if (copy.slot != live.slot || copy.vertices != live.vertices || copy.pmx != live.pmx ||
                    copy.records.size() != live.count) return false;
                if (!live.count) continue;
                if (!live.source) return false;
                const auto bytes = copy.records.size() * sizeof(copy.records.front());
                const auto revision = model_indices::Observe(live.source, bytes);
                if (revision && revision == copy.observation) {
                    if (skippedBytes) *skippedBytes += bytes;
                    continue;
                }
                if (std::memcmp(copy.records.data(), live.source, bytes) != 0) return false;
                // Equal contents after a write or a source replacement keep
                // the topology revision, but belong to the new observation.
                copy.observation = revision;
            }
            return true;
        }

    private:
        friend class ViewportIndexPreparation;
        std::vector<Model> models;
        std::exception_ptr failure;
        std::atomic<bool> ready{false};
    };

    explicit ViewportIndexPreparation(ViewportPreparationWorker& worker) : worker_(worker) {}

    bool Poll(const std::vector<ViewportModelIndices>& current, const Topology*& result,
              std::uint64_t* skippedBytes = nullptr) {
        result = nullptr;
        if (skippedBytes) *skippedBytes = 0;
        if (current.empty()) {
            cached_.reset();
            return true;
        }
        if (pending_) {
            if (!pending_->ready.load(std::memory_order_acquire)) return false;
            cached_ = std::move(pending_);
        }
        if (cached_ && cached_->Matches(current, skippedBytes)) {
            if (cached_->failure) std::rethrow_exception(cached_->failure);
            result = cached_.get();
            return true;
        }
        auto next = std::make_shared<Topology>();
        next->revision = ++revision_;
        next->models.reserve(current.size());
        for (const auto& live : current) {
            if (live.count && !live.source) throw std::runtime_error("Native missing model indices");
            auto& copy = next->models.emplace_back(Model{live.slot, live.vertices, live.pmx, {}});
            if (live.count)
                copy.observation = model_indices::Observe(live.source, sizeof(std::uint32_t) * size_t(live.count));
            copy.records.resize(live.count);
            if (live.count)
                std::memcpy(copy.records.data(), live.source, copy.records.size() * sizeof(copy.records.front()));
        }
        worker_.Submit([next](const std::atomic<bool>& stopping) {
            try {
                unsigned base = 0;
                for (const auto& model : next->models) {
                    next->first[model.slot] = static_cast<unsigned>(next->indices.size());
                    const ViewportModelIndices source{model.slot, model.vertices,
                        static_cast<unsigned>(model.records.size()), model.pmx, model.records.data()};
                    if (!AppendViewportModelIndices(next->indices, source, base, &stopping)) return;
                    base += model.vertices;
                }
            } catch (...) {
                next->failure = std::current_exception();
            }
            next->ready.store(true, std::memory_order_release);
        });
        pending_ = std::move(next);
        return false;
    }

private:
    ViewportPreparationWorker& worker_;
    std::shared_ptr<Topology> pending_, cached_;
    std::uint64_t revision_ = 0;
};

}  // namespace mikumikustudio
