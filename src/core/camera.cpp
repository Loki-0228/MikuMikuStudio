#include "mikumikustudio/core_camera.hpp"
#include "mikumikustudio/camera_projection.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "vmd_bytes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::core {
namespace {

// CP932 camera/light marker including the terminating NUL, as in vmd_load.cpp.
constexpr char cameraName[] = "\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6\x96\xbe";

template<class T>
T Value(const std::uint8_t* bytes) noexcept {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool Valid(const CameraPose& pose) noexcept {
    Matrix projection;
    return std::isfinite(pose.focus[0]) && std::isfinite(pose.focus[1]) &&
           std::isfinite(pose.focus[2]) && std::isfinite(pose.distance) &&
           std::isfinite(pose.yaw) && std::isfinite(pose.pitch) && std::isfinite(pose.roll) &&
           camera_projection::ValidPerspective(pose.fov, 1.f) &&
           (!pose.orthographic || camera_projection::OrthographicLH(pose.distance, 1.f, projection.data()));
}

// Match the x64 CameraEase in timeline_advance.cpp. The bone evaluator uses
// a rounded 3/127 scale, which can change the result of the 12-step inverse.
float CameraEase(const std::array<std::uint8_t, 4>& curve, float time) noexcept {
    if (curve[0] == curve[1] && curve[2] == curve[3]) return time;
    const float x1 = curve[0] / 127.f, x2 = curve[2] / 127.f;
    float u = .5f, half = .25f;
    for (unsigned i = 0; i < 12; ++i) {
        const float v = 1.f - u, v3 = v * 3.f;
        const float x = (v3 * v * u) * x1 + (v3 * u * u) * x2 + u * u * u;
        if (x == time) break;
        u = x >= time ? u - half : u + half;
        half *= .5f;
    }
    const float v = 1.f - u, v3 = v * 3.f;
    return (v3 * v * u) * curve[1] / 127.f + (v3 * u * u) * curve[3] / 127.f + u * u * u;
}

float Mix(double a, double b, float fraction) noexcept {
    return static_cast<float>(a + (b - a) * fraction);
}
} // namespace

bool DecodeCameraVmd(const Bytes& bytes, CameraTrack& track, std::string& error) try {
    vmd_read::ByteInput input;
    if (!input.LoadBytes(bytes)) {
        error = "Invalid or truncated camera VMD";
        return false;
    }
    const bool legacy = input.version == 1;
    if (!legacy && std::memcmp(input.Data(30), cameraName, sizeof(cameraName)) != 0) {
        error = "Expected a camera and light VMD";
        return false;
    }
    if (!input.cameraCount || input.maximumFrame > std::uint32_t(frame_limits::maximum)) {
        error = input.cameraCount ? "VMD frame exceeds the editor limit" : "VMD has no camera keys";
        return false;
    }

    using Key = CameraTrack::Key;
    std::vector<Key> keys;
    keys.reserve(input.cameraCount);
    const std::size_t stride = legacy ? 36 : 61;
    for (std::size_t i = 0; i < input.cameraCount; ++i) {
        const auto* row = input.Data(input.cameraOffset + 4 + i * stride);
        auto& key = keys.emplace_back();
        key.frame = Value<std::uint32_t>(row);
        auto& p = key.pose;
        p.distance = Value<float>(row + 4);
        std::memcpy(p.focus.data(), row + 8, 3 * sizeof(float));
        p.pitch = Value<float>(row + 20);
        p.yaw = Value<float>(row + 24);
        p.roll = Value<float>(row + 28);
        p.fov = legacy ? 45.f : static_cast<float>(Value<std::uint32_t>(row + 56));
        p.orthographic = !legacy && row[60] != 0;
        if (!Valid(p)) {
            error = "Invalid VMD camera pose at frame " + std::to_string(key.frame);
            return false;
        }
        for (std::size_t channel = 0; channel < key.curves.size(); ++channel) {
            // VMD stores X1, X2, Y1, Y2. VMD 1 shares one curve across all six lanes.
            const auto* c = row + 32 + (legacy ? 0 : channel * 4);
            key.curves[channel] = {c[0], c[2], c[1], c[3]};
        }
    }

    const auto before = [](const Key& a, const Key& b) { return a.frame < b.frame; };
    if (!std::is_sorted(keys.begin(), keys.end(), before))
        std::stable_sort(keys.begin(), keys.end(), before);
    std::size_t used = 0;
    for (const auto& key : keys) {
        if (used && keys[used - 1].frame == key.frame) --used;
        keys[used++] = key;
    }
    keys.resize(used);
    // Like curve_motion, tolerate unused bytes on the first key or replaced
    // duplicates. Only the incoming controls of effective intervals are read.
    for (std::size_t i = 1; i < keys.size(); ++i) {
        for (const auto& curve : keys[i].curves) {
            for (auto value : curve) {
                if (value > 127) {
                    error = "Invalid VMD camera curve at frame " + std::to_string(keys[i].frame);
                    return false;
                }
            }
        }
    }
    track.keys_ = std::move(keys);
    error.clear();
    return true;
} catch (const std::bad_alloc&) {
    error = "Out of memory decoding camera VMD";
    return false;
} catch (const std::length_error&) {
    error = "Camera VMD is too large";
    return false;
}

bool EvaluateCamera(const CameraTrack& track, double frame, CameraPose& pose, std::string& error) {
    if (track.empty() || !std::isfinite(frame) ||
        frame < frame_limits::minimum || frame > frame_limits::maximum) {
        error = track.empty() ? "Empty camera track" : "Invalid camera frame";
        return false;
    }
    const auto& keys = track.keys_;
    const auto next = std::upper_bound(keys.begin(), keys.end(), frame,
        [](double f, const auto& key) { return f < key.frame; });
    const auto& a = next == keys.begin() ? keys.front() : next[-1];
    auto result = a.pose;
    if (next != keys.end() && frame > a.frame && next->frame - a.frame > 1) {
        const float t = static_cast<float>((frame - a.frame) / (next->frame - a.frame));
        const auto ease = [&](unsigned channel) { return CameraEase(next->curves[channel], t); };
        const auto& b = next->pose;
        for (unsigned axis = 0; axis < 3; ++axis)
            result.focus[axis] = Mix(a.pose.focus[axis], b.focus[axis], ease(axis));
        // MMD interpolates authored Euler components directly, including
        // multi-turn moves. Projection mode steps at the destination key.
        const float rotation = ease(3);
        result.yaw = Mix(a.pose.yaw, b.yaw, rotation);
        result.pitch = Mix(a.pose.pitch, b.pitch, rotation);
        result.roll = Mix(a.pose.roll, b.roll, rotation);
        result.distance = Mix(a.pose.distance, b.distance, ease(4));
        result.fov = Mix(a.pose.fov, b.fov, ease(5));
        if (!Valid(result)) {
            error = "Invalid interpolated camera pose";
            return false;
        }
    }
    pose = result;
    error.clear();
    return true;
}

} // namespace mikumikustudio::core
