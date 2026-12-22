#include "mikumikustudio/core_scene.hpp"

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace {
using namespace mikumikustudio::core;

void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void Near(float value, float expected, const char* reason) {
    if (!(std::abs(value - expected) <= 2.e-5f)) {
        std::fprintf(stderr, "expected %.9g, got %.9g\n", double(expected), double(value));
        throw std::runtime_error(reason);
    }
}

Model Surface(bool rope) {
    Model model;
    auto& root = model.bones.emplace_back();
    root.name = U"surface";
    root.position = {0,10,0};
    root.flags = 0x1e;
    // Only the second material is simulated. Its PMX vertex numbers
    // deliberately differ from the local node indices in the solver.
    const Vec3 points[] = {{5,10,0}, {5,10,1}, {6,10,0}, {1,10,0}, {0,10,0}, {0,10,1}};
    for (const auto& p : points) {
        auto& v = model.vertices.emplace_back();
        for (int c = 0; c < 3; ++c) v.position[c] = p[c];
        v.normal[0] = 1; // Distinguish skinned normals from the horizontal face normal.
        v.weight[0] = 1;
    }
    model.indices = {0,1,2, 4,5,3};
    auto& soft = model.softBodies.emplace_back();
    soft.firstIndex = 3;
    soft.indexCount = 3;
    soft.shape = rope ? 1 : 0;
    soft.group = 1;
    soft.mask = 0xffff;
    soft.mass = 1.f;
    soft.margin = .01f;
    soft.config = {1,.01f,0,0,0,0,.2f,0,1,.1f,1,.7f,.1f,1,.5f,.5f,.5f,.5f};
    soft.iterations = {0,4,0,4};
    soft.stiffness = {1,1,1};
    soft.pins.push_back(4);
    return model;
}

Pose Sample(const Model& model, double frame, unsigned rate, const Motion& motion = {}) {
    Pose result;
    std::string error;
    if (!Simulate(model, motion, frame, rate, result, error)) throw std::runtime_error(error);
    Check(result.positions.size() == model.vertices.size() && result.normals.size() == model.vertices.size() &&
          result.skin.size() == model.bones.size(), "incomplete soft pose");
    return result;
}

void Sequence(bool rope, unsigned rate) {
    const auto model = Surface(rope);
    const double step = 30.0 / rate;
    const auto start = Sample(model, 0, rate);
    const auto first = Sample(model, step, rate);
    const auto second = Sample(model, 2 * step, rate);
    Near(start.positions[5][1], 10, "extra physics step at zero");
    Check(first.positions[5][1] < 9.999f && second.positions[5][1] < first.positions[5][1],
          "soft world without rigid bodies did not advance");
    Near(second.positions[4][1], 10, "pin did not hold");
    Near(second.positions[0][1], 10, "soft body wrote outside its material");
    Near(second.normals[0][0], 1, "soft normal wrote outside its material");
    if (rope) Near(start.normals[5][0], 1, "rope replaced the skinned normal");
    else Near(std::abs(start.normals[5][1]), 1, "cloth face normal missing");

    const std::vector<double> frames{0., step*.25, step*.75, step, step*1.5, step*1.5,
                                     step*2, step*.25, 0., step*2};
    std::size_t count = 0;
    std::string error;
    const auto compare = [&](double frame, const Pose& pose) {
        Check(count < frames.size() && frame == frames[count], "wrong soft sample order");
        ++count;
        const auto& a = frame < step ? start : first;
        const auto& b = frame < step ? first : second;
        const float t = float((frame < step ? frame : frame-step) / step);
        Check(pose.positions.size() == a.positions.size() && pose.normals.size() == a.normals.size(),
              "incomplete display sample");
        for (std::size_t i = 0; i < pose.positions.size(); ++i) {
            Vec3 n;
            for (int c = 0; c < 3; ++c) {
                Near(pose.positions[i][c], (1-t)*a.positions[i][c] + t*b.positions[i][c],
                     "soft sample differs from independent fixed-step endpoints");
                n[c] = (1-t)*a.normals[i][c] + t*b.normals[i][c];
            }
            const float length = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
            for (int c = 0; c < 3; ++c)
                Near(pose.normals[i][c], n[c]/length, "display normal differs from normalized interpolation");
        }
        return true;
    };
    if (!SimulateSequence(model, {}, frames, rate, compare, error)) throw std::runtime_error(error);
    Check(count == frames.size(), "repeated soft sample dropped");
}

BoneKey Key(std::uint32_t frame, Vec3 offset, Quat rotation = {0,0,0,1}) {
    return {frame, offset, rotation, {20,20,20,20,20,20,20,20,107,107,107,107,107,107,107,107}, true};
}

void MovingPin() {
    auto model = Surface(true);
    Motion motion;
    motion.bones.push_back({U"surface", {Key(0, {}), Key(2, {1,0,0}, {0,0,.70710678f,.70710678f})}});
    const auto moving = Sample(model, 1.25, 60, motion);
    Near(moving.positions[4][0], .625f, "pin ignored animated translation");
    Near(moving.positions[4][1], 10, "pin moved away from its bone pivot");
    Pose animated;
    std::string error;
    if (!Evaluate(model, motion, 1.25, animated, error)) throw std::runtime_error(error);
    for (int c = 0; c < 3; ++c)
        Near(moving.normals[5][c], animated.normals[5][c], "rope normal was sampled at a physics endpoint");
}

void DisconnectedTriangles() {
    auto model = Surface(false);
    // One soft body, two disjoint faces with interleaved vertex IDs. Their
    // pinned corners follow different bones, skipping bones 1 and 2.
    std::swap(model.vertices[1], model.vertices[5]);
    model.indices = {4,1,3, 0,5,2};
    auto& soft = model.softBodies.front();
    soft.firstIndex = 0;
    soft.indexCount = 6;
    soft.pins.push_back(0);
    model.bones.resize(4);
    model.bones[3].position = {5,10,0};
    model.bones[3].name = U"other";
    model.bones[3].flags = 0x1e;
    for (int i : {0,5,2}) model.vertices[i].bone[0] = 3;
    Motion motion;
    motion.bones.push_back({U"other", {Key(0, {}), Key(1, {0,.25f,0})}});
    const auto pose = Sample(model, 1, 120, motion);
    Near(pose.positions[4][1], 10, "stationary island pin moved");
    Near(pose.positions[0][1], 10.25f, "moving island pin used the wrong bone");
    Check(pose.positions[1][1] < 10 && pose.positions[5][1] < 10.25f,
          "disconnected soft faces did not both simulate");
    Check(std::abs(pose.normals[1][1]) > .8f && std::abs(pose.normals[5][1]) > .8f,
          "disconnected face did not supply its normal");
}

Model Anchored(bool rope, bool near) {
    auto model = Surface(rope);
    auto& anchor = model.bones.emplace_back();
    anchor.name = U"anchor";
    anchor.position = {0,10,1};
    anchor.flags = 0x1e;
    auto& rigid = model.bodies.emplace_back();
    rigid.bone = 1;
    rigid.position = anchor.position;
    rigid.size[0] = .05f;
    auto& soft = model.softBodies.front();
    soft.pins.clear();
    soft.anchors.push_back({0, 5, near});
    return model;
}

void MovingAnchor(bool rope, bool near) {
    const auto model = Anchored(rope, near);
    Motion motion;
    motion.bones.push_back({U"anchor", {Key(0, {}), Key(5, {0,.5f,0})}});
    // No vertex uses the moving bone. Only the anchor can raise node 5.
    const auto lifted = Sample(model, 5, 60, motion);
    Check(lifted.positions[5][1] > 10.2f, "kinematic anchor did not lift the node");
    Near(lifted.positions[1][1], 10, "anchor moved the wrong material");
}

void InvalidInput() {
    const auto saved = Sample(Surface(false), .25, 60);
    Pose pose = saved;
    const auto reject = [&](const Model& model) {
        std::string error;
        Check(!Simulate(model, {}, 1, 60, pose, error) && !error.empty(), "invalid soft body accepted");
        Check(pose.skin == saved.skin && pose.positions == saved.positions && pose.normals == saved.normals,
              "failed soft simulation replaced the prior pose");
    };
    auto model = Surface(false);
    model.indices[3] = 6;
    reject(model);
    model = Surface(true);
    model.softBodies[0].indexCount = 6;
    reject(model);
    model = Surface(false);
    model.softBodies[0].pins[0] = 0;
    reject(model);
    model = Anchored(true, false);
    model.softBodies[0].anchors[0].rigid = 1;
    reject(model);
    model = Anchored(false, true);
    model.softBodies[0].anchors[0].vertex = 2;
    reject(model);
}
} // namespace

int main() try {
    for (bool rope : {false,true}) {
        for (unsigned rate : {15u,30u,60u,120u}) Sequence(rope, rate);
        for (bool near : {false,true}) MovingAnchor(rope, near);
    }
    MovingPin();
    DisconnectedTriangles();
    InvalidInput();
    std::puts("PASS core soft mesh and rope sampling");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "core_soft_tests: %s\n", e.what());
    return 1;
}
