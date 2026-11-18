#pragma once
#include "native_key_move_source.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "scene_object_history.hpp"

namespace mikumikustudio::plugins::key_move_source {
template<class Record, class Prepared, class Topology>
class Guard final : public KeyMoveSource {
public:
    std::shared_ptr<Record> record;
    std::unique_ptr<Prepared> candidate;
    Topology topology;
    mutable resource_budget::Collector owners;
    explicit Guard(Topology t) : topology(std::move(t)) {}
    bool IsCurrent() const noexcept override {
        if (!topology.IsCurrent() || !candidate || !candidate->IsCurrent() || !owners.Result().Complete()) return false;
        bool covered = true;
        struct Context { resource_budget::Collector& ledger; bool& covered; } context{owners, covered};
        Visit(&context, [](void* raw, const std::shared_ptr<RetainedSceneObject>& owner) {
            auto& c = *static_cast<Context*>(raw);
            if (c.covered) c.covered = owner && owner->CoversBookkeeping(c.ledger);
        });
        return covered;
    }
    void Visit(void* context, void (*visit)(void*, const std::shared_ptr<RetainedSceneObject>&)) const {
        topology.Visit(*record, context, visit);
        if (candidate) topology.Visit(*candidate, context, visit);
    }
    MmsResult Prepare(std::uint64_t& remainingBytes) {
        const auto fixed = resource_budget::Collector::Sum(sizeof(*this), record->RetainedBytes());
        auto available = remainingBytes;
        if (fixed > available) return MMS_E_MEMORY;
        available -= fixed;
        std::uint64_t ownerBytes = 0;
        const auto measure = [&]() -> MmsResult {
            MmsResult result = MMS_OK;
            struct Context { resource_budget::Collector& ledger; MmsResult& result; } context{owners, result};
            Visit(&context, [](void* raw, const std::shared_ptr<RetainedSceneObject>& owner) {
                auto& c = *static_cast<Context*>(raw);
                if (!c.result) c.result = owner ? owner->MeasureBookkeeping(c.ledger) : MMS_E_STALE;
            });
            if (result) return result;
            if (!owners.Result().Complete()) return MMS_E_NOT_READY;
            const auto total = resource_budget::Collector::Sum(owners.StorageBytes(), owners.Result().totalBytes);
            if (total < ownerBytes || total - ownerBytes > available) return MMS_E_MEMORY;
            available -= total - ownerBytes; ownerBytes = total; return MMS_OK;
        };
        if (auto r = measure()) return r;
        if (auto r = record->PrepareSignedBudgeted(true, available, candidate)) return r;
        if (auto r = measure()) return r;
        if (!IsCurrent()) return MMS_E_STALE;
        remainingBytes = available; return MMS_OK;
    }
};
}
#endif
