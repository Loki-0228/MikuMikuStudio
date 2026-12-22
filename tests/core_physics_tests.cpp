#include "mikumikustudio/core_scene.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
using namespace mikumikustudio::core;

void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void Near(float actual, double expected, const char* reason, double tolerance = 1.e-5) {
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::fprintf(stderr, "expected %.10g, got %.10g\n", expected, double(actual));
        throw std::runtime_error(reason);
    }
}

BoneKey Key(std::uint32_t frame, Vec3 shift = {}, bool enabled = true) {
    return {frame, shift, {0, 0, 0, 1},
            {20, 20, 20, 20, 20, 20, 20, 20, 107, 107, 107, 107, 107, 107, 107, 107}, enabled};
}

Model Ball() {
    Model model;
    auto& root = model.bones.emplace_back();
    root.name = U"ball";
    root.flags = 0x1e;
    root.position = {0, 10, 0};
    auto& vertex = model.vertices.emplace_back();
    vertex.position[1] = 10;
    vertex.normal[1] = 1;
    vertex.weight[0] = 1;
    auto& ball = model.bodies.emplace_back();
    ball.bone = 0;
    ball.position = root.position;
    ball.size = {.5f, 0, 0};
    ball.mass = 1;
    ball.mode = 1;
    return model;
}

Pose Sample(const Model& model, double frame, unsigned rate = 60, const Motion& motion = {}) {
    Pose pose;
    std::string error;
    if (!Simulate(model, motion, frame, rate, pose, error)) throw std::runtime_error(error);
    Check(pose.skin.size() == model.bones.size() && pose.positions.size() == 1 &&
          pose.normals.size() == 1, "incomplete simulated pose");
    return pose;
}

bool Same(const Pose& a, const Pose& b) {
    return a.skin == b.skin && a.positions == b.positions && a.normals == b.normals;
}

void FixedSteps() {
    auto model = Ball();
    auto& morph = model.morphs.emplace_back();
    morph.name = U"offset";
    morph.type = 1;
    morph.vertices.push_back({0, {0, 0, 8}});
    Motion motion;
    motion.morphs.push_back({morph.name, {{0, 0}, {1, 1}}});
    for (unsigned rate : {15u, 24u, 30u, 60u, 120u}) {
        const auto initialQuarter = Sample(model, .25, rate, motion);
        for (double frame : {0., .25, .5, 1.}) {
            const double steps = frame * rate / 30.;
            const double n = std::floor(steps);
            // Bullet integrates velocity before position. Between steps only
            // the displacement is interpolated, with no extra gravity update.
            const double drop = 98. / (rate * rate) * (n + 1) * (.5 * n + steps - n);
            const auto pose = Sample(model, frame, rate, motion);
            Near(pose.skin[0][13], -drop, "fixed-step displacement");
            Near(pose.positions[0][1], 10 - drop, "dynamic bone skinning");
            Near(pose.positions[0][2], 8 * frame, "morph evaluated at output time");
        }
        Check(Same(initialQuarter, Sample(model, .25, rate, motion)), "out-of-order simulation changed pose");
    }
}

