#pragma once
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include <algorithm>

namespace mikumikustudio::mdl {
// Both importers register the actual capacity. Modern editing grows the pools
// on demand, so a parked PMD need not retain the legacy maximum of empty keys.
inline void CreateModelAnimationPools(ModelRecord& model) {
    const auto bones = (std::max)(std::size_t(4096), std::size_t(model.boneCount) * 4u);
    const auto morphs = (std::max)(std::size_t(1024), std::size_t(model.morphCount) * 4u);
    model.boneKeys = BoneKeyPoolCreate(bones);
    model.morphKeys = MorphKeyPoolCreate(morphs);
}
}
