#pragma once
#include <cmath>
#include <cstdint>

namespace mikumikustudio::pmx21 {
struct MorphLinks {
    std::uint8_t type;
    int count;
};

// Traverse once in model order. A group may drive a flip, and a flip replaces
// its target's weight before the ordinary one-level group accumulation.
template<class Describe, class EntryAt>
void ResolveFlipWeights(float* weights, int count, Describe describe, EntryAt entryAt) {
    const auto flip = [&](int morph, int entries, float weight) {
        if (entries <= 0 || !std::isfinite(weight) || weight <= 0) return;
        const int selected = weight >= 1 ? entries - 1 :
            static_cast<int>((double(entries) + 1) * weight) - 1;
        if (selected < 0 || selected >= entries) return;
        const auto entry = entryAt(morph, selected);
        if (entry.morphIndex >= 0 && entry.morphIndex < count)
            weights[entry.morphIndex] = entry.weight;
    };
    for (int i = 0; i < count; ++i) {
        const auto morph = describe(i);
        const float weight = weights[i];
        if (morph.type == 9) flip(i, morph.count, weight);
        if (morph.type != 0) continue;
        for (int j = 0; j < morph.count; ++j) {
            const auto entry = entryAt(i, j);
            if (entry.morphIndex < 0 || entry.morphIndex >= count) continue;
            const auto target = describe(entry.morphIndex);
            if (target.type == 9) flip(entry.morphIndex, target.count, weight * entry.weight);
        }
    }
}
} // namespace mikumikustudio::pmx21
