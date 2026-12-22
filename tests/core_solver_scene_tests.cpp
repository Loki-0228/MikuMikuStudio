#include "core/module_step.hpp"
#include "core/solver_module.hpp"
#include "core/rigid_step.hpp"

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace mikumikustudio::core;

void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void Near(double value, double expected, const char* reason, double tolerance = 1.e-5) {
    if (!(std::abs(value - expected) <= tolerance)) {
        std::fprintf(stderr, "expected %.10g, got %.10g\n", expected, value);
        throw std::runtime_error(reason);
    }
}

Model Ball() {
    Model model;
    auto& bone = model.bones.emplace_back();
    bone.name = U"ball";
    bone.position = {0, 10, 0};
    bone.flags = 0x1e;
    auto& vertex = model.vertices.emplace_back();
    vertex.weight[0] = 1;
    vertex.position[1] = 10;
    vertex.normal[1] = 1;
    auto& body = model.bodies.emplace_back();
    body.bone = 0;
    body.position = bone.position;
    body.size[0] = .5f;
    body.mass = 1;
    body.mode = 1;
    return model;
}

std::vector<Pose> Sample(SolverModule& module, const Model& model, const Motion& motion,
                         const std::vector<double>& frames, unsigned hz = 60) {
    std::string error;
    std::vector<Pose> result;
    const auto collect = [&](double frame, const Pose& pose) {
        Check(module.HasWorld(), "missing native world during sampling");
        Check(frame == frames.at(result.size()), "unexpected sample time");
        result.push_back(pose);
        return true;
    };
    if (!SimulateWithSolver(module, model, motion, frames, hz, collect, error)) throw std::runtime_error(error);
    Check(module.IsOpen() && !module.HasWorld() && error.empty(), "world cleanup after sequence");
    Check(result.size() == frames.size(), "missing samples");
    return result;
}

void Integration(SolverModule& module) {
    auto model = Ball();
    std::string error;
    Pose native;
    Check(Simulate(model, {}, 1, 30, native, error), "built-in reference");
    const auto thirty = Sample(module, model, {}, {1}, 30);
    // Bullet3-MMS subdivides at its 60 Hz reference rate. The built-in world
    // advances a single step. This detects a silent fallback or double solve.
    Near(thirty[0].positions[0][1], 10 - 98. * 3 / 3600, "30 Hz plugin time normalization");
    Near(native.positions[0][1], 10 - 98. / 900, "built-in path changed");
    Near(Sample(module, model, {}, {.25}, 120)[0].positions[0][1], 10 - 98. / 14400, "120 Hz step");

    auto& impulse = model.morphs.emplace_back();
    impulse.name = U"push";
    impulse.type = 10;
    impulse.impulses = {{0, false, {3,0,0}, {}}};
    Motion motion;
    motion.morphs.push_back({impulse.name, {{0,1}}});
    const auto samples = Sample(module, model, motion, {0, .25, .5, .5, 1, .25, 1});
    Near(samples[0].positions[0][0], 0, "frame zero stepped");
    Near(samples[1].positions[0][0], .025, "half-step interpolation");
    Near(samples[2].positions[0][0], .05, "first impulse");
    Near(samples[4].positions[0][0], .15, "second impulse");
    Near(samples[4].positions[0][1], 10 - 98. * 3 / 3600, "gravity counted once per step");
    Check(samples[2].skin == samples[3].skin && samples[1].skin == samples[5].skin &&
          samples[4].positions == samples[6].positions, "repeat or rewind changed pose");

    model.bodies[0].mode = 2;
    impulse.impulses[0].torque = {0,0,-.6f};
    const auto aligned = Sample(module, model, motion, {.5});
    Near(aligned[0].positions[0][1], 10, "mode 2 pivot");
    Near(aligned[0].normals[0][0], std::sin(.1), "mode 2 rotation");
    model.bodies[0].mode = 1;
    impulse.impulses = {{0, false, {}, {}}};
    motion.morphs = {{impulse.name, {{0,1}, {1,1}, {2,0}}}};
    const auto held = Sample(module, model, motion, {1.5, 2, 1.5});
    Near(held[0].positions[0][1], 10, "clear gravity before native integration");
    Near(held[1].positions[0][1], 10 - 98. / 3600, "gravity after reset");
    Check(held[0].positions == held[2].positions, "rewind to held reset");
}

