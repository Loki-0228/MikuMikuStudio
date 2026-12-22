#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace mikumikustudio::negative_frames {
// Each forbidden offset would land a selected key on the fixed root.
// Offsets are strictly increasing and exclude zero. For a consecutive run
// offsets[i] - i stays constant, so one binary search finds its near edge.
inline int SkipFixedRoot(const std::vector<int>& offsets, int requested) noexcept {
    const auto at = std::lower_bound(offsets.begin(), offsets.end(), requested);
    if (at == offsets.end() || *at != requested) return requested;
    const auto index = std::size_t(at - offsets.begin());
    const auto run = [&](std::size_t i) { return std::int64_t(offsets[i]) - std::int64_t(i); };
    const auto value = run(index);
    auto first = requested > 0 ? std::size_t(0) : index;
    auto last = requested > 0 ? index : offsets.size();
    while (first < last) {
        const auto mid = first + (last - first) / 2;
        if (requested > 0 ? run(mid) < value : run(mid) <= value) first = mid + 1;
        else last = mid;
    }
    return requested > 0 ? offsets[first] - 1 : offsets[first - 1] + 1;
}
}
