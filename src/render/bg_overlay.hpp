#pragma once

#include <array>
#include <cstdint>
#include <d3d9.h>

namespace mikumikustudio {
class MMDApp;

struct BackgroundVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};
static_assert(sizeof(BackgroundVertex) == 28);
using BackgroundQuad = std::array<BackgroundVertex, 6>;

BackgroundQuad MakeBackgroundQuad(MMDApp& app, bool video);
std::uint64_t AviSurfaceRevision(IDirect3DSurface9* surface) noexcept;
}
