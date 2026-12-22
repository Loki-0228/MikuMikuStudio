#include "mikumikustudio/core_camera.hpp"
#include "mikumikustudio/camera_projection.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace mikumikustudio;
using namespace mikumikustudio::core;

void Check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

void Near(float actual, float expected) {
    Check(std::abs(actual - expected) < 1e-5f,
          "Expected " + std::to_string(expected) + ", got " + std::to_string(actual));
}

void CheckPose(const CameraPose& actual, const CameraPose& expected) {
    for (unsigned axis = 0; axis < 3; ++axis) Near(actual.focus[axis], expected.focus[axis]);
    Near(actual.distance, expected.distance);
    Near(actual.yaw, expected.yaw);
    Near(actual.pitch, expected.pitch);
    Near(actual.roll, expected.roll);
    Near(actual.fov, expected.fov);
    Check(actual.orthographic == expected.orthographic, "Wrong projection mode");
}

using Curve = std::array<std::uint8_t, 4>; // raw VMD X1, X2, Y1, Y2
constexpr Curve linear{20, 107, 20, 107}, slow{0, 127, 0, 0}, fast{0, 127, 127, 127};
constexpr float pi = 3.14159265358979323846f;
constexpr CameraPose first{{0, 0, 0}, -16, 0, 0, 0, 20, false};
constexpr CameraPose last{{8, 16, 24}, -64, 4 * pi, -1, 2, 100, true};

struct File {
    Bytes bytes;
    bool legacy;

    explicit File(bool old = false) : bytes(old ? 52 : 62), legacy(old) {
        std::memcpy(bytes.data(), legacy ? "Vocaloid Motion Data file" : "Vocaloid Motion Data 0002", 25);
        std::memcpy(bytes.data() + 30, "\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6\x96\xbe", old ? 10 : 12);
    }

    template<class T>
    void Put(T value) {
        static_assert(sizeof(value) == 4);
        const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
        bytes.insert(bytes.end(), p, p + 4);
    }

    void Add(std::uint32_t frame, const CameraPose& p,
             std::array<Curve, 6> curves = {linear, linear, linear, linear, linear, linear}) {
        ++bytes[legacy ? 48 : 58];
        Put(frame);
        Put(p.distance);
        for (float v : p.focus) Put(v);
        Put(p.pitch);
        Put(p.yaw);
        Put(p.roll);
        for (const auto& curve : curves) {
            bytes.insert(bytes.end(), curve.begin(), curve.end());
            if (legacy) return;
        }
        Put(static_cast<std::uint32_t>(p.fov));
        bytes.push_back(p.orthographic);
    }
};

CameraTrack Decode(const File& file) {
    CameraTrack track;
    std::string error = "stale";
    Check(DecodeCameraVmd(file.bytes, track, error), error);
    Check(!track.empty() && error.empty(), "Decode state");
    return track;
}

CameraPose Sample(const CameraTrack& track, double frame) {
    CameraPose result;
    std::string error = "stale";
    Check(EvaluateCamera(track, frame, result, error), error);
    Check(error.empty(), "Stale evaluation error");
    return result;
}

