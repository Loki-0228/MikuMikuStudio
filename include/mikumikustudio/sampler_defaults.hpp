#pragma once
#include <array>
#include <cstdint>

namespace mikumikustudio {
struct SamplerFilterDefaults {
    std::uint32_t minFilter{}, magFilter{}, mipFilter{}, maxAnisotropy{};
    bool ready = false;
};

struct SamplerDefaults {
    std::array<SamplerFilterDefaults, 16> pixel{};
    std::array<SamplerFilterDefaults, 4> vertex{};
};
}  // namespace mikumikustudio