void ExactEndpoints() {
    struct Counter final : RigidStep {
        unsigned steps = 0;
        void Advance(const Model&, const std::vector<btRigidBody*>&,
                     const std::vector<std::unique_ptr<btTypedConstraint>>&, bool initial) override {
            if (initial) steps = 0;
            else ++steps;
        }
    } counter;
    std::string error;
    std::vector<unsigned> actual;
    const auto collect = [&](double, const Pose&) { actual.push_back(counter.steps); return true; };
    Check(SimulateWithRigidStep(counter, Ball(), {}, {std::nextafter(8.8, 0.), 8.8, 8.8,
          std::nextafter(8.8, 9.), 9., 8.8}, 150, collect, error), "failed endpoint evaluation");
    Check(actual == std::vector<unsigned>{44,44,44,45,45,44}, "incorrect upper step at 8.8 or adjacent frame");
}

void Switches(SolverModule& module) {
    auto model = Ball();
    auto other = model.bones[0];
    other.name = U"other";
    other.position[0] = 5;
    model.bones.push_back(other);
    auto second = model.bodies[0];
    second.position = other.position;
    second.bone = 1;
    model.bodies.push_back(second);
    const auto key = [](unsigned frame, float x, bool enabled) {
        return BoneKey{frame, {x,0,0}, {0,0,0,1},
                       {20,20,20,20,20,20,20,20,107,107,107,107,107,107,107,107}, enabled};
    };
    Motion motion;
    // Keep the moving collider below Bullet3-MMS's adaptive subdivision
    // threshold so the untouched body's five-step fall is analytic.
    motion.bones.push_back({U"ball", {key(0,0,true), key(1,.2f,false), key(2,.4f,true)}});
    const auto samples = Sample(module, model, motion, {1, 1.5, 2, 2.5, 0, 2.5});
    Near(samples[1].positions[0][0], .3, "VMD kinematic target", .001);
    Near(samples[1].positions[0][1], 10, "disabled body fell");
    Near(samples[2].positions[0][0], .4, "re-enable position");
    Near(samples[2].positions[0][1], 10 - 98. / 3600, "re-enable retained stale velocity");
    Near(samples[3].skin[1][13], -98. * 15 / 3600, "rebuild reset unrelated body");
    Check(samples[3].skin == samples[5].skin, "switch changed on rewind");
}

void Constraints(SolverModule& module) {
    auto model = Ball();
    model.bodies[0].shape = 2;
    model.bodies[0].size[1] = 1;
    Check(Sample(module, model, {}, {30})[0].positions[0][1] < -35, "zero mask hit floor");
    model.bodies[0].mask = 0x8000;
    Near(Sample(module, model, {}, {30})[0].positions[0][1], 1, "capsule-ground collision", .05);

    // Check the plugin's actual contact with a VMD-driven collider. A
    // kinematic bone displayed at the right location alone is insufficient.
    model = Ball();
    model.bodies[0].mask = 2;
    auto& bone = model.bones.emplace_back();
    bone.name = U"platform";
    bone.flags = 0x1e;
    auto& platform = model.bodies.emplace_back();
    platform.shape = 1;
    platform.bone = 1;
    platform.group = 1;
    platform.mask = 1;
    platform.position = {0,9,0};
    platform.size = {4,.5f,4};
    Motion lift;
    lift.bones.push_back({bone.name, {{0, {}, {0,0,0,1}, {}},
        {15, {0,2,0}, {0,0,0,1}, {20,20,20,20,20,20,20,20,107,107,107,107,107,107,107,107}}}});
    Near(Sample(module, model, lift, {30})[0].positions[0][1], 12, "moving kinematic collider", .05);

    model = Ball();
    auto& anchor = model.bodies.emplace_back();
    anchor.shape = 1;
    anchor.position = {3,10,0};
    anchor.size = {1,1,1};
    auto& joint = model.joints.emplace_back();
    joint.a = 1;
    joint.b = 0;
    joint.position = {0,10,0};
    Near(Sample(module, model, {}, {5})[0].positions[0][1], 10, "local joint frames", .001);
    joint.linearMin[1] = -5;
    joint.linearMax[1] = 5;
    const std::vector<double> frames{.5, 1, 5, 15};
    const auto plain = Sample(module, model, {}, frames);
    joint.linearSpring[1] = 300;
    const auto sprung = Sample(module, model, {}, frames);
    Check(sprung[2].positions[0][1] > plain[2].positions[0][1] + .01f, "spring did not oppose gravity");
    joint.type = 1;
    const auto limitsOnly = Sample(module, model, {}, frames);
    for (std::size_t i = 0; i < frames.size(); ++i)
        Check(plain[i].skin == limitsOnly[i].skin, "PMX type 1 used spring fields");
    Near(limitsOnly.back().positions[0][1], 5, "6DOF lower bound", .05);
}