void ImpulseTiming() {
    auto model = Ball();
    model.bodies[0].mass = 2;
    auto& push = model.morphs.emplace_back();
    push.name = U"push";
    push.type = 10;
    push.impulses.push_back({0, false, {120,0,0}, {}});
    Motion motion;
    motion.morphs.push_back({push.name, {{0, .25f}, {1, .75f}}});
    Pose animated;
    std::string error;
    Check(Evaluate(model, motion, 1, animated, error), "ordinary impulse preview");
    Near(animated.positions[0][0], 0, "impulse applied without physics");

    // At 60 Hz the two endpoint weights are .5 and .75. The successive
    // velocities are 30 and 75, so x lands at .5 then 1.75.
    const std::vector<double> frames{0, .25, .25, .5, .75, 1, .25, 1};
    const double expected[]{0, .25, .25, .5, 1.125, 1.75, .25, 1.75};
    std::size_t count = 0;
    const auto observe = [&](double frame, const Pose& pose) {
        Check(count < frames.size() && frames[count] == frame, "unexpected impulse sample");
        Near(pose.positions[0][0], expected[count++], "impulse at wrong substep");
        return true;
    };
    if (!SimulateSequence(model, motion, frames, 60, observe, error)) throw std::runtime_error(error);
    Check(count == frames.size(), "missing impulse sample");
    Near(Sample(model, 1, 30, motion).positions[0][0], 1.5, "30 Hz impulse");
    Near(Sample(model, 1, 120, motion).positions[0][0], 2.5, "120 Hz impulses");

    motion.bones.push_back({U"ball", {Key(0, {}, false), Key(1)}});
    Near(Sample(model, .5, 60, motion).positions[0][0], 0, "disabled body received impulse");
    Near(Sample(model, 1, 60, motion).positions[0][0], .75, "re-enabled impulse timing");
    model.bodies[0].mass = 0;
    Near(Sample(model, 1, 60, motion).positions[0][0], 0, "static body received impulse");
}

void ImpulseSpaceAndOrder() {
    auto model = Ball();
    model.bodies[0].rotation[1] = 1.570796327f;
    model.morphs.resize(4);
    auto& push = model.morphs[0];
    push.type = 10;
    push.name = U"push";
    push.impulses = {{0, true, {0,0,60}, {.6f,0,0}}, {0, false, {0,0,12}, {}}};
    Motion motion;
    motion.morphs.push_back({push.name, {{0, 1}}});
    const auto first = Sample(model, .5, 60, motion);
    Near(first.positions[0][0], 1, "local impulse direction");
    Near(first.positions[0][2], .2, "world impulse direction");
    // The sphere's inertia is .1. Its local X axis points along world -Z.
    Near(first.normals[0][0], std::sin(.1), "local torque direction and inertia");
    Near(Sample(model, 1, 60, motion).positions[0][0], 2 + std::cos(.1), "current body basis");

    model.bodies[0].rotation = {};
    push.impulses = {{0, false, {6,0,0}, {0,0,-.6f}}};
    auto& clear = model.morphs[1];
    clear.type = 10;
    clear.impulses.push_back({0, false, {}, {}});
    auto& group = model.morphs[2];
    group.name = U"group";
    group.links = {{0, 1}, {1, 1}, {0, .25f}};
    auto& flip = model.morphs[3];
    flip.type = 9;
    flip.name = U"flip";
    flip.links = {{2, .5f}};
    motion.morphs.push_back({group.name, {{0, 1}}});
    motion.morphs.push_back({flip.name, {{0, 1}}});
    const auto second = Sample(model, 1, 60, motion);
    // Each step clears both the previous velocity and earlier impulses,
    // leaving one push weighted by the flip (.5) and group (.25).
    Near(second.positions[0][0], .025, "ordered impulse reset");
    Near(second.positions[0][1], 10, "reset must clear accumulated gravity");
    Near(second.normals[0][0], std::sin(.025), "ordered torque reset");
    group.links = {{1, 0}};
    Near(Sample(model, 1, 60, motion).positions[0][0], .3, "zero weight cleared velocity");
    clear.name = U"hold";
    motion.morphs = {{clear.name, {{0,1}, {1,1}, {2,0}}}};
    Near(Sample(model, 1.5, 60, motion).positions[0][1], 10, "held reset drift");
    Near(Sample(model, 2, 60, motion).positions[0][1], 10 - 98. / 3600, "gravity after reset");
}

