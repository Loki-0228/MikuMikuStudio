#include "core/evaluate.hpp"
#include "vulkan/skinning.hpp"
#include "vulkan/device_view.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mikumikustudio;
using namespace mikumikustudio::core;
namespace {

void Check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

Model Geometry(std::size_t count) {
    Model model;
    model.bones.resize(4);
    model.vertices.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& v = model.vertices[i];
        const int kind = int(i % 5);
        v.weightType = static_cast<mdl::PmxWeightType>(kind);
        v.position[0] = float(int(i % 11) - 6) * .75f;
        v.position[1] = 10;
        v.position[2] = -2.25f;
        v.normal[0] = .6f; v.normal[2] = -.8f;
        for (int j = 0; j < 4; ++j) v.bone[j] = int((j + i / 5) % 4);
        v.weight[0] = kind == 0 ? 1 : .375f;
        if (kind == 1 || kind == 3) v.weight[1] = .625f;
        if (kind == 2 || kind == 4) {
            v.weight[1] = .25f;
            v.weight[2] = .375f;
            v.bone[3] = -1;
        }
        v.sdef.center[1] = 1.4f;
        v.sdef.r0Offset[2] = .75f;
        v.sdef.r1Offset[0] = -.125f;
    }
    auto& morph = model.morphs.emplace_back();
    morph.type = 1;
    morph.name = U"offset";
    if (count) morph.vertices.push_back({std::uint32_t(count - 1), {3,-2,.5f}});
    return model;
}

float maxError = 0;
void Compare(const Pose& a, const Pose& b) {
    Check(a.skin == b.skin, "skinning changed the input pose");
    Check(a.positions.size() == b.positions.size() && a.normals.size() == b.normals.size(), "count");
    for (std::size_t i = 0; i < a.positions.size(); ++i) {
        for (bool normal : {false,true}) {
            const auto& x = normal ? a.normals[i] : a.positions[i];
            const auto& y = normal ? b.normals[i] : b.positions[i];
            for (int j = 0; j < 3; ++j) {
                float difference = std::abs(x[j] - y[j]);
                if (!(difference <= 2e-5f * std::max(1.f, std::abs(x[j]))))
                    throw std::runtime_error(std::string(normal ? "normal" : "position") +
                        " vertex " + std::to_string(i) + " component " + std::to_string(j) +
                        " CPU=" + std::to_string(x[j]) + " Vulkan=" + std::to_string(y[j]));
                maxError = std::max(maxError, difference);
            }
        }
    }
}

void Exercise(vulkan::Skinning& gpu) {
    std::string error;
    Motion motion;
    motion.morphs.push_back({U"offset", {{0,0}, {2,1}}});
    const Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const Matrix halfTurn{-1,0,0,0, 0,1,0,0, 0,0,-1,0, 4,-2,3,1};
    const Matrix turn{0,1,0,0, -1,0,0,0, 0,0,1,0, -2,6,0,1};
    const Matrix affine{1.5f,.2f,0,0, .2f,2,.1f,0, 0,.1f,.5f,0, 3,1,7,1};
    for (auto count : {0,1,5,63,64,65,271,31}) {
        const auto model = Geometry(count);
        for (bool scaled : {false, true}) {
            Pose cpu, device;
            cpu.skin = device.skin = {identity, halfTurn, turn, scaled ? affine : identity};
            for (double time : {0.,1.5,2.,0.}) {
                Check(Skin(model, motion, time, cpu, error), error);
                Check(Skin(model, motion, time, device, error, &gpu), error);
                Compare(cpu, device);
            }
        }
    }

    auto model = Geometry(65);
    auto& ball = model.bodies.emplace_back();
    ball.bone = 0;
    ball.size = {.5f,0,0};
    ball.position = {0,10,0};
    ball.mass = 1;
    ball.mode = 1;
    const std::vector<double> frames{0., .25, .25, 1.5, 0., .25};
    std::vector<Pose> cpu;
    Check(SimulateSequence(model, motion, frames, 60, [&](double, const Pose& pose) {
        cpu.push_back(pose);
        return true;
    }, error), error);
    std::size_t index = 0;
    Check(SimulateSequence(model, motion, frames, 60, [&](double, const Pose& pose) {
        Compare(cpu.at(index++), pose);
        return true;
    }, error, &gpu), error);
    Check(index == frames.size(), "skipped sample");
    Pose output = cpu.front();
    model.vertices[0].bone[0] = -1;
    Check(!Evaluate(model, motion, 0., output, error, &gpu) && !error.empty(), "invalid bone accepted");
    Compare(cpu.front(), output);
    model.vertices[0].bone[0] = 0;
    model.vertices.back().position[0] = std::numeric_limits<float>::quiet_NaN();
    Check(!Evaluate(model, motion, 1., output, error, &gpu) && !error.empty(), "non-finite output accepted");
    Compare(cpu.front(), output);
}

} // namespace

int main() try {
    vulkan::Skinning backend({}, true);
    const auto& device = backend.Device();
    std::cout << device.DeviceName() << " software=" << device.Software() << std::endl;
    if (device.Software()) {
        bool refused = false;
        try { vulkan::Skinning hardware(device.DeviceName(), false); }
        catch (const std::runtime_error&) { refused = true; }
        Check(refused, "software driver used without permission");
    }
    {
        vulkan::Skinning borrowed(device.View());
        Exercise(borrowed);
    }
    auto invalid = device.View();
    invalid.family = UINT32_MAX;
    bool rejected = false;
    try { vulkan::Skinning bad(invalid); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected, "invalid borrowed family accepted");
    Exercise(backend);
    std::cout << "CPU vs Vulkan max absolute error=" << maxError << ' ' << device.DeviceInfo() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
