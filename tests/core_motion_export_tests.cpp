#include "core/motion_export.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <algorithm>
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

constexpr BoneKey enabled{
    12, {1.25f, -2.f, 3.f}, {0, 0, .70710677f, .70710677f},
    {1, 2, 0x63, 0x0f, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 127}, true
};
constexpr BoneKey disabled{
    3, {-1, 2, 5}, {1, 0, 0, 0},
    {127, 20, 21, 22, 5, 4, 3, 2, 0, 10, 44, 12, 19, 50, 16, 17}, false
};

Motion Example() {
    Motion motion;
    motion.bones.push_back({U"\u3042", {enabled, disabled}});
    motion.bones.push_back({U"unused", {}});
    motion.bones.push_back({std::u32string(7, U'\u3044') + U"X", {disabled}});
    motion.morphs.push_back({U"smile", {{3, .5f}}});
    motion.ik.push_back({U"arm", {{0, false}}});
    return motion;
}

void SameKey(const BoneKey& a, const BoneKey& b) {
    Check(a.frame == b.frame && a.translation == b.translation && a.rotation == b.rotation &&
          a.interpolation == b.interpolation && a.physics == b.physics, "Changed bone key");
}

void TestExport() {
    const auto motion = Example();
    const std::u32string model(10, U'\u3042'); // exact 20-byte CP932 field
    Bytes bytes{1, 2, 3};
    std::string error = "stale error";
    Check(EncodeBoneVmd(model, motion, bytes, error), error);
    Check(error.empty() && bytes.size() == 54 + 3 * 111 + 20, "Unexpected VMD length or error");
    const char signature[30] = "Vocaloid Motion Data 0002";
    Check(!std::memcmp(bytes.data(), signature, 30), "Incorrect VMD signature");
    for (unsigned i = 30; i < 50; i += 2)
        Check(bytes[i] == 0x82 && bytes[i + 1] == 0xa0, "Incorrect CP932 model");
    Check(bytes[50] == 3 && !bytes[51] && !bytes[52] && !bytes[53], "Key count");
    Check(bytes[54] == 0x82 && bytes[55] == 0xa0 && bytes[56] == 0, "CP932 padding");
    Check(bytes[54 + 2 * 111 + 14] == 'X', "Truncated 15-byte bone name");
    Check(std::all_of(bytes.end() - 20, bytes.end(), [](auto b) { return b == 0; }),
          "Non-bone sections must be empty");
    const auto* curves = bytes.data() + 54 + 47;
    for (unsigned lane = 0; lane < 4; ++lane)
        for (unsigned row = 0; row < 4; ++row)
            Check(curves[lane * 16 + row * 4] == enabled.interpolation[row * 4 + lane],
                  "Transposed VMD control table");
    Check(curves[2] != 0x63 || curves[3] != 0x0f, "Enabled key collided with physics marker");
    Check(curves[111 + 2] == 0x63 && curves[111 + 3] == 0x0f, "Missing physics marker");

    Motion decoded;
    Check(DecodeVmd(bytes, decoded, error), error);
    Check(decoded.bones.size() == 2 && decoded.ik.empty() && decoded.morphs.empty(), "Wrong tracks");
    Check(decoded.bones[0].name == motion.bones[0].name && decoded.bones[0].keys.size() == 2 &&
          decoded.bones[1].name == motion.bones[2].name && decoded.bones[1].keys.size() == 1,
          "Wrong bone names or counts");
    SameKey(decoded.bones[0].keys[0], disabled);
    SameKey(decoded.bones[0].keys[1], enabled);
    SameKey(decoded.bones[1].keys[0], disabled);
    SameKey(motion.bones[0].keys[0], enabled);
    Bytes repeated;
    Check(EncodeBoneVmd(model, motion, repeated, error) && repeated == bytes, "Non-deterministic output");
    Check(EncodeBoneVmd(U"", motion, repeated, error), "Unnamed PMX model");
    Check(DecodeVmd(repeated, decoded, error), error);
}

void TestFailures() {
    const Bytes original{0x44, 0x88, 0xcc};
    auto output = original;
    const auto reject = [&](const std::u32string& model, const Motion& motion) {
        std::string error;
        Check(!EncodeBoneVmd(model, motion, output, error) && !error.empty(), "Accepted invalid motion");
        Check(output == original, "Failed export changed output");
    };
    reject(U"model", {});
    auto motion = Example();
    reject(U"\u30ab\u30e1\u30e9\u30fb\u7167\u660e", motion);
    reject(std::u32string(10, U'\u3042') + U"X", motion);
    reject(U"\U0001f600", motion);
    const std::u32string invalid[] = {
        U"", U"line\nbreak", U"line\rbreak", std::u32string(U"a\0b", 3),
        std::u32string(8, U'\u3042'), std::u32string(16, U'a'), U"\U0001f600",
        std::u32string(1, char32_t(0xd800)), U"\u00a5", motion.bones.front().name
    };
    for (const auto& name : invalid) {
        motion.bones.back().name = name;
        reject(U"model", motion);
    }
    motion = Example();
    motion.bones[0].keys.push_back(enabled);
    reject(U"model", motion);
    for (unsigned i = 0; i < 4; ++i) {
        motion = Example();
        auto& key = motion.bones.back().keys[0];
        if (i == 0) key.frame = frame_limits::maximum + 1u;
        if (i == 1) key.interpolation.back() = 128;
        if (i == 2) key.translation[0] = std::numeric_limits<float>::quiet_NaN();
        if (i == 3) key.rotation[3] = std::numeric_limits<float>::infinity();
        reject(U"model", motion);
    }
}
} // namespace

int main() try {
    TestExport();
    TestFailures();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
