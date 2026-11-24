#pragma once
#include "mikumikustudio/bone_scale.hpp"
#include <functional>

namespace mikumikustudio::detail {
// Hooks operate only on the temporary native records for this evaluation.
struct KinematicBakeProbe {
    std::uint32_t modelIndex;
    std::function<void(mdl::ModelRecord&)> prepare;
    std::function<void(const mdl::ModelRecord&, const bone_scale::Values&)> read;
};
}
