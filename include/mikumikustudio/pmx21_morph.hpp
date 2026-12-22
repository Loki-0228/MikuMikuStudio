#pragma once

#include "mikumikustudio/subrecord_layout.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/morph_links.hpp"
#include <cmath>
#include <vector>

namespace mikumikustudio::pmx21 {

struct Impulse {
    std::int32_t rigid;
    std::uint8_t local;
    float velocity[3];
    float torque[3];

    bool ResetsMotion() const noexcept {
        const auto zeroLength = [](const float (&v)[3]) {
            return v[0]*v[0] + v[1]*v[1] + v[2]*v[2] == 0.0f;
        };
        return zeroLength(velocity) && zeroLength(torque);
    }
};

struct ImpulseApplication {
    Impulse entry;
    float weight;
};

// PmxEditor TransformMorphing resolves flips before applying ordinary/group
// morphs. A selected entry replaces its target value; it is not a group sum.
// Work on a copy so previewing a flip never overwrites animation keys/sliders.
class MorphWeights {
    std::vector<float> values_;
public:
    MorphWeights(const mdl::MorphRecord* morphs, int count) {
#if !MMD_ORIGINAL_PROFILE
        if (!morphs || count <= 0) return;
        bool flips = false;
        for (int i = 0; i < count; ++i) flips |= morphs[i].type == 9;
        if (!flips) return;
        values_.reserve(count);
        for (int i = 0; i < count; ++i) values_.push_back(morphs[i].value);
        ResolveFlipWeights(values_.data(), count,
            [&](int i) {
                const auto& morph = morphs[i];
                const bool linked = morph.type == 0 || morph.type == 9;
                return MorphLinks{morph.type, linked && morph.groupEntries ? morph.groupCount : 0};
            },
            [&](int i, int j) { return morphs[i].groupEntries[j]; });
#endif
    }
    float Get(int index, float value) const { return values_.empty() ? value : values_[index]; }
};

} // namespace mikumikustudio::pmx21
