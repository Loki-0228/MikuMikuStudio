#pragma once

#include <cmath>
#include <cstring>

namespace mikumikustudio::camera_projection {

inline constexpr float kNear = 1.0f;
inline constexpr float kFar = 100000.0f;

// The original timeline's double constant is exactly representable as a
// float. Multiplying two floats in double and rounding once gives the same
// angle as the viewport's single-precision multiply.
constexpr float FovRadians(float degrees) noexcept {
    return degrees * 0.01745329238474369f;
}

inline bool ValidPerspective(float degrees, float aspect) noexcept {
    return degrees > 0.0f && degrees < 180.0f && FovRadians(degrees) * 0.5f > 0.0f &&
           aspect > 0.0f && std::isfinite(aspect);
}

inline bool ValidScale(float x, float y) noexcept {
    return x != 0.0f && y != 0.0f && std::isfinite(x) && std::isfinite(y);
}

// MMD uses the transpose of the parent's displayed basis. The caller has
// already resolved the pivot, including any translation due to the parent.
inline void AttachmentRotation(const float* parent, float (&out)[4][4]) noexcept {
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col)
            out[row][col] = parent ? parent[col * 4 + row] : float(row == col);
        out[row][3] = out[3][row] = 0.f;
    }
    out[3][3] = 1.f;
}

// Angles are in radians. Use the same row-vector products as the editor:
// parent basis transpose * ((Y * X) * Z), then T(-focus) * rotation.
inline bool OrbitWorldLH(const float focus[3], float yaw, float pitch, float roll,
                         const float* parent, float rotation[16], float world[16]) noexcept {
    if (!focus || !rotation || !world || rotation == world ||
        !std::isfinite(yaw) || !std::isfinite(pitch) || !std::isfinite(roll)) return false;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cx = std::cos(pitch), sx = std::sin(pitch);
    const float cz = std::cos(roll), sz = std::sin(roll);
    float orbit[3][3] = {{cy, sy * sx, -sy * cx}, {0.f, cx, sx}, {sy, -cy * sx, cy * cx}};
    for (auto& row : orbit) {
        const float x = row[0], y = row[1];
        row[0] = x * cz - y * sz;
        row[1] = x * sz + y * cz;
    }

    float attachment[4][4];
    AttachmentRotation(parent, attachment);
    float result[16]{}, shift[3];
    result[15] = 1.f;
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) {
            const auto& a = attachment[row];
            const float value = a[0] * orbit[0][col] + a[1] * orbit[1][col] + a[2] * orbit[2][col];
            if (!std::isfinite(value)) return false;
            result[4 * row + col] = value;
        }
        shift[col] = -focus[0] * result[col] - focus[1] * result[4 + col] - focus[2] * result[8 + col];
        if (!std::isfinite(shift[col])) return false;
    }
    std::memcpy(rotation, result, sizeof(result));
    std::memcpy(result + 12, shift, sizeof(shift));
    std::memcpy(world, result, sizeof(result));
    return true;
}

// Rotation is in WORLD. Looking from the eye at eye + (0, 0, 80)
// with +Y up leaves only the translation in VIEW.
inline bool FixedViewLH(const float eye[3], float out[16]) noexcept {
    if (!eye || !out || !std::isfinite(eye[0]) || !std::isfinite(eye[1]) ||
        !std::isfinite(eye[2]) || eye[2] + 80.f == eye[2]) return false;
    const float view[16] = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                            0.f, 0.f, 1.f, 0.f, -eye[0], -eye[1], -eye[2], 1.f};
    std::memcpy(out, view, sizeof(view));
    return true;
}

// Converts the unified camera parameters into a single standard modern VIEW
// matrix so that (I * viewOut) equals (OrbitWorldLH * FixedViewLH).
inline bool StandardViewLH(const float focus[3], const float eye[3], float yaw, float pitch, float roll,
                           const float* parent, float out[16]) noexcept {
    if (!focus || !eye || !out) return false;
    float basis[16], world[16], fixed[16];
    if (!OrbitWorldLH(focus, yaw, pitch, roll, parent, basis, world) || !FixedViewLH(eye, fixed))
        return false;
    float result[16]{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.f;
            for (int k = 0; k < 4; ++k) sum += world[row * 4 + k] * fixed[k * 4 + col];
            if (!std::isfinite(sum)) return false;
            result[row * 4 + col] = sum;
        }
    }
    std::memcpy(out, result, sizeof(result));
    return true;
}

