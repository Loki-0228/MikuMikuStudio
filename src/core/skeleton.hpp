#pragma once
#include "mikumikustudio/core_scene.hpp"

namespace mikumikustudio::core {
// Inverse of the row-vector quaternion matrix used for skinning.
void RowRotation(float out[4], const float matrix[16]);

struct Local {
    Vec3 translation{};
    Quat rotation{0, 0, 0, 1};
    bool ik = true;
};

void SolveSkeleton(const Model&, std::vector<Local>&, const std::vector<Matrix>& overrides,
                   const std::vector<std::uint8_t>& mask, const std::vector<std::uint8_t>& physics,
                   std::vector<Matrix>& skin);
} // namespace mikumikustudio::core
