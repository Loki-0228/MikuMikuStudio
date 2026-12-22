#pragma once

#include "mikumikustudio/view_options.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace mikumikustudio::dx12_detail {

struct AlphaRange {
    unsigned draw, object, first, count;
    bool operator==(const AlphaRange& other) const noexcept {
        return draw == other.draw && object == other.object && first == other.first && count == other.count;
    }
};

struct AlphaRun {
    unsigned draw, first, count;
    bool operator==(const AlphaRun& other) const noexcept {
        return draw == other.draw && first == other.first && count == other.count;
    }
};

// The GPU already sorted each material far to near. Only the depths are
// packed together. Run offsets and counts remain in index-buffer units.
inline std::vector<AlphaRun> MergeAlphaRanges(const std::vector<AlphaRange>& ranges, const float* depths,
                                             TransparentSortPrecision precision, bool crossObjects) {
    const unsigned buckets = precision == TransparentSortPrecision::Low ? 16 :
        precision == TransparentSortPrecision::Standard ? 64 :
        precision == TransparentSortPrecision::High ? 256 : 0;
    struct Cursor {
        const AlphaRange* range;
        const float* depths;
        unsigned face;
        double key;
    };
    const auto later = [](const Cursor& a, const Cursor& b) {
        return a.key == b.key ? a.range->draw > b.range->draw : a.key < b.key;
    };
    std::vector<AlphaRun> runs;
    std::vector<Cursor> heap;
    runs.reserve(ranges.size());
    heap.reserve(ranges.size());
    std::size_t packed = 0;
    for (std::size_t begin = 0; begin < ranges.size();) {
        std::size_t end = begin;
        const auto base = packed;
        bool merge = depths && precision != TransparentSortPrecision::Off;
        do {
            if (ranges[end].count % 3) merge = false;
            packed += ranges[end++].count / 3;
        } while (end < ranges.size() && (crossObjects || ranges[end].object == ranges[begin].object));

        // Match the native depth buckets within each object (or the whole scene).
        double nearest = 0, farthest = 0;
        if (merge && end - begin > 1 && packed > base) {
            nearest = farthest = depths[base];
            for (auto i = base; i < packed; ++i) {
                const double z = depths[i];
                if (!std::isfinite(z)) { merge = false; break; }
                nearest = std::min(nearest, z);
                farthest = std::max(farthest, z);
            }
        }
        if (!merge || nearest == farthest) {
            for (; begin < end; ++begin) {
                const auto& r = ranges[begin];
                if (r.count) runs.push_back({r.draw, r.first, r.count});
            }
            continue;
        }
        const double scale = buckets / (farthest - nearest);
        const auto key = [&](double z) {
            if (!buckets) return z;
            return std::min(double(buckets - 1), std::floor((z - nearest) * scale));
        };
        const float* next = depths + base;
        for (; begin < end; ++begin) {
            const auto& r = ranges[begin];
            if (!r.count) continue;
            heap.push_back({&r, next, 0, key(*next)});
            next += r.count / 3;
        }
        std::make_heap(heap.begin(), heap.end(), later);
        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), later);
            auto current = heap.back();
            heap.pop_back();
            const auto& r = *current.range;
            const unsigned first = current.face;
            // Consume an entire run before touching the heap again.
            if (heap.empty()) current.face = r.count / 3;
            else while (++current.face < r.count / 3) {
                current.key = key(current.depths[current.face]);
                if (later(current, heap.front())) break;
            }
            runs.push_back({r.draw, r.first + 3 * first, 3 * (current.face - first)});
            if (current.face < r.count / 3) {
                heap.push_back(current);
                std::push_heap(heap.begin(), heap.end(), later);
            }
        }
    }
    return runs;
}

} // namespace mikumikustudio::dx12_detail