// World/view-space units per 1.0 NDC unit at the camera focus plane.
// For MMD orthographic projection (x = -2/distance, y = aspect*x) this is exact
// everywhere; for perspective it is exact at |distance| from the eye.
inline bool UnitsPerNdc(float distance, float fovDegrees, float aspect, bool orthographic,
                        float& outX, float& outY) noexcept {
    if (!std::isfinite(distance) || distance == 0.f || !(aspect > 0.f) || !std::isfinite(aspect))
        return false;
    float ux = 0.f, uy = 0.f;
    if (orthographic) {
        ux = -0.5f * distance;
        uy = ux / aspect;
    } else {
        if (!ValidPerspective(fovDegrees, aspect)) return false;
        const float tanHalf = std::tan(FovRadians(fovDegrees) * 0.5f);
        uy = std::fabs(distance) * tanHalf;
        ux = uy * aspect;
    }
    if (!std::isfinite(ux) || !std::isfinite(uy)) return false;
    outX = ux;
    outY = uy;
    return true;
}

// Computes exact eye-space pan (deltaEyeX, deltaEyeY) and new camera distance
// for a two-finger pan + pinch around anchorNdc.
inline bool ApplyAnchoredPinch(float distance, float fovDegrees, float aspect, bool orthographic,
                               float anchorNdcX, float anchorNdcY,
                               float deltaNdcX, float deltaNdcY, float zoomRatio,
                               float minAbsDistance, float maxAbsDistance,
                               float& outDistance, float& outDeltaEyeX, float& outDeltaEyeY) noexcept {
    if (!std::isfinite(zoomRatio) || !(zoomRatio > 0.f) ||
        !std::isfinite(anchorNdcX) || !std::isfinite(anchorNdcY) ||
        !std::isfinite(deltaNdcX) || !std::isfinite(deltaNdcY) ||
        !(minAbsDistance > 0.f) || !(maxAbsDistance >= minAbsDistance))
        return false;
    float oldX = 0.f, oldY = 0.f;
    if (!UnitsPerNdc(distance, fovDegrees, aspect, orthographic, oldX, oldY)) return false;
    const float sign = distance < 0.f ? -1.f : 1.f;
    float absDist = std::fabs(distance) / zoomRatio;
    if (absDist < minAbsDistance) absDist = minAbsDistance;
    if (absDist > maxAbsDistance) absDist = maxAbsDistance;
    const float nextDist = sign * absDist;
    float newX = 0.f, newY = 0.f;
    if (!UnitsPerNdc(nextDist, fovDegrees, aspect, orthographic, newX, newY)) return false;
    const float dEyeX = anchorNdcX * (oldX - newX) - deltaNdcX * newX;
    const float dEyeY = anchorNdcY * (oldY - newY) - deltaNdcY * newY;
    if (!std::isfinite(nextDist) || !std::isfinite(dEyeX) || !std::isfinite(dEyeY)) return false;
    outDistance = nextDist;
    outDeltaEyeX = dEyeX;
    outDeltaEyeY = dEyeY;
    return true;
}

// Pan and zoom in normalized device coordinates, preserving clip Z and W.
inline bool ApplyObservation(float projection[16], float zoom, float x, float y) noexcept {
    if (!projection || !(zoom > 0.f) || !std::isfinite(zoom) ||
        !std::isfinite(x) || !std::isfinite(y)) return false;
    float result[16];
    std::memcpy(result, projection, sizeof(result));
    for (int i = 0; i < 16; i += 4) {
        result[i]     = projection[i]     * zoom + projection[i + 3] * x;
        result[i + 1] = projection[i + 1] * zoom + projection[i + 3] * y;
    }
    for (float v : result) if (!std::isfinite(v)) return false;
    std::memcpy(projection, result, sizeof(result));
    return true;
}

// Row-major matrices for left-handed row vectors. A failed evaluation
// leaves the caller's previous projection intact.
inline bool PerspectiveLH(float fovDegrees, float aspect, float out[16]) noexcept {
    if (!out || !ValidPerspective(fovDegrees, aspect)) return false;
    const float y = 1.0f / std::tan(FovRadians(fovDegrees) * 0.5f);
    const float x = y / aspect;
    if (!ValidScale(x, y)) return false;

    std::memset(out, 0, 16 * sizeof(float));
    out[0] = x;
    out[5] = y;
    out[10] = kFar / (kFar - kNear);
    out[11] = 1.0f;
    out[14] = -kNear * kFar / (kFar - kNear);
    return true;
}

// MMD's orthographic override uses signed camera distance and a fixed
// depth scale (x64 0x140027E96..0x140027F1F).
inline bool OrthographicLH(float distance, float aspect, float out[16]) noexcept {
    if (!out || distance == 0.0f || !std::isfinite(distance) ||
        !(aspect > 0.0f) || !std::isfinite(aspect)) return false;
    const float x = -2.0f / distance;
    const float y = aspect * x;
    if (!ValidScale(x, y)) return false;

    std::memset(out, 0, 16 * sizeof(float));
    out[0] = x;
    out[5] = y;
    out[10] = 0.0013f;
    out[15] = 1.0f;
    return true;
}

}  // namespace mikumikustudio::camera_projection
