#pragma once

#include "mikumikustudio/draw_scene.hpp"
#include <cstdio>

namespace mikumikustudio::core {

// Writes and flushes one top-down, linear premultiplied RGBA + device Z
// image. The caller owns the binary stream and publishes it after close.
void WriteExr(std::FILE* out, const Image& image);

} // namespace mikumikustudio::core
