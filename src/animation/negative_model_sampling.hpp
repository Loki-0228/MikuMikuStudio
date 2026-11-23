#pragma once

#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <cstdint>
#include <memory>

namespace mikumikustudio {
class MMDApp;
struct BoneMotionSample;
struct DisplaySelectorSample;

namespace negative_frames {
// Owned overlay for one model. Capture is a UI-thread operation. After capture,
// samples are immutable and need no live scene, model, or key store.
class ModelSamplingState final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    ModelSamplingState();
public:
    ~ModelSamplingState();
    // A model with no current negative keys has no overlay. Invalid rows and
    // budget failures throw before a source is published.
    static std::unique_ptr<ModelSamplingState> Capture(const MMDApp&, const unsigned char* model,
        std::uint64_t maxRetainedBytes);
    std::uint64_t RetainedBytes() const noexcept;

    // The input/output starts at the frozen frame-zero baseline. It survives
    // if a row is absent or sampling fails. Bone physics and selector windows
    // keep their baseline values, matching the ordinary negative seek.
    bool SampleBone(int index, double frame, BoneMotionSample& inOut) const noexcept;
    bool SampleMorph(int index, double frame, float& inOut) const noexcept;
    void SampleIk(int index, double frame, std::uint8_t& inOut) const noexcept;
    void SampleVisibility(double frame, std::uint8_t& inOut) const noexcept;
    void SampleSelector(int index, double frame, DisplaySelectorSample& inOut) const noexcept;
    // The scene validates targets against the same captured model set, even
    // when a target is reachable only at a negative key.
    bool ParentTargetsValid(void* context, bool (*validate)(void*, int, int)) const;
};
}
}
#endif