void Failures(SolverModule& module, const char* fixture) {
    std::string error;
    unsigned calls = 0;
    const auto stop = [&](double, const Pose&) {
        ++calls;
        error = "writer cancelled";
        return false;
    };
    const auto reject = [&](const Model& model, const char* why, unsigned rate = 60) {
        error.clear();
        calls = 0;
        Check(!SimulateWithSolver(module, model, {}, {1}, rate, stop, error), "invalid scene accepted");
        Check(!calls && !module.HasWorld() && error.find(why) != std::string::npos, error.c_str());
    };
    auto model = Ball();
    Check(!SimulateWithSolver(module, model, {}, {.5, 1}, 60, stop, error) && calls == 1 &&
          error == "writer cancelled" && !module.HasWorld(), "cancelled sequence retained world");
    reject({}, "requires PMX rigid");
    reject(model, "1000 Hz", 1001);
    model.softBodies.emplace_back();
    reject(model, "soft bodies");
    model.softBodies.clear();
    auto& joint = model.joints.emplace_back();
    for (std::uint8_t type = 2; type <= 5; ++type) {
        joint.type = type;
        reject(model, "joint type");
    }
    model.joints.clear();
    MmsPhysicsSceneV1 scene{};
    scene.h = {sizeof(scene), 1, 0};
    Check(module.CreateWorld(scene) == MMS_OK, "prepare caller-owned world");
    Check(!SimulateWithSolver(module, model, {}, {1}, 60, stop, error) && module.HasWorld(),
          "borrowed module discarded an existing world");
    Check(module.Close() == MMS_OK, "release Bullet3");
    reject(model, "open native solver");

    Check(module.Open(fixture, "test.steps", error) == MMS_OK, "open failure fixture");
    model.bodies[0].shape = 1;
    model.bodies[0].size = {1,1,1};
    reject(model, "unsupported");
    model = Ball();
    // This fixture can create a sphere but cannot rebuild it as kinematic.
    // Only the initial sample may reach the consumer.
    Motion disabled;
    disabled.bones.push_back({U"ball", {{1, {}, {0,0,0,1}, {}, false}}});
    const auto count = [&](double, const Pose&) { ++calls; return true; };
    Check(!SimulateWithSolver(module, model, disabled, {0,1}, 30, count, error) && calls == 1 &&
          !module.HasWorld() && error.find("unsupported") != std::string::npos, "missing capability after switch");
    reject(model, "cancelled");
    reject(model, "step failed"); // Missing dynamic output.
    reject(model, "step failed"); // Nonfinite output.
    reject(model, "step failed"); // Moved ground.
    Check(module.Close() == MMS_OK, "close fixture");
}
} // namespace

int main(int argc, char** argv) try {
    Check(argc == 3, "usage: core_solver_scene_tests <Bullet3> <fixture>");
    SolverModule module;
    std::string error;
    if (module.Open(argv[1], "io.github.mmd-next.bullet3-mms", error) != MMS_OK)
        throw std::runtime_error(error);
    Integration(module);
    ExactEndpoints();
    Switches(module);
    Constraints(module);
    Failures(module, argv[2]);
    std::puts("PASS PMX solver integration, timing, replay, motion changes, 6DOF limits and cleanup");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "core_solver_scene_tests: %s\n", e.what());
    return 1;
}