void TestSampling() {
    File file;
    file.Add(12, first);
    file.Add(2, first);
    const CameraPose cut{{2, 3, 4}, -5, pi / 2, 0, 0, 70, false};
    file.Add(13, cut);
    file.Add(12, last, {slow, fast, linear, Curve{127, 0, 0, 0}, fast, slow});
    file.Put(1u); // one complete light record after the camera
    file.bytes.resize(file.bytes.size() + 28);
    const auto track = Decode(file);
    Check(track.size() == 3, "Duplicate key");
    CheckPose(Sample(track, -3), first);
    CheckPose(Sample(track, 2), first);
    CheckPose(Sample(track, 12), last);
    CheckPose(Sample(track, 12.999), last);
    CheckPose(Sample(track, 13), cut);
    CheckPose(Sample(track, 99), cut);

    // t=.5 gives u=.5 on both X curves, hence Y=.125 or .875.
    CheckPose(Sample(track, 7), {{1, 14, 12}, -58, pi / 2, -.125f, .25f, 30, false});
    // t=.15625 gives u=.25 on the 0,127 curve, with Y=.015625 or .578125.
    const auto fraction = Sample(track, 3.5625);
    Near(fraction.focus[0], .125f);
    Near(fraction.focus[1], 9.25f);
    Near(fraction.focus[2], 3.75f);
    Near(fraction.fov, 21.25f);
    CheckPose(Sample(track, 12), last);

    const auto p = Sample(track, 13);
    Matrix rotation{}, view{}, projection{};
    Check(camera_projection::OrbitWorldLH(p.focus.data(), p.yaw, p.pitch, p.roll,
                                          nullptr, rotation.data(), view.data()), "Orbit");
    view[14] -= p.distance;
    Near(rotation[2], -1);
    Near(rotation[8], 1);
    Near(view[12], -4);
    Near(view[13], -3);
    Near(view[14], 7);
    Check(camera_projection::OrthographicLH(Sample(track, 12).distance, 2, projection.data()),
          "Orthographic projection");
    Near(projection[0], 1.f / 32);
    Near(projection[5], 1.f / 16);
}

void TestLegacy() {
    File file(true);
    file.Add(0, first);
    file.Add(10, last, {slow});
    const auto track = Decode(file);
    CheckPose(Sample(track, 5), {{1, 2, 3}, -22, pi / 2, -.125f, .25f, 45, false});
}

void TestFailures() {
    File file;
    file.Add(0, first);
    file.Add(10, last);
    auto track = Decode(file);
    std::string error;
    const auto reject = [&](const Bytes& bytes) {
        error.clear();
        Check(!DecodeCameraVmd(bytes, track, error) && !error.empty(), "Accepted invalid camera VMD");
        Check(track.size() == 2, "Failed decode replaced track");
        CheckPose(Sample(track, 10), last);
    };
    reject(File{}.bytes);
    for (std::size_t n = 0; n < file.bytes.size(); ++n)
        reject(Bytes(file.bytes.begin(), file.bytes.begin() + n));
    for (unsigned offset : {0u, 30u, 58u, 62u + 61 + 32, 62u + 61 + 56}) {
        auto bad = file.bytes;
        bad[offset] = 255;
        reject(bad);
    }
    file.bytes.push_back(0);
    reject(file.bytes);
    File badFrame;
    badFrame.Add(frame_limits::maximum + 1u, first);
    reject(badFrame.bytes);
    for (float value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        for (unsigned field = 0; field < 7; ++field) {
            auto bad = file.bytes;
            bad.pop_back();
            std::memcpy(bad.data() + 62 + 4 + field * 4, &value, 4);
            reject(bad);
        }
    }

    const auto rejectFrame = [&](const CameraTrack& input, double frame) {
        CameraPose pose = last;
        error.clear();
        Check(!EvaluateCamera(input, frame, pose, error) && !error.empty(), "Accepted invalid sample");
        CheckPose(pose, last);
    };
    rejectFrame({}, 0);
    rejectFrame(track, std::numeric_limits<double>::infinity());
    rejectFrame(track, std::numeric_limits<double>::quiet_NaN());
    rejectFrame(track, frame_limits::maximum + 1.);
    rejectFrame(track, frame_limits::minimum - 1.);
    File crossing;
    auto positive = last;
    positive.distance = -last.distance;
    crossing.Add(0, last);
    crossing.Add(10, positive);
    const auto signedTrack = Decode(crossing);
    CheckPose(Sample(signedTrack, 10), positive);
    rejectFrame(signedTrack, 5); // zero orthographic distance
}
} // namespace

int main() try {
    TestSampling();
    TestLegacy();
    TestFailures();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
