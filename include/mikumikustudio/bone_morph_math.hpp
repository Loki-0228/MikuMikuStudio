#pragma once
#include <cmath>

namespace mikumikustudio::bone_morph_math {
inline void QuatMul(float out[4], const float a[4], const float b[4]) {
    float result[4];
    result[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    result[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    result[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    result[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    out[0] = result[0];
    out[1] = result[1];
    out[2] = result[2];
    out[3] = result[3];
}

inline void Accumulate(float* rotation, float* translation, const float* offsetRotation,
                       const float* offsetTranslation, float weight) {
    // The legacy axis-angle quirk in ModelApplyMorphs subtracts this literal from
    // the angle after a negative quaternion W was passed through acos.
    constexpr double kLegacyPi = 3.140000104904175;
    // Native comparison uses this double literal, not a float narrowing.
    constexpr double kAxisLengthEpsilon = 0.00000011920929;
    float x = offsetRotation[0];
    float y = offsetRotation[1];
    float z = offsetRotation[2];
    float qw = offsetRotation[3];
    if (qw > 1.0f)
        qw = 1.0f;
    else if (qw < -1.0f)
        qw = -1.0f;
    double angle = std::acos(static_cast<double>(qw));
    if (qw < 0.0f) angle -= kLegacyPi;
    const double length =
        std::sqrt(static_cast<double>(x * x + y * y + z * z));
    float q[4];
    if (angle == 0.0 || length < kAxisLengthEpsilon) {
        q[0] = 0.0f;
        q[1] = 0.0f;
        q[2] = 0.0f;
        q[3] = 1.0f;
    } else {
        const double scaled = angle * weight;
        const double scale = std::sin(scaled) / length;
        q[0] = static_cast<float>(scale * x);
        q[1] = static_cast<float>(scale * y);
        q[2] = static_cast<float>(scale * z);
        q[3] = static_cast<float>(std::cos(scaled));
    }
    QuatMul(rotation, rotation, q);
    translation[0] += offsetTranslation[0] * weight;
    translation[1] += offsetTranslation[1] * weight;
    translation[2] += offsetTranslation[2] * weight;
}
} // namespace mikumikustudio::bone_morph_math
