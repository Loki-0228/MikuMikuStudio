#include "mikumikustudio/core_scene.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace mikumikustudio::core;
namespace fs = std::filesystem;

void Check(bool pass, const std::string& message) {
    if (!pass) throw std::runtime_error(message);
}

void Near(Vec3 actual, Vec3 expected, const char* label, float tolerance = 1e-5f) {
    for (int i = 0; i < 3; ++i)
        if (!(std::abs(actual[i] - expected[i]) <= tolerance))
            throw std::runtime_error(std::string(label) + "[" + std::to_string(i) + "] got " +
                                     std::to_string(actual[i]) + ", expected " + std::to_string(expected[i]));
}

// Generate the on-disk records without relying on native struct packing.
struct Binary {
    Bytes data;
    void Put(std::uint32_t number, unsigned width = 4) {
        for (unsigned i = 0; i < width; ++i)
            data.push_back(static_cast<std::uint8_t>(number >> (8 * i)));
    }
    void Floats(std::initializer_list<float> values) {
        for (float value : values) {
            std::uint32_t bits;
            static_assert(sizeof(bits) == sizeof(value));
            std::memcpy(&bits, &value, sizeof(bits));
            Put(bits);
        }
    }
    void Field(std::string_view field, std::size_t size) {
        data.insert(data.end(), field.begin(), field.end());
        data.insert(data.end(), size - field.size(), 0);
    }
};

struct PmxFixture : Binary {
    std::size_t firstPosition, firstBone, firstIndex, rootParent, groupTarget;
    std::size_t diffuse, firstTexture, sharedToon, faceCount, materialsEnd;
    std::size_t impulseBody = 0, rigidBone = 0;

