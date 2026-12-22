#pragma once

#include "mikumikustudio/core_scene.hpp"

namespace mikumikustudio::core {

// Standard VMD 2 bone keys only, with original frame numbers and physics
// switches. All other section counts are zero. On failure output is unchanged.
bool EncodeBoneVmd(const std::u32string& modelName, const Motion& motion,
                   Bytes& output, std::string& error);

} // namespace mikumikustudio::core
