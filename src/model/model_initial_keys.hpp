#pragma once
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include <algorithm>

namespace mikumikustudio::mdl {
// Both importers register the actual capacity. Modern editing grows the pools
// on demand, so a parked PMD need not retain the legacy maximum of empty keys.
inline void CreateModelAnimationPools(ModelRecord& model) {
#if MMD_ORIGINAL_PROFILE
    const auto bones = (std::max)(kBoneKeyCapacity, std::size_t(model.boneCount));
    const auto morphs = (std::max)(kMorphKeyCapacity, std::size_t(model.morphCount));
#else
    const auto bones = (std::max)(std::size_t(4096), std::size_t(model.boneCount) * 4u);
    const auto morphs = (std::max)(std::size_t(1024), std::size_t(model.morphCount) * 4u);
#endif
    model.boneKeys = BoneKeyPoolCreate(bones);
    model.morphKeys = MorphKeyPoolCreate(morphs);
}
}