void Sequences() {
    const auto model = Ball();
    Motion motion;
    motion.bones.push_back({U"ball", {Key(0), Key(2, {1, 0, 0}, false), Key(3, {1, 0, 0})}});
    const std::vector<double> frames{0., .125, .25, .25, .375, .5, 1.25, 2., 2.5, 3.75, .25, 0., 3.75};
    std::vector<Pose> reference;
    for (double frame : frames) reference.push_back(Sample(model, frame, 60, motion));
    std::string error;
    std::size_t count = 0;
    const auto compare = [&](double frame, const Pose& pose) {
        Check(count < frames.size() && frame == frames[count], "sequence timestamp order");
        Check(Same(pose, reference[count]), "sequence differs from independent pre-roll");
        ++count;
        return true;
    };
    if (!SimulateSequence(model, motion, frames, 60, compare, error)) throw std::runtime_error(error);
    Check(count == frames.size(), "sequence dropped repeated samples");
    count = 0;
    const auto cancel = [&](double, const Pose&) {
        if (++count < 3) return true;
        error = "writer stopped";
        return false;
    };
    Check(!SimulateSequence(model, motion, frames, 60, cancel, error) &&
          count == 3 && error == "writer stopped", "cancellation or consumer error lost");
    count = 0;
    Check(!SimulateSequence(model, motion, {0., -1.}, 60, compare, error) && !count,
          "invalid sequence delivered partial frames");
    Check(!SimulateSequence(model, motion, frames, 60, {}, error), "missing consumer accepted");
    Check(Same(Sample(model, .25, 60, motion), reference[2]), "cancellation changed next pre-roll");
}

void ModesAndKeys() {
    auto model = Ball();
    Motion motion;
    motion.bones.push_back({U"ball", {Key(0), Key(1, {2, 0, 0}, false), Key(2, {4, 0, 0})}});
    const auto off = Sample(model, 1.5, 60, motion);
    Near(off.positions[0][0], 3, "physics-off key failed to follow animation", .001);
    Near(off.positions[0][1], 10, "disabled body fell");
    const auto on = Sample(model, 2.5, 60, motion);
    Near(on.positions[0][0], 4, "re-enabled body started from a stale key");
    Check(on.positions[0][1] < 9.99f && on.positions[0][1] > 9.7f, "physics did not resume cleanly");

    model.bodies[0].mode = 0;
    Near(Sample(model, .25, 60, motion).positions[0][0], .5, "kinematic output timing", .001);
    auto& curve = motion.bones[0].keys[1].interpolation;
    curve[0] = 90;
    curve[4] = 0;
    Pose animated;
    std::string error;
    Check(Evaluate(model, motion, .25, animated, error), "curved animation failed");
    Check(Same(Sample(model, .25, 60, motion), animated), "ordinary animation blended at physics rate");

    // A mode-2 bone keeps the simulated rotation while its pivot follows
    // the parent at the requested output time, including fractional frames.
    model.bones.emplace_back();
    model.bones[1].name = U"parent";
    model.bones[1].flags = 0x1e;
    model.bones[0].parent = 1;
    model.bodies[0].mode = 2;
    model.bodies[0].position[0] = 1;
    model.bodies[0].rotation[1] = .6f;
    auto rotated = Key(0);
    rotated.rotation = {0, 0, .70710678f, .70710678f};
    motion.bones[0].keys = {rotated, Key(1)};
    motion.bones.push_back({U"parent", {Key(0), Key(1, {4, 0, 0})}});
    const auto corrected = Sample(model, .75, 60, motion);
    Near(corrected.positions[0][0], 3, "mode 2 parent displacement", .001);
    Near(corrected.positions[0][1], 10, "mode 2 pivot");
    Near(corrected.normals[0][0], -1, "mode 2 rotation");
}

void Contacts() {
    auto model = Ball();
    Check(Sample(model, 30).positions[0][1] < -35, "zero mask collided with floor");
    model.bodies[0].mask = 0x8000;
    Near(Sample(model, 30).positions[0][1], .5, "ground group filter", .01);
    model.bodies[0].shape = 2;
    model.bodies[0].size[1] = 1;
    Near(Sample(model, 30).positions[0][1], 1, "capsule dimensions", .02);

    // Two-way filtering and a kinematic contact. The platform rises by two
    // units, carrying the sphere from y=10 to y=12.
    model = Ball();
    model.bodies[0].mask = 2;
    auto& bone = model.bones.emplace_back();
    bone.name = U"platform";
    bone.flags = 0x1e;
    auto& platform = model.bodies.emplace_back();
    platform.bone = 1;
    platform.shape = 1;
    platform.group = 1;
    platform.position = {0, 9, 0};
    platform.size = {4, .5f, 4};
    Motion motion;
    motion.bones.push_back({bone.name, {Key(0), Key(15, {0, 2, 0})}});
    Check(Sample(model, 30, 60, motion).positions[0][1] < -35, "one-way mask accepted contact");
    platform.mask = 1;
    Near(Sample(model, 30, 60, motion).positions[0][1], 12, "kinematic platform", .02);
}

