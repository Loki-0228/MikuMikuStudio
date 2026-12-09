#include "../src/render/d3d12_frame_gravity.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void Near(float actual, float expected) {
    Require(std::abs(actual - expected) < 0.0001f, "gravity value mismatch");
}
}

int main() {
    try {
        using mikumikustudio::dx12_detail::FillFrameGravityData;
        MmsDx12FrameGravityDataV1 value{};
        const float down[] = {0, -1, 0};
        Require(FillFrameGravityData(down, 9.8f, 3, false, nullptr, value), "default settings");
        Require(value.h.size == sizeof(value) && value.h.major == 1 && value.h.minor == 0, "single 1.0 payload");
        Require(value.flags == MMS_DX12_FRAME_GRAVITY_SETTINGS && value.noiseEnabled == 0 && value.noise == 3, "settings flags");
        Near(value.gravity[0], 0); Near(value.gravity[1], -98); Near(value.gravity[2], 0);

        const float rotated[] = {3, 0, 4};
        Require(FillFrameGravityData(rotated, 2, 7, true, nullptr, value), "rotated settings");
        Near(value.gravity[0], 12); Near(value.gravity[1], 0); Near(value.gravity[2], 16);
        Require(value.direction[0] == 3 && value.direction[2] == 4 && value.noiseEnabled == 1 && value.noise == 7,
            "retain raw current UI direction and noise");

        Require(FillFrameGravityData(rotated, 0, 0, false, nullptr, value), "zero gravity");
        for (float component : value.gravity) Near(component, 0);
        const float zero[] = {0, 0, 0};
        Require(FillFrameGravityData(zero, 2, 0, false, nullptr, value), "zero direction fallback");
        Near(value.gravity[0], 0); Near(value.gravity[1], 20); Near(value.gravity[2], 0);

        const float appliedWind[] = {1.25f, -23.5f, 4.75f};
        Require(FillFrameGravityData(down, 9.8f, 7, true, appliedWind, value), "sampled world wind");
        Require(value.flags == (MMS_DX12_FRAME_GRAVITY_SETTINGS | MMS_DX12_FRAME_GRAVITY_WORLD), "actual-world source flag");
        for (unsigned axis = 0; axis < 3; ++axis) Near(value.gravity[axis], appliedWind[axis]);
        Near(value.magnitude, 9.8f);

        const auto saved = value;
        const float invalid[] = {0, std::numeric_limits<float>::quiet_NaN(), 0};
        Require(!FillFrameGravityData(invalid, 1, 0, false, nullptr, value), "reject invalid settings");
        Require(!FillFrameGravityData(down, 1, 0, false, invalid, value), "reject invalid world gravity");
        Require(!FillFrameGravityData(down, std::numeric_limits<float>::infinity(), 0, false, nullptr, value), "reject infinite magnitude");
        Require(!FillFrameGravityData(down, (std::numeric_limits<float>::max)(), 0, false, nullptr, value), "reject acceleration overflow");
        Require(value.gravity[1] == saved.gravity[1] && value.flags == saved.flags, "failure preserves destination");
        std::cout << "PASS: default units, rotated direction, zero gravity/direction, live wind, settings, finite guards\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
