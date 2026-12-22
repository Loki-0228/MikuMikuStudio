#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mikumikustudio::dx12_detail {

// One allocator per readback slot. Resolve waits for that slot before reuse.
// Resetting the allocator invalidates every closed list recorded against it.
template<class Range, class Commands, std::size_t Slots>
class ShadowBoundsRecordings {
    struct Entry {
        std::uint64_t allocation = 0;
        Commands list{};
    };
    std::array<Entry, Slots> entries{};
    std::vector<Range> layout;
public:
    void Clear() {
        entries = {};
        layout.clear();
    }

    template<class Reset, class Record>
    const Commands& Get(const std::vector<Range>& ranges, unsigned slot, std::uint64_t allocation,
                        std::uint32_t vertices, Reset reset, Record record) {
        if (!allocation || slot >= Slots || ranges.empty()) throw std::runtime_error("invalid shadow bounds input");
        for (const auto& range : ranges)
            if (std::uint64_t(range.first) + range.count > vertices)
                throw std::runtime_error("invalid skinned shadow range");

        auto& entry = entries[slot];
        if (layout != ranges || (entry.list && entry.allocation != allocation)) {
            Clear();
            reset();
            layout = ranges;
        }
        if (!entry.list) {
            try {
                entry.list = record();
                entry.allocation = allocation;
            } catch (...) {
                // Discard partial allocator contents before attempting another recording.
                Clear();
                throw;
            }
        }
        return entry.list;
    }
};

// Queue fences increase monotonically. Keep pose identity with the readback
// that produced it, even when two slots complete between calls.
template<class Range, class Bone, class Bounds>
class ShadowBoundsHistory {
    struct Pose {
        std::uint64_t revision = 0;
        std::vector<Bone> bones;
        bool Matches(std::uint64_t geometry, const std::vector<Bone>& input) const {
            return geometry && revision == geometry && bones.size() == input.size() &&
                (input.empty() || std::memcmp(bones.data(), input.data(), input.size() * sizeof(Bone)) == 0);
        }
    };
    struct Pending {
        Pose pose;
        std::uint64_t fence = 0;
        bool sameLayout = false;
    };
public:
    static constexpr unsigned slotCount = 2;
    struct Result {
        const std::vector<Bounds>& objects;
        bool delayed;
    };

    void Invalidate() {
        objects.clear();
        // Invalidate the results, but the GPU still owns each busy slot.
        for (auto& slot : pending) slot.sameLayout = false;
    }

    template<class Wait, class Submit, class Decode>
    Result Resolve(const std::vector<Range>& ranges, std::uint64_t revision, const std::vector<Bone>& bones,
                   bool allowAsync, std::uint64_t completed, Wait wait, Submit submit, Decode decode) {
        if (layout != ranges) {
            layout = ranges;
            Invalidate();
        }
        if (ranges.empty()) return {objects, false};

        const auto collect = [&](std::uint64_t ready) {
            unsigned latest = slotCount;
            for (unsigned i = 0; i < slotCount; ++i) {
                const auto& slot = pending[i];
                if (slot.fence && slot.fence <= ready && slot.sameLayout &&
                    (latest == slotCount || slot.fence > pending[latest].fence)) latest = i;
            }
            if (latest != slotCount) {
                // A failed Map leaves the previous pose and bounds intact.
                decode(latest, scratch);
                objects.swap(scratch);
                std::swap(published, pending[latest].pose);
            }
            for (auto& slot : pending)
                if (slot.fence <= ready) slot.fence = 0;
        };
        collect(completed);
        const auto exact = [&] { return !objects.empty() && published.Matches(revision, bones); };
        if (exact()) return {objects, false};

        // Reuse the latest in-flight request for a resting pose. An exact
        // consumer waits for that request instead of dispatching it again.
        const auto& newest = pending[(cursor + slotCount - 1) % slotCount];
        if (newest.fence && newest.sameLayout && newest.pose.Matches(revision, bones)) {
            if (allowAsync && !objects.empty()) return {objects, true};
            wait(newest.fence);
            collect(newest.fence);
            return {objects, false};
        }

        auto& slot = pending[cursor];
        if (slot.fence) {
            wait(slot.fence);
            collect(slot.fence);
            if (exact()) return {objects, false};
        }
        // Allocate before submitting work. Publish only the signalled fence.
        slot.pose.bones = bones;
        slot.pose.revision = revision;
        slot.fence = submit(cursor);
        slot.sameLayout = true;
        cursor = (cursor + 1) % slotCount;
        if (allowAsync && !objects.empty()) return {objects, true};
        wait(slot.fence);
        collect(slot.fence);
        return {objects, false};
    }

private:
    std::array<Pending, slotCount> pending{};
    unsigned cursor = 0;
    Pose published;
    std::vector<Range> layout;
    std::vector<Bounds> objects, scratch;
};

} // namespace mikumikustudio::dx12_detail
