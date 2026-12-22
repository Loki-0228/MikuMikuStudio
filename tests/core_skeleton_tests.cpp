#include "mikumikustudio/core_scene.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace mikumikustudio::core;
constexpr float c = 0.7071067812f;
constexpr Quat quarterZ{0, 0, c, c};

void Check(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

void Near(Vec3 actual, Vec3 expected, const char* where) {
    for (unsigned i = 0; i < 3; ++i)
        if (!(std::abs(actual[i] - expected[i]) <= 2e-5f))
            throw std::runtime_error(std::string(where) + "[" + std::to_string(i) + "] got " +
                                     std::to_string(actual[i]) + ", expected " + std::to_string(expected[i]));
}

Bone& AddBone(Model& model, const char32_t* name, Vec3 pivot, int parent = -1) {
    auto& b = model.bones.emplace_back();
    b.name = name;
    b.position = pivot;
    b.parent = parent;
    b.flags = 0x1e;
    return b;
}

void Probe(Model& model, int bone, Vec3 position) {
    auto& vertex = model.vertices.emplace_back();
    std::copy(position.begin(), position.end(), vertex.position);
    vertex.normal[0] = 1;
    vertex.bone[0] = bone;
    vertex.weight[0] = 1;
}

Pose Sample(const Model& model, const Motion& motion, double frame = 0) {
    Pose pose;
    std::string error;
    if (!Evaluate(model, motion, frame, pose, error)) throw std::runtime_error(error);
    Check(pose.skin.size() == model.bones.size() && pose.positions.size() == model.vertices.size() &&
          pose.normals.size() == model.vertices.size(), "incomplete skeleton pose");
    return pose;
}

void Hierarchy() {
    Model model;
    AddBone(model, U"child", {4,0,0}, 1);
    AddBone(model, U"root", {2,0,0});
    Probe(model, 1, {2,0,0});
    Probe(model, 0, {4,0,0});
    Probe(model, 0, {4,1,0});
    Motion motion;
    motion.bones.push_back({U"root", {{0, {5,3,0}, quarterZ, {}}}});
    motion.bones.push_back({U"child", {{0, {0,1,0}, {c,0,0,c}, {}}}});
    const auto pose = Sample(model, motion);
    Near(pose.positions[0], {7,3,0}, "root pivot");
    // Relative to the root, (2,1,0) becomes (-1,2,0). The child turns
    // its local Y probe toward Z before the parent's Z rotation.
    Near(pose.positions[1], {6,5,0}, "child pivot");
    Near(pose.positions[2], {6,5,1}, "noncommuting rotations");
    Near(pose.normals[2], {0,1,0}, "child normal");
}

void Append() {
    Model model;
    for (int i = 0; i < 3; ++i) {
        auto& follower = AddBone(model, U"follower", {3,4,0});
        follower.flags |= static_cast<std::uint16_t>((i + 1) << 8);
        follower.appendParent = 3;
        follower.appendWeight = .5f;
        Probe(model, i, {4,4,0});
    }
    AddBone(model, U"driver", {1,2,0});
    Motion motion;
    motion.bones.push_back({U"driver", {{0, {4,-2,0}, quarterZ, {}}}});
    const auto pose = Sample(model, motion);
    Near(pose.positions[0], {3+c,4+c,0}, "rotation append");
    Near(pose.positions[1], {6,3,0}, "translation append");
    Near(pose.positions[2], {5+c,3+c,0}, "combined append");
    Near(pose.normals[2], {c,c,0}, "append normal");
}

constexpr auto ikName = U"012345678901234567\u3042";

Model Chain() {
    Model model;
    AddBone(model, U"tip", {3,3,0}, 1);
    AddBone(model, U"pivot", {2,3,0});
    auto& goal = AddBone(model, ikName, {2,4,0});
    goal.flags |= 0x20;
    goal.ikTarget = 0;
    goal.iterations = 8;
    goal.limit = 1.570796327f;
    goal.links.push_back({1, false, {}, {}});
    Probe(model, 0, {3,3,0});
    return model;
}

void Ik() {
    // VMD 2.0 with five empty sections and a 20-byte CP932 IK field
    // whose final character occupies both remaining bytes.
    Bytes bytes(30 + 20 + 5 * 4);
    constexpr std::string_view header = "Vocaloid Motion Data 0002";
    constexpr std::string_view name = "012345678901234567\x82\xa0";
    std::copy(header.begin(), header.end(), bytes.begin());
    bytes.insert(bytes.end(), {3,0,0,0});
    const auto key = [&](std::uint8_t frame, bool on) {
        bytes.insert(bytes.end(), {frame,0,0,0, 1, 1,0,0,0});
        bytes.insert(bytes.end(), name.begin(), name.end());
        bytes.push_back(on);
    };
    key(3, true);
    key(1, true);
    key(1, false);
    Motion motion;
    std::string error;
    if (!DecodeVmd(bytes, motion, error)) throw std::runtime_error(error);
    Check(motion.ik.size() == 1 && motion.ik[0].name == ikName && motion.ik[0].keys.size() == 2,
          "VMD IK track name or duplicate key");
    auto model = Chain();
    auto& follower = AddBone(model, U"follower", {4,2,0});
    follower.flags |= 0x100;
    follower.appendParent = 1;
    follower.appendWeight = 1;
    Probe(model, 3, {5,2,0});
    Near(Sample(model, motion, .75).positions[0], {2,4,0}, "IK default");
    Near(Sample(model, motion, 1).positions[0], {3,3,0}, "IK off key");
    const auto enabled = Sample(model, motion, 3);
    Near(enabled.positions[0], {2,4,0}, "IK on key");
    Near(enabled.positions[1], {4,3,0}, "refresh append after IK");
    Near(Sample(model, motion, 2.75).positions[0], {3,3,0}, "IK rewind and hold");
    auto& link = model.bones[2].links[0];
    link.limited = true;
    link.upper[2] = .785398163f;
    Near(Sample(model, motion).positions[0], {2+c,3+c,0}, "CCD hinge limit");
    // An opposing target has no unique cross product. Only the negative
    // Z arc is permitted and its first 45 degrees reach the stop.
    model.bones[2].position = {1,3,0};
    link.lower[2] = -.785398163f;
    link.upper[2] = 0;
    Near(Sample(model, motion).positions[0], {2+c,3-c,0}, "opposing target at a negative stop");
    bytes.pop_back();
    Check(!DecodeVmd(bytes, motion, error) && !error.empty(), "truncated IK switch");
    Near(Sample(model, motion, 1).positions[0], {3,3,0}, "preserve motion on bad IK");
}

void Morphs() {
    Model model;
    AddBone(model, U"root", {0,0,0});
    Probe(model, 0, {1,0,0});
    model.morphs.resize(4);
    auto& m = model.morphs;
    m[0].name = U"pose";
    m[0].type = 2;
    m[0].bones.push_back({0, {0,0,4}, quarterZ});
    m[1].name = U"flip";
    m[1].type = 9;
    m[1].links = {{0, 1}};
    m[2].name = U"group";
    m[2].links = {{0, .5f}};
    m[3].name = U"switch";
    m[3].links = {{1, .5f}};
    Motion motion;
    motion.morphs.push_back({U"pose", {{0, .25f}}});
    motion.morphs.push_back({U"group", {{0, .5f}, {1, 0}}});
    motion.morphs.push_back({U"switch", {{0, 0}, {1, 1}}});
    Near(Sample(model, motion).positions[0], {c,c,2}, "direct and group accumulation");
    Near(Sample(model, motion, 1).positions[0], {0,1,4}, "group flip replaces direct weight");
    Near(Sample(model, motion).positions[0], {c,c,2}, "flip leaked across samples");
}

void InvalidInput() {
    const auto good = Chain();
    const auto saved = Sample(good, {});
    Pose output = saved;
    const auto reject = [&](Model model, const char* message) {
        std::string error;
        Check(!Evaluate(model, {}, 0, output, error) && !error.empty(), message);
        Check(output.skin == saved.skin && output.positions == saved.positions && output.normals == saved.normals,
              "failed evaluation replaced pose");
    };
    Model bad = good;
    bad.bones[1].parent = 0;
    reject(bad, "bone cycle accepted");
    bad.bones[1].parent = 3;
    reject(bad, "unknown parent accepted");
    bad = good;
    bad.bones[1].flags |= 0x100;
    bad.bones[1].appendParent = 0;
    bad.bones[1].appendWeight = 1;
    reject(bad, "mixed parent and append cycle accepted");
    bad = good;
    bad.bones[2].links[0].bone = 3;
    reject(bad, "unknown IK link accepted");
    bad = good;
    bad.vertices[0].bone[0] = 3;
    reject(bad, "unknown vertex bone accepted");
    bad = good;
    bad.bones[2].links[0].limited = true;
    bad.bones[2].links[0].upper[2] = .785398163f;
    bad.vertices[0].position[0] = bad.vertices[0].position[1] = (std::numeric_limits<float>::max)();
    reject(bad, "non-finite skinned position accepted");
}
} // namespace

int main() try {
    Hierarchy();
    Append();
    Ik();
    Morphs();
    InvalidInput();
    std::cout << "Core skeleton checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
