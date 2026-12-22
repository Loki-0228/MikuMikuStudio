#pragma once

#include "mikumikustudio/core_camera.hpp"

namespace mikumikustudio::core {

struct DrawVertex {
    // normal.w selects both faces (0), PMX front faces (+1) or the
    // back-facing outline shell (-1). All three vertices agree.
    std::array<float, 4> position, normal, color;
};
static_assert(sizeof(DrawVertex) == 48);

// Top row first. Linear premultiplied RGBA8 and opaque device depth.
struct Image {
    std::uint32_t width, height;
    std::vector<std::uint8_t> rgba;
    std::vector<float> depth;
};

} // namespace mikumikustudio::core