    PmxFixture(bool pmx21, bool utf8, unsigned width, bool layered = false) {
        const auto index = [&](int n) { Put(n, width); };
        const auto text = [&](char32_t c) {
            if (utf8) {
                Put(3);
                Put(0x81e3, 2);
                Put(0x80 | (c & 63), 1);
            } else {
                Put(2);
                Put(c, 2);
            }
        };
        const auto name = [&](char32_t c) {
            text(c);
            Put(0);
        };
        Field("PMX ", 4);
        Floats({pmx21 ? 2.1f : 2.0f});
        Put(8, 1); Put(utf8, 1); Put(0, 1);
        for (int i = 0; i < 6; ++i) Put(width, 1);
        name(U'\u3042');
        Put(0); Put(0); // comments

        Put(3);
        firstPosition = data.size();
        Floats({1,0,0, 1,0,0, 1,0});
        Put(0, 1); // BDEF1
        firstBone = data.size();
        index(0);
        Floats({1});
        Floats({0,1,0, 0,0,1, 0,1});
        Put(pmx21 ? 3 : 1, 1); // SDEF or BDEF2
        index(0); index(1);
        Floats({0.25f});
        if (pmx21) Floats({0,0,0, 1,0,0, -1,0,0});
        Floats({1});
        Floats({0,0,0, 0,0,1, 0,0});
        Put(pmx21 ? 4 : 2, 1); // QDEF or BDEF4
        index(0); index(1); index(-1); index(-1);
        Floats({0.5f,0.5f,0,0, 1});
        Put(layered ? 6 : 3);
        firstIndex = data.size();
        index(0); index(1); index(2);
        if (layered) { index(2); index(1); index(0); }

        Put(layered ? 2 : 0);
        if (layered) { text(U'\u3042'); text(U'\u3044'); }
        Put(layered ? 3 : 1);
        name(U'\u3046');
        diffuse = data.size();
        Floats({1,1,1,1, 0,0,0, 1, 0,0,0});
        Put(1, 1);
        Floats({0,0,0,1, 1});
        firstTexture = data.size();
        index(-1); index(-1);
        Put(0, 1); Put(1, 1);
        sharedToon = data.size();
        Put(0, 1); Put(0);
        faceCount = data.size();
        Put(3);
        if (layered) {
            for (bool empty : {true, false}) {
                name(empty ? U'\u304a' : U'\u304b');
                Floats({1,.5f,.25f,.75f, .1f,.2f,.3f, 12, .4f,.5f,.6f});
                Put(0x1f, 1);
                Floats({.25f,.5f,.75f,.5f, empty ? 0.f : 1.f});
                index(1); index(0);
                Put(2, 1); Put(empty, 1);
                if (empty) Put(0xff, 1); else index(1);
                Put(0); Put(empty ? 0 : 3);
            }
        }
        materialsEnd = data.size();

        Put(2);
        for (int bone = 0; bone < 2; ++bone) {
            name(bone ? U'\u3048' : U'\u3042');
            Floats({float(bone),0,0});
            if (!bone) rootParent = data.size();
            index(bone - 1);
            Put(0); Put(0x1e, 2);
            Floats({0,1,0});
        }

        Put(pmx21 ? 4 : 3); // group drives a vertex, a bone and (in 2.1) an impulse
        name(U'\u3044'); Put(4, 1); Put(0, 1); Put(pmx21 ? 3 : 2);
        groupTarget = data.size();
        index(1); Floats({0.5f});
        index(2); Floats({0.5f});
        if (pmx21) { index(3); Floats({0.5f}); }
        name(U'\u304a'); Put(4, 1); Put(1, 1); Put(1);
        index(0); Floats({2,0,0});
        name(U'\u304b'); Put(4, 1); Put(2, 1); Put(1);
        index(1); Floats({0,0,2, 0,0,0,1});
        if (pmx21) {
            name(U'\u304c'); Put(4, 1); Put(10, 1); Put(1);
            impulseBody = data.size();
            index(0); Put(1, 1); Floats({6,0,0, 0,0,1});
        }
        Put(0); // display
        Put(pmx21 ? 1 : 0);
        if (pmx21) {
            name(U'\u304d');
            rigidBone = data.size();
            index(-1);
            Put(0, 1); Put(0, 2); Put(0, 1);
            Floats({.5f,0,0, 0,0,0, 0,0,0, 1,0,0,0,0}); Put(1, 1);
        }
        Put(0); // joints
        if (pmx21) Put(0); // soft bodies
    }
};

Bytes VmdFixture() {
    Binary out;
    out.Field("Vocaloid Motion Data 0002", 30);
    out.Field("\x82\xa0", 20);
    out.Put(3);
    const auto bone = [&](unsigned frame, float x) {
        out.Field("\x82\xa0", 15);
        out.Put(frame);
        if (frame) out.Floats({x,4,2, 0,0,0.70710678f,0.70710678f});
        else out.Floats({x,0,0, 0,0,0,1});
        // The editor reads byte 0 of each four-byte row in each channel.
        constexpr unsigned linear[] = {20,20,107,107};
        constexpr unsigned curves[4][4] = {{20,0,107,0}, {20,20,107,107},
                                           {20,127,107,127}, {20,20,107,107}};
        for (unsigned channel = 0; channel < 4; ++channel)
            for (unsigned row = 0; row < 4; ++row) {
                out.Put(frame ? curves[channel][row] : linear[row], 2);
                out.Put(frame && !channel && !row ? 3939 : 0, 2);
            }
    };
    bone(3, -99); bone(0, 2); bone(3, 10); // out of order, last key wins
    out.Put(2);
    for (unsigned frame : {0u, 3u}) {
        out.Field("\x82\xa2", 15);
        out.Put(frame);
        out.Floats({frame ? 1.f : 0.f});
    }
    out.Put(0); out.Put(0); out.Put(0); out.Put(0);
    return out.data;
}

