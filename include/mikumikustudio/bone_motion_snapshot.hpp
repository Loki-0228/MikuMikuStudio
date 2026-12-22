#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/evaluation_time.hpp"
#include <array>
#include <cstdint>
#include <memory>

namespace mikumikustudio {
class DisplayMotionSnapshot;
// Registered local motion before hierarchy, IK, morphs, layers and physics.
// This is not an evaluated model pose or an MMS_STAGE_ANIMATED scene frame.
struct BoneMotionSample {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    bone_scale::Matrix scale;
    bool physicsDisabled = false;
};
enum class BoneMotionStatus { Ok, InvalidBone, InvalidTime, UnsupportedBone, ExternalParent, InvalidSample };
class BoneMotionSnapshot {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    BoneMotionSnapshot();
public:
    ~BoneMotionSnapshot();
    BoneMotionSnapshot(const BoneMotionSnapshot&) = delete;
    BoneMotionSnapshot& operator=(const BoneMotionSnapshot&) = delete;
    // The caller serializes Capture with model edits at a UI safe point.
    // Copies only reachable keys, scales and reconciled free curves; never
    // current unregistered poses or undo rings. No source address is retained.
    // Invalid data throws invalid_argument, budget exhaustion length_error,
    // allocation failure bad_alloc. No live state is changed on any path.
    // The budget limits retained storage, not peak temporary allocation.
    static std::unique_ptr<BoneMotionSnapshot> Capture(const unsigned char* model,
        std::uint64_t maxRetainedBytes = 64ull * 1024 * 1024);
    std::uint32_t BoneCount() const noexcept;
    std::uint64_t RetainedBytes() const noexcept;
    // Internal read-only borrow for the lifetime of this snapshot. Missing
    // curves return null and clear quaternion. The caller copies data for ABI use.
    const bone_curve::Tracks* FindCurves(int bone, bool& quaternion) const noexcept;
    // Concurrent const reads remain valid after the original model is edited
    // or destroyed. No allocation, live lookup, evaluation cache or writeback.
    // Negative/nonfinite/out-of-range time and unsupported selector-dependent
    // or derived bone types are refused, leaving out untouched. Integer frames
    // retain native direct-seek arithmetic; fractional frames are continuous.
    BoneMotionStatus SampleChannels(int bone, double frame, BoneMotionSample& out) const noexcept;
    // Internal input preparation for an independent, fresh direct-seek pose.
    // display must come from the same model/capture as this motion snapshot.
    // Selector windows affect native interpolation before free-curve overrides.
    // InertTip/CoRotate native tracks leave zero/identity bind-local defaults;
    // registered scale and free curves still apply. Unknown types are refused.
    // This neither resolves external target matrices nor runs IK or physics.
    // A used selector mapping mismatch returns InvalidSample. InertTip/CoRotate
    // skip native selector lookup as well. Failures leave out intact.
    // Concurrent and allocation-free; the original SampleChannels contract is
    // unchanged and still refuses selector-dependent and derived bones.
    BoneMotionStatus PrepareKinematicChannels(int bone, double frame,
        const DisplayMotionSnapshot& display, BoneMotionSample& out) const noexcept;
    // Exact discrete selection for rational scene time; continuous channels
    // still use time.Frame(). The old double entry delegates to this path.
    BoneMotionStatus PrepareKinematicChannelsAt(int bone, const EvaluationTime& time,
        const DisplayMotionSnapshot& display, BoneMotionSample& out) const noexcept;
};
}
#endif
