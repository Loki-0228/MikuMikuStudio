#pragma once

#include "mikumikustudio/core_scene.hpp"
#include <cstddef>

namespace mikumikustudio::core {

// MMD left-handed coordinates. Pass yaw (Y), pitch (X), roll (Z) in radians
// directly to OrbitWorldLH. The eye Z is the signed VMD distance (usually
// negative), so subtract distance from view[14] and pass it unchanged to
// OrthographicLH. PerspectiveLH takes the vertical field of view in degrees.
struct CameraPose {
    Vec3 focus{0.f, 10.f, 0.f};
    float distance = -45.f, yaw = 0.f, pitch = 0.f, roll = 0.f, fov = 30.f;
    bool orthographic = false;
};

class CameraTrack {
public:
    bool empty() const noexcept { return keys_.empty(); }
    std::size_t size() const noexcept { return keys_.size(); }

private:
    struct Key {
        std::uint32_t frame;
        CameraPose pose;
        std::array<std::array<std::uint8_t, 4>, 6> curves;
    };
    std::vector<Key> keys_;
    friend bool DecodeCameraVmd(const Bytes&, CameraTrack&, std::string&);
    friend bool EvaluateCamera(const CameraTrack&, double, CameraPose&, std::string&);
};

// Read the standard camera section. For duplicate frames the last record wins.
// Both operations preserve the output object on failure.
bool DecodeCameraVmd(const Bytes& bytes, CameraTrack& track, std::string& error);

// Time in VMD frames (30 per second), including subframes. Clamp outside the
// track and hold adjacent keys as camera cuts. No mutable playback cursor.
bool EvaluateCamera(const CameraTrack& track, double frame, CameraPose& pose, std::string& error);

} // namespace mikumikustudio::core