Pose Sample(const Model& model, const Motion& motion, double frame) {
    Pose result;
    std::string error;
    if (!Evaluate(model, motion, frame, result, error)) throw std::runtime_error(error);
    Check(result.skin.size() == 2 && result.positions.size() == 3 && result.normals.size() == 3,
          "incomplete pose");
    return result;
}

bool Same(const Pose& a, const Pose& b) {
    return a.skin == b.skin && a.positions == b.positions && a.normals == b.normals;
}

void CheckSamples(const Model& model, const Motion& motion) {
    const auto half = Sample(model, motion, 1.5);
    const float c = std::sqrt(0.5f);
    const auto& root = half.skin[0];
    // At t=.5 the four channels have Bezier values 1/8, 1/2, 7/8, 1/2.
    // The native curve search stops after 12 iterations, within 1/4096 of u.
    Near({root[12],root[13],root[14]}, {3,2,1.75f}, "curve channels", 0.002f);
    Near(half.normals[0], {c,c,0}, "rotated normal");
    Near(half.positions[0], {root[12] + 1.5f*c,2 + 1.5f*c,root[14]}, "morph before skin");
    Near(half.positions[1], {root[12] - c,2 + c,root[14] + 0.375f}, "two-bone skin");
    Near(half.positions[2], {root[12],2,root[14] + 0.25f}, "four-bone skin");

    const auto last = Sample(model, motion, 3);
    Near(last.positions[0], {10,6,2}, "last key");
    Near(last.positions[1], {9,4,2.75f}, "last child");
    Check(Same(last, Sample(model, motion, 30)), "hold last key");
    const auto first = Sample(model, motion, 0);
    Near(first.positions[0], {3,0,0}, "first key");
    Check(Same(first, Sample(model, motion, -1)), "negative author frame");
    Check(Same(half, Sample(model, motion, 1.5)), "seek changed repeated pose");

    Motion late = motion;
    late.bones.front().keys.erase(late.bones.front().keys.begin());
    Near(Sample(model, late, 0).positions[0], {1,0,0}, "implicit rest pose");
    Near(Sample(model, late, 1.5).normals[0], {c,c,0}, "implicit rotation key");

    Pose kept = last;
    std::string error;
    Check(!Evaluate(model, motion, std::numeric_limits<double>::infinity(), kept, error) &&
          !error.empty() && Same(kept, last), "invalid frame changed pose");
}

void CheckMaterials(PmxFixture pmx) {
    Model model;
    std::string error;
    const auto decode = [&] {
        if (!DecodePmx(pmx.data, model, error)) throw std::runtime_error(error);
    };
    decode();
    Check(model.textures == std::vector<std::u32string>{U"\u3042", U"\u3044"} &&
          model.materials.size() == 3, "PMX texture names and material order");
    const auto& empty = model.materials[1];
    const auto& layer = model.materials[2];
    Check(model.materials[0].firstIndex == 0 && model.materials[0].indexCount == 3 &&
          empty.firstIndex == 3 && empty.indexCount == 0 && empty.sharedToon && empty.toonTexture == -1 &&
          layer.firstIndex == 3 && layer.indexCount == 3 && layer.name == U"\u304b",
          "empty material must retain its slot without consuming triangles");
    Check(layer.diffuse == std::array<float, 4>{1,.5f,.25f,.75f} && layer.flags == 0x1f &&
          layer.edgeColor == std::array<float, 4>{.25f,.5f,.75f,.5f} && layer.edgeSize == 1 &&
          layer.specular == Vec3{.1f,.2f,.3f} && layer.ambient == Vec3{.4f,.5f,.6f} && layer.power == 12,
          "PMX opacity, shading and edge channels");
    Check(layer.texture == 1 && layer.sphereTexture == 0 && layer.sphereMode == 2 &&
          !layer.sharedToon && layer.toonTexture == 1, "PMX texture references");
    for (const auto& v : model.vertices) Check(v.materialIndex == 0, "equal edges must retain first owner");
    pmx.data[pmx.firstTexture - 2] = 0;
    pmx.data[pmx.firstTexture - 1] = 0x40; // raise the first edge size from 1 to 2
    decode();
    for (const auto& v : model.vertices) Check(v.materialIndex == 2, "smaller edge owns shared vertex");

    // Keep the vertex and bone sections intact, removing all triangle and material records.
    pmx.data.erase(pmx.data.begin() + pmx.firstIndex, pmx.data.begin() + pmx.materialsEnd);
    pmx.data[pmx.firstIndex - 4] = 0;
    pmx.data.insert(pmx.data.begin() + pmx.firstIndex, 8, 0); // no textures or materials
    decode();
    Check(model.indices.empty() && model.materials.empty() && model.textures.empty(), "empty material table");
}

