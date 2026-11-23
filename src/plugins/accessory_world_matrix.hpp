#pragma once

#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace mikumikustudio::plugins {
namespace accessory_world_detail {
using Matrix = std::array<float, 16>;

inline Matrix Multiply(const Matrix& left, const float* right) noexcept {
    Matrix product{};
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned column = 0; column < 4; ++column)
            for (unsigned axis = 0; axis < 4; ++axis)
                product[row * 4 + column] += left[row * 4 + axis] * right[axis * 4 + column];
    return product;
}
} // namespace accessory_world_detail

inline MmsResult BuildAccessoryWorldMatrix(const MmsAccessoryMotionPoseV1& pose,
    const float* rigid, const float* restPosition, float* world) noexcept {
    if (!world || (rigid == nullptr) != (restPosition == nullptr)) return MMS_E_ARGUMENT;

    const float scale = pose.scale * 10.0f;
    if (!std::isfinite(scale)) return MMS_E_FAILED;
    for (unsigned axis = 0; axis < 3; ++axis)
        if (!std::isfinite(pose.rotation[axis]) || !std::isfinite(pose.position[axis]))
            return MMS_E_FAILED;

    const float sx = std::sin(pose.rotation[0]), cx = std::cos(pose.rotation[0]);
    const float sy = std::sin(pose.rotation[1]), cy = std::cos(pose.rotation[1]);
    const float sz = std::sin(pose.rotation[2]), cz = std::cos(pose.rotation[2]);
    using accessory_world_detail::Matrix;
    using accessory_world_detail::Multiply;

    // Render placement uses row vectors: S * Rz * Rx * Ry * T(local).
    const Matrix scaleRoll{scale * cz, scale * sz, 0, 0,
        -scale * sz, scale * cz, 0, 0,
        0, 0, scale, 0,
        0, 0, 0, 1};
    const Matrix pitch{1, 0, 0, 0,
        0, cx, sx, 0,
        0, -sx, cx, 0,
        0, 0, 0, 1};
    const Matrix yaw{cy, 0, -sy, 0,
        0, 1, 0, 0,
        sy, 0, cy, 0,
        0, 0, 0, 1};

    auto result = Multiply(Multiply(scaleRoll, pitch.data()), yaw.data());
    std::copy_n(pose.position, 3, result.begin() + 12);
    if (rigid) {
        // The bone deformation acts on bind coordinates. Insert its rest
        // pivot before applying the frozen rigid matrix.
        for (unsigned axis = 0; axis < 3; ++axis)
            result[12 + axis] += restPosition[axis];
        result = Multiply(result, rigid);
    }
    for (float component : result)
        if (!std::isfinite(component)) return MMS_E_FAILED;
    std::copy(result.begin(), result.end(), world);
    return MMS_OK;
}
} // namespace mikumikustudio::plugins
