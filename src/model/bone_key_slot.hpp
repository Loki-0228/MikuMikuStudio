#pragma once

#include "mikumikustudio/bone_key_pool.hpp"

namespace mikumikustudio::kfa {

// Morph and display registration share this hint with bones. Frame-zero
// bone heads are always occupied. The exact end is a valid growth cursor.
inline int AllocateBoneKeySlot(unsigned char* raw, mdl::BoneKey*& keys, std::size_t& capacity) {
    auto& model = *mdl::Mdl(raw);
    if (!keys || model.boneCount > capacity) return -1;
    auto& slot = model.searchCursor;
    const int first = static_cast<int>(model.boneCount);
    if (slot < first || static_cast<std::size_t>(slot) > capacity) slot = first;
    for (;;) {
        while (static_cast<std::size_t>(slot) < capacity && keys[slot].frame) ++slot;
        if (static_cast<std::size_t>(slot) < capacity) return slot;
        if (!mdl::BoneKeyPoolEnsure(model, std::uint64_t(capacity) + 1)) return -1;
        // Growth can move the pool. Callers retain only slot numbers.
        keys = model.boneKeys;
        capacity = mdl::BoneKeyCapacity(model);
    }
}

}  // namespace mikumikustudio::kfa