void Joints() {
    auto model = Ball();
    auto& anchor = model.bodies.emplace_back();
    anchor.size[0] = .5f;
    anchor.position = {0, 10, 0};
    auto& joint = model.joints.emplace_back();
    joint.a = 1;
    joint.b = 0;
    joint.position = anchor.position;
    for (std::uint8_t type = 0; type <= 5; ++type) {
        joint.type = type;
        Near(Sample(model, 10).positions[0][1], 10, "joint lost its anchor", .01);
    }
    joint.type = 0;
    joint.linearMin[1] = -5;
    joint.linearMax[1] = 5;
    const auto free = Sample(model, 5);
    joint.linearSpring[1] = 100;
    const auto sprung = Sample(model, 5);
    Check(free.positions[0][1] < 9 && sprung.positions[0][1] > free.positions[0][1] + .01f,
          "6DoF spring did not oppose gravity");
}

void RejectedInputs() {
    auto model = Ball();
    const Pose saved = Sample(model, .25);
    auto actual = saved;
    const auto rejected = [&](double frame = 1, unsigned rate = 60) {
        std::string error;
        Check(!Simulate(model, {}, frame, rate, actual, error) && !error.empty(), "invalid simulation succeeded");
        Check(Same(actual, saved), "failed simulation replaced output");
    };
    rejected(-1);
    rejected(std::numeric_limits<double>::quiet_NaN());
    rejected(1, 0);
    rejected(1, (std::numeric_limits<unsigned>::max)());
    model.softBodies.emplace_back().indexCount = 3; // No matching triangle in the model.
    rejected();
    model = Ball();
    model.bodies[0].bone = 1;
    rejected();
    model = Ball();
    model.bodies[0].size[0] = 0;
    rejected();
    model = Ball();
    model.bodies[0].mass = std::numeric_limits<float>::infinity();
    rejected();
    model = Ball();
    auto& push = model.morphs.emplace_back();
    push.name = U"push";
    push.type = 10;
    push.impulses.push_back({1, false, {}, {}});
    rejected();
    push.impulses[0] = {0, false, {}, {0, std::numeric_limits<float>::quiet_NaN(), 0}};
    rejected();
    push.impulses[0] = {0, false, {(std::numeric_limits<float>::max)(), 0, 0}, {}};
    Motion motion;
    motion.morphs.push_back({push.name, {{0, 2}}});
    std::string error;
    Check(!Simulate(model, motion, 1, 60, actual, error) && !error.empty() && Same(actual, saved),
          "overflowing impulse changed output");
    model = Ball();
    model.joints.emplace_back();
    rejected();
    model.bodies.push_back(RigidBody{});
    model.bodies[1].size[0] = .5f;
    model.joints[0].a = 0;
    model.joints[0].b = 1;
    model.joints[0].type = 6;
    rejected();
    // Failure after the world has stepped must also preserve the last pose.
    model = Ball();
    model.vertices[0].bone[0] = 99;
    rejected();
}
} // namespace

int main() {
    try {
        FixedSteps();
        ImpulseTiming();
        ImpulseSpaceAndOrder();
        Sequences();
        ModesAndKeys();
        Contacts();
        Joints();
        RejectedInputs();
        std::puts("PASS core Bullet sampling, PMX impulses, VMD switches, bindings, filters, joints and failure atomicity");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "core physics test failed: %s\n", e.what());
        return 1;
    }
}