void CheckMalformedPmx(const PmxFixture& pmx) {
    std::string error;
    Model model;
    model.name = U"kept";
    const auto badModel = [&](const Bytes& data, const char* label) {
        error.clear();
        Check(!DecodePmx(data, model, error) && !error.empty() && model.name == U"kept" &&
              model.vertices.empty() && model.morphs.empty() &&
              model.materials.empty() && model.textures.empty(), label);
    };
    Bytes data = pmx.data;
    data.pop_back(); badModel(data, "truncated PMX");
    data = pmx.data; data[pmx.firstBone] = 2; badModel(data, "invalid skin bone");
    data = pmx.data; data[pmx.firstIndex] = 3; badModel(data, "invalid triangle");
    for (auto pos : {pmx.diffuse + 12, pmx.diffuse + 28, pmx.firstTexture - 8, pmx.firstTexture - 4}) {
        data = pmx.data; data[pos + 2] = 0x80; data[pos + 3] = 0x7f;
        badModel(data, "non-finite material");
    }
    data = pmx.data;
    for (unsigned i = 0; i < data[12]; ++i) data[pmx.firstTexture + i] = 0;
    badModel(data, "missing base texture");
    data = pmx.data; data[pmx.sharedToon] = 10; badModel(data, "shared toon outside bank");
    for (unsigned n : {0u, 2u, 6u}) {
        data = pmx.data; data[pmx.faceCount] = n; badModel(data, "invalid material index range");
    }
    data = pmx.data;
    // Replace the entire signed -1, including sign extension in wider indices.
    for (unsigned i = 0; i < data[14]; ++i) data[pmx.rootParent + i] = i == 0 ? 1 : 0;
    badModel(data, "parent cycle");
    data = pmx.data; data[pmx.groupTarget] = 0; badModel(data, "group cycle");
    if (pmx.impulseBody) {
        data = pmx.data; data[pmx.impulseBody] = 1; badModel(data, "out-of-range impulse body");
        data = pmx.data; data[pmx.impulseBody + data[16]] = 2; badModel(data, "invalid impulse space");
        data = pmx.data;
        const auto end = pmx.impulseBody + data[16] + 25;
        data[end - 1] = 0x7f; data[end - 2] = 0x80;
        badModel(data, "infinite torque");
    }
    data = pmx.data; data[pmx.firstPosition + 3] = 0x7f;
    data[pmx.firstPosition + 2] = 0xc0; badModel(data, "NaN vertex");
    data = pmx.data;
    if (data[9]) data[21] = 0xff; // invalid UTF-8 lead
    else data[22] = 0xd8; // unmatched UTF-16 high surrogate
    badModel(data, "invalid PMX name");
}

