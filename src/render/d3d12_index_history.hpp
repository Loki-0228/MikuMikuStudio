#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mikumikustudio::dx12_detail {

// Each upload and device buffer holds its own copy. A zero revision means
// that allocation is new or its authored order was overwritten by sorting.
struct IndexBufferContent {
    std::uint64_t stream = 0, models = 0;

    std::size_t FirstChanged(const IndexBufferContent& current, std::size_t modelCount,
                             std::size_t count) const noexcept {
        if (stream && stream == current.stream) return count;
        return models && models == current.models ? modelCount : 0;
    }
};

// The worker checks the actual model records, order and vertex bases before
// issuing a nonzero revision. Keep that prefix in the renderer's packed vector.
// Appended accessories (or the entire synchronous stream) have no such token.
class ViewportIndexHistory {
public:
    void Begin(std::vector<unsigned>& packed, const std::vector<unsigned>* prepared, std::uint64_t revision) {
        if (!prepared) revision = 0;
        const auto count = revision ? prepared->size() : 0;
        // A failed Gather may leave a new packed prefix without a Finish.
        // Keep it dirty until a complete stream receives a new revision.
        prefixChanged_ = prefixChanged_ || revision != modelRevision_ || count != preparedCount_;
        if (!prepared) packed.clear();
        else if (!revision || prefixChanged_) packed = *prepared;
        else packed.resize(count);
        modelRevision_ = revision;
        preparedCount_ = count;
    }

    // AA, plugin history and all GPU frame slots share one content revision.
    std::uint64_t Finish(const std::vector<unsigned>& packed, std::size_t modelCount) {
        const auto first = packed.begin() + preparedCount_;
        const bool changed = !std::equal(first, packed.end(), tail_.begin(), tail_.end());
        // Without a worker token tail_ holds the entire previous stream.
        // Compare its model prefix only when something actually changed.
        // Switching sources (including a failed Gather) sets prefixChanged_.
        const bool modelsChanged = prefixChanged_ || modelCount != modelCount_ ||
            (!modelRevision_ && changed && !std::equal(packed.begin(), packed.begin() + modelCount, tail_.begin()));
        if (changed) tail_.assign(first, packed.end());
        if (!revision_ || prefixChanged_ || changed) ++revision_;
        if (!modelContent_ || modelsChanged) ++modelContent_;
        modelCount_ = modelCount;
        prefixChanged_ = false;
        return revision_;
    }

    std::size_t ModelIndexCount() const noexcept { return modelCount_; }
    std::uint64_t ModelIndexRevision() const noexcept { return modelContent_; }

private:
    std::vector<unsigned> tail_;
    std::size_t preparedCount_ = 0, modelCount_ = 0;
    std::uint64_t modelRevision_ = 0, modelContent_ = 0, revision_ = 0;
    bool prefixChanged_ = false;
};

}  // namespace mikumikustudio::dx12_detail
