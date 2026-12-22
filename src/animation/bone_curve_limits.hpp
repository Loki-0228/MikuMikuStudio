#pragma once
#include <cmath>

namespace mikumikustudio::bone_curve {
inline bool ValidComponent(double value) noexcept {
    return std::abs(value) <= 1e12;
}
inline bool ValidScale(double value) noexcept {
    return value >= 0.001 && value <= 1000;
}
// Use the writer's multiplication order at a scale boundary. The displayed
// point is rounded independently and is not proof that its hull is valid.
inline bool ValidHandle(unsigned axis, double end, double slope, double weight, double span, bool outgoing) noexcept {
    const double delta = slope * weight * span;
    return ValidComponent(slope) && (axis < 6 || ValidScale(outgoing ? end + delta : end - delta));
}
}