void CheckMalformedVmd(const Bytes& vmd) {
    std::string error;
    Motion motion;
    motion.bones.push_back({U"kept", {}});
    const auto badMotion = [&](const Bytes& bytes, const char* label) {
        error.clear();
        Check(!DecodeVmd(bytes, motion, error) && !error.empty() && motion.bones.size() == 1 &&
              motion.bones[0].name == U"kept" && motion.morphs.empty(), label);
    };
    constexpr unsigned first = 54;
    Bytes data = vmd;
    data.pop_back(); badMotion(data, "partial VMD optional count");
    data = vmd; data[first + 1] = 0; badMotion(data, "dangling CP932 lead");
    data = vmd; data[first + 18] = 0x80; badMotion(data, "out-of-range frame");
    data = vmd; data[first + 47] = 128; badMotion(data, "invalid curve byte");
    data = vmd; data[first + 21] = 0x80; data[first + 22] = 0x7f;
    badMotion(data, "infinite bone position");
}

void Write(const fs::path& path, const Bytes& data) {
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
}
} // namespace

int main(int argc, char** argv) try {
    Check(argc == 1 || (argc == 3 && std::string_view(argv[1]) == "--write-fixture"),
          "usage: core_scene_tests [--write-fixture directory]");
    const auto vmd = VmdFixture();
    Motion motion;
    std::string error;
    if (!DecodeVmd(vmd, motion, error)) throw std::runtime_error(error);
    Check(motion.bones.size() == 1 && motion.bones[0].name == U"\u3042" &&
          motion.morphs.size() == 1 && motion.morphs[0].name == U"\u3044", "CP932 tracks");
    const auto& keys = motion.bones[0].keys;
    Check(keys.size() == 2 && keys[0].frame == 0 && keys[0].physics && keys[1].frame == 3 &&
          !keys[1].physics && keys[1].translation[0] == 10, "VMD ordering, duplicate or physics flag");
    CheckMalformedVmd(vmd);
    for (bool pmx21 : {false, true}) for (bool utf8 : {false, true}) for (unsigned width : {1u, 2u, 4u}) {
        const PmxFixture pmx(pmx21, utf8, width);
        Model model;
        if (!DecodePmx(pmx.data, model, error)) throw std::runtime_error(error);
        Check(model.name == U"\u3042" && model.indices == std::vector<std::uint32_t>{0,1,2} &&
              model.bones.size() == 2 && model.bones[0].parent == -1 && model.bones[1].parent == 0,
              "PMX name, triangle or hierarchy");
        Check(model.materials.size() == 1 && model.materials[0].texture == -1 &&
              model.materials[0].sphereTexture == -1 && model.materials[0].sharedToon &&
              model.materials[0].toonTexture == 0 && model.textures.empty(), "shared toon with no texture table");
        CheckMaterials(PmxFixture(pmx21, utf8, width, true));
        CheckSamples(model, motion);
        CheckMalformedPmx(pmx);
        if (pmx21) {
            Check(model.morphs.size() == 4 && model.morphs[3].impulses.size() == 1 &&
                  model.bodies.size() == 1, "missing impulse data");
            const auto& impulse = model.morphs[3].impulses[0];
            Check(impulse.rigid == 0 && impulse.local, "incorrect impulse binding");
            Near(impulse.velocity, {6,0,0}, "linear impulse");
            Near(impulse.torque, {0,0,1}, "angular impulse");
            model.bodies[0].bone = 0;
            Motion push;
            push.morphs.push_back({U"\u3044", {{0, 1}}});
            Pose pose;
            if (!Simulate(model, push, .5, 60, pose, error)) throw std::runtime_error(error);
            Check(std::abs(pose.skin.at(0)[12] - .05f) < 1e-5f, "decoded group impulse");
        }
    }
    if (argc == 3) {
        const fs::path directory(argv[2]);
        fs::create_directories(directory);
        PmxFixture scene(true, true, 2);
        Write(directory / "sample.pmx", scene.data);
        scene.data[scene.rigidBone] = scene.data[scene.rigidBone + 1] = 0;
        Write(directory / "solver.pmx", scene.data);
        Write(directory / "sample.vmd", vmd);
    }
    std::cout << "12 PMX/VMD variants passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "core_scene_tests: " << e.what() << '\n';
    return 1;
}
