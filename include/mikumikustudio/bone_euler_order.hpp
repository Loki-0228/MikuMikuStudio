#pragma once

#include "mikumikustudio/d3dx_dyn.hpp"
#include <array>

namespace mikumikustudio {
class MMDApp;
namespace pmm_extension { struct Document; }
namespace bone_euler {

enum class Order : unsigned char { ZXY, ZYX, XYZ, XZY, YXZ, YZX };
inline constexpr Order kDefault = Order::ZXY;
inline constexpr std::array<std::array<int, 3>, 6> kAxes{{
    {{2, 0, 1}}, {{2, 1, 0}}, {{0, 1, 2}}, {{0, 2, 1}}, {{1, 0, 2}}, {{1, 2, 0}}
}};

Order Get(const unsigned char* model, int bone) noexcept;
bool Set(const unsigned char* model, int bone, Order order) noexcept;
void Forget(const unsigned char* model) noexcept;
void Reset() noexcept;
void Capture(const MMDApp&, pmm_extension::Document&);
void Load(const MMDApp&, const pmm_extension::Document&);

// MMS displays X with the native sign and negates Y and Z.
std::array<float, 3> Degrees(const d3dx::D3DXMATRIXF& matrix, Order order) noexcept;
bool Compose(Order order, const std::array<float, 3>& degrees, float* out) noexcept;

} // namespace bone_euler
} // namespace mikumikustudio
