#include "native_bone_evaluation.hpp"
#include "native_bone_registration.hpp"
#include "mikumikustudio/bone_key_sampling.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../animation/negative_history.hpp"
#include "../model/keyframe_common.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_motion_snapshot.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "../model/seek_rigid_source.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <optional>

namespace mikumikustudio::plugins {
namespace {
struct Pose {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
};
Pose ReadPose(const mdl::BoneRecord& bone) noexcept {
    Pose pose;
    std::memcpy(pose.position.data(), bone.trans, sizeof(bone.trans));
    std::memcpy(pose.rotation.data(), bone.rotQuat, sizeof(bone.rotQuat));
    return pose;
}
Pose KeyPose(const mdl::BoneKey& key) noexcept {
    Pose pose;
    std::memcpy(pose.position.data(), key.position, sizeof(key.position));
    std::memcpy(pose.rotation.data(), key.rotation, sizeof(key.rotation));
    return pose;
}
bool SamePose(const Pose& a, const Pose& b) noexcept {
    return std::memcmp(a.position.data(), b.position.data(), sizeof(a.position)) == 0 &&
        std::memcmp(a.rotation.data(), b.rotation.data(), sizeof(a.rotation)) == 0;
}
bool NativeType(mdl::BoneType type) noexcept {
    return static_cast<std::int8_t>(type) <= static_cast<std::int8_t>(mdl::BoneType::Effector) ||
        type == mdl::BoneType::FixedAxis;
}
using bone_key_sampling::Ease;
using bone_key_sampling::SeekSlerp;
struct Interval {
    unsigned lowerSlot = 0, upperSlot = 0;
    mdl::BoneKey lower{}, upper{};
    std::uint64_t nativeHash = 14695981039346656037ull;
};
bool ReadInterval(const BoneEvaluationView& view, unsigned bone, unsigned boneCount,
    unsigned frame, Interval& interval) noexcept {
    unsigned slot = bone, previous = 0, previousFrame = 0;
    const auto hash = [&](const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        while (size--) { interval.nativeHash ^= *bytes++; interval.nativeHash *= 1099511628211ull; }
    };
    for (std::size_t hop = 0; hop < view.keyCapacity; ++hop) {
        if (slot >= view.keyCapacity || (hop && slot < boneCount)) return false;
        const auto* source = view.key(view.context, slot); if (!source) return false;
        auto key = *source;
        if (key.frame > unsigned(frame_limits::maximum) || key.previous >= view.keyCapacity ||
            (!hop && key.frame) || (hop && (key.previous != previous || key.frame <= previousFrame))) return false;
        if (key.frame <= frame) { interval.lowerSlot = slot; interval.lower = key; }
        else if (!interval.upperSlot) { interval.upperSlot = slot; interval.upper = key; }
        key.allocated = 0; key.reserved[0] = key.reserved[1] = 0;
        hash(&key, sizeof(key));
        const auto scale = view.scale->Key(int(slot)); const auto curve = view.scale->KeyCurve(int(slot));
        hash(scale.v.data(), sizeof(float) * 9); hash(curve.data(), curve.size());
        if (!key.next) return true;
        previous = slot; previousFrame = key.frame; slot = key.next;
    }
    return false;
}
struct BoneSample {
    unsigned index = 0;
    unsigned char dirty = 0, rigid = 0, physics = 0;
    mdl::BoneType type{};
    int selector = -1;
    bool window = false, writePose = false;
    unsigned windowStart = 0, windowEnd = 0;
    mdl::BoneOrderEntry sourceWindow{};
    Pose before, after;
    struct SeekPhysics {
        kfa::BoneSeekPhysics plan;
        std::int32_t sourceArm;
        Pose working;

        Pose SourcePose(const mdl::BoneRecord& bone) const noexcept {
            Pose pose;
            const auto* position = plan.rearm ? bone.ikBackup : bone.ikWorkingPos;
            const auto* rotation = plan.rearm ? bone.ikBackup + 3 : bone.ikWorkingQuat;
            std::memcpy(pose.position.data(), position, sizeof(bone.ikWorkingPos));
            std::memcpy(pose.rotation.data(), rotation, sizeof(bone.ikWorkingQuat));
            return pose;
        }
    };
    std::optional<SeekPhysics> seekPhysics;
    std::optional<Pose> sourceZeroBackup;
};
MmsResult SampleNative(BoneSample& result, const mdl::BoneRecord& bone, const Interval& interval,
    unsigned frame, int physicsMode, const Interval* source) noexcept {
    const auto& lower = interval.lower; const auto& upper = interval.upper;
    const bool terminal = !interval.upperSlot && frame > lower.frame;
    const bool exact = frame == lower.frame;
    bool forceRearm = false;
    if (source && physicsMode == 3) {
        const bool sameArm = source->lowerSlot == interval.lowerSlot && source->upperSlot == interval.upperSlot &&
            source->lower.frame == lower.frame && source->upper.frame == upper.frame &&
            source->lower.physicsDisabled == 0 && source->upper.physicsDisabled == 1;
        forceRearm = !sameArm || !bone.physicsDisabled || static_cast<unsigned>(bone.rigidIdx) > frame;
    }
    const auto physics = kfa::PlanBoneSeekPhysics(bone, lower, interval.upperSlot ? &upper : nullptr,
        exact, physicsMode, forceRearm);
    Pose left = KeyPose(lower);
    if (physics.useWorkingPose || physics.mode != bone.physicsDisabled) {
        if (!source) return MMS_E_NOT_READY;
        result.seekPhysics.emplace(BoneSample::SeekPhysics{physics, bone.rigidIdx, {}});
        if (physics.useWorkingPose) {
            left = result.seekPhysics->SourcePose(bone);
            result.seekPhysics->working = left;
        }
    }
    const auto start = physics.startFrame;
    if (terminal || exact) {
        result.after = left;
        if (terminal && result.window && lower.frame < result.windowStart && result.windowStart <= frame)
            result.after = Pose{};
        return MMS_OK;
    }
    if (!interval.upperSlot || upper.frame <= lower.frame) return MMS_E_ARGUMENT;
    if (result.window) {
        bool snap = false; unsigned reference = 0;
        if (result.windowStart < upper.frame && start < result.windowStart) {
            snap = true; reference = result.windowStart;
        } else if (!(upper.frame < result.windowEnd || start >= result.windowEnd)) {
            snap = true; reference = result.windowEnd;
        }
        if (snap) { result.after = frame >= reference ? KeyPose(upper) : left; return MMS_OK; }
    }
    const float time = float(frame - start) / float(int(upper.frame) - int(start));
    SeekSlerp(left.rotation.data(), upper.rotation, Ease(upper, 3, time), result.after.rotation.data());
    for (unsigned axis = 0; axis < 3; ++axis) {
        const float delta = upper.position[axis] - left.position[axis];
        result.after.position[axis] = delta == 0 ? left.position[axis] :
            float(double(Ease(upper, axis, time)) * delta + double(left.position[axis]));
    }
    return MMS_OK;
}
MmsResult SampleTrack(const mdl::BoneRecord& bone, unsigned index, unsigned boneCount,
    int physicsMode, unsigned frame, const BoneEvaluationView& view, const BoneEvaluationView* physicsSource,
    BoneSample& sample, bone_scale::Matrix& scale) {
    Interval interval;
    if (!ReadInterval(view, index, boneCount, frame, interval)) return MMS_E_ARGUMENT;
    sample.after = ReadPose(bone);
    if (NativeType(bone.type)) {
        if (bone.slotIndex >= 0) {
            if (!view.selectors || std::size_t(bone.slotIndex) >= view.selectorCount) return MMS_E_ARGUMENT;
            const auto& window = view.selectors[bone.slotIndex];
            sample.window = true; sample.windowStart = window.windowStart; sample.windowEnd = window.windowEnd;
        }
        Interval original;
        if (physicsSource && bone.hasRigidBody && physicsMode >= 2) {
            if (!ReadInterval(*physicsSource, index, boneCount, frame, original)) return MMS_E_ARGUMENT;
        } else {
            physicsSource = nullptr;
        }
        if (const auto status = SampleNative(sample, bone, interval, frame, physicsMode,
            physicsSource ? &original : nullptr)) return status;
        sample.writePose = true;
    }
    scale = view.scale->Key(int(interval.lowerSlot));
    if (interval.upperSlot) {
        const float time = float(std::clamp((double(frame) - interval.lower.frame) /
            double(interval.upper.frame - interval.lower.frame), 0.0, 1.0));
        scale = bone_scale::Interpolate(scale, view.scale->Key(int(interval.upperSlot)),
            bone_scale::CurveTime(view.scale->KeyCurve(int(interval.upperSlot)), time));
    }
    sample.writePose |= view.curves->Sample(int(index), frame, interval.nativeHash,
        sample.after.position.data(), sample.after.rotation.data(), scale);
    if (!bone_scale::Valid(scale)) return MMS_E_ARGUMENT;
    if (sample.writePose) {
        for (float value : sample.after.position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        for (float value : sample.after.rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
    }
    return MMS_OK;
}
class Evaluation final : public PreparedHistoryChange {
public:
    MMDApp& app;
    unsigned slot;
    unsigned char* model;
    mdl::BoneRecord* bones;
    unsigned char* dirty;
    void* order;
    const mdl::RigidRecord* rigids;
    unsigned count, orderCount;
    unsigned rigidCount;
    int frame, physicsMode;
    bool published = false;
    std::vector<BoneSample> samples;
    std::vector<kfa::SeekRigidSource> rigidSources;
    bone_scale::Values beforeScale, afterScale;
    std::optional<negative_frames::BoneReplaySource> signedSource;
    Evaluation(MMDApp& owner, unsigned modelSlot) : app(owner), slot(modelSlot), model(app.ModelSlot(slot)),
        bones(mdl::Mdl(model)->boneTable), dirty(mdl::Mdl(model)->bonePhysicsState),
        order(mdl::Mdl(model)->boneOrderTable), rigids(mdl::Mdl(model)->rigidTable), count(mdl::Mdl(model)->boneCount),
        orderCount(mdl::Mdl(model)->boneOrderCount), rigidCount(mdl::Mdl(model)->rigidCount),
        frame(app.CurrentFrame()), physicsMode(app.PlaybackPhysicsMode()),
        beforeScale(bone_scale::PoseValues(model)), afterScale(beforeScale) {}
    bool IsCurrent() const noexcept override {
        if (published || app.ModelSlot(slot) != model || app.CurrentFrame() != frame || app.PlaybackPhysicsMode() != physicsMode)
            return false;
        if (signedSource && !signedSource->IsCurrent()) return false;
        const auto& current = *mdl::Mdl(model);
        if (current.boneTable != bones || current.boneCount != count || current.bonePhysicsState != dirty ||
            current.boneOrderTable != order || current.boneOrderCount != orderCount ||
            (!afterScale.empty() && !bone_scale::HasPoseStorage(model)) || !bone_scale::PoseValuesEqual(model, beforeScale)) return false;
        for (const auto& sample : samples) {
            const auto& bone = bones[sample.index];
            if (dirty[sample.index] != sample.dirty || bone.type != sample.type || bone.hasRigidBody != sample.rigid ||
                bone.physicsDisabled != sample.physics || bone.slotIndex != sample.selector || !SamePose(ReadPose(bone), sample.before)) return false;
            if (sample.window) {
                const auto& window = static_cast<const mdl::BoneOrderEntry*>(order)[sample.selector];
                if (std::memcmp(&window, &sample.sourceWindow, sizeof(window))) return false;
            }
            if (sample.sourceZeroBackup &&
                (std::memcmp(bone.ikBackup, sample.sourceZeroBackup->position.data(), sizeof(bone.ikWorkingPos)) ||
                 std::memcmp(bone.ikBackup + 3, sample.sourceZeroBackup->rotation.data(), sizeof(bone.ikWorkingQuat)))) return false;
            if (const auto& physics = sample.seekPhysics) {
                if (current.rigidTable != rigids || current.rigidCount != rigidCount) return false;
                if (physics->plan.useWorkingPose && (bone.rigidIdx != physics->sourceArm ||
                    !SamePose(physics->SourcePose(bone), physics->working))) return false;
            }
        }
        for (const auto& source : rigidSources)
            if (!source.IsCurrent(rigids[source.slot])) return false;
        return true;
    }
    void Publish() noexcept override {
        if (!IsCurrent()) std::terminate();
        if (!bone_scale::ExchangePoseValues(model, afterScale)) std::terminate();
        for (const auto& sample : samples) {
            auto& bone = bones[sample.index];
            if (sample.seekPhysics) {
                const auto& plan = sample.seekPhysics->plan;
                kfa::ApplyBoneSeekPhysics(model, int(sample.index), bone, plan);
                if (plan.mode != sample.physics || plan.rearm) app.PhysicsResetPending() = 1;
            }
            if (sample.writePose) {
                std::memcpy(bone.trans, sample.after.position.data(), sizeof(bone.trans));
                std::memcpy(bone.rotQuat, sample.after.rotation.data(), sizeof(bone.rotQuat));
            }
        }
        published = true;
    }
};
}
std::uint64_t BoneDeletionEvaluationStorageBytes(std::size_t count, unsigned rigidCount) noexcept {
    try {
        model_delete_budget::Bytes bytes;
        bytes.Add(sizeof(Evaluation));
        bytes.Array<BoneSample>(count);
        bytes.Array<unsigned>(count);
        bytes.Array<kfa::SeekRigidSource>(rigidCount);
        return bytes.value;
    }catch(...){return UINT64_MAX;}
}
MmsResult SampleBoneEvaluation(const mdl::BoneRecord& bone, unsigned index,
    unsigned boneCount, int physicsMode, int sampleFrame, const BoneEvaluationView& view,
    BoneEvaluationSample& out, const BoneEvaluationView* physicsSource) noexcept {
    if (!view.key || !view.scale || !view.curves || view.keyCapacity > std::size_t(INT32_MAX) ||
        boneCount > view.keyCapacity || index >= boneCount || sampleFrame < 0 || sampleFrame > frame_limits::maximum)
        return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        BoneSample sample;
        BoneEvaluationSample result;
        if (auto status = SampleTrack(bone, index, boneCount, physicsMode, unsigned(sampleFrame), view,
            physicsSource, sample, result.scale)) return status;
        result.position = sample.after.position; result.rotation = sample.after.rotation;
        result.writePose = sample.writePose;
        out = result;
        return MMS_OK;
    });
}
MmsResult PrepareBoneEvaluation(MMDApp& app, unsigned slot, const std::vector<unsigned>& affected,
    const BoneEvaluationView& view, std::unique_ptr<PreparedHistoryChange>& out,
    const BoneEvaluationView* frameLineSource, const BoneEvaluationView* physicsSource) noexcept {
    out.reset();
    const int frame = app.CurrentFrame();
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || !view.key || !view.scale || !view.curves ||
        view.keyCapacity > std::size_t(INT32_MAX) || frame < frame_limits::minimum || frame > frame_limits::maximum ||
        (frame < 0 && !frameLineSource) || (physicsSource && (!physicsSource->key ||
            !physicsSource->scale || physicsSource->keyCapacity > std::size_t(INT32_MAX)))) return MMS_E_ARGUMENT;
    const auto& model = *mdl::Mdl(app.ModelSlot(slot));
    if (!model.boneTable || !model.bonePhysicsState || model.boneCount > view.keyCapacity ||
        (physicsSource && model.boneCount > physicsSource->keyCapacity)) return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        auto candidate = std::make_unique<Evaluation>(app, slot);
        if (frame < 0) candidate->signedSource.emplace(app);
        auto indices = affected;
        std::sort(indices.begin(), indices.end());
        indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
        candidate->samples.reserve(indices.size());
        for (auto index : indices) {
            if (index >= model.boneCount) return MMS_E_ARGUMENT;
            const auto& bone = model.boneTable[index];
            BoneSample sample; sample.index = index; sample.dirty = model.bonePhysicsState[index];
            sample.rigid = bone.hasRigidBody; sample.physics = bone.physicsDisabled;
            sample.type = bone.type; sample.selector = bone.slotIndex; sample.before = sample.after = ReadPose(bone);
            if (!sample.dirty) {
                auto target = view;
                if (NativeType(bone.type)) {
                    if (sample.selector >= 0) {
                        if (!candidate->order || unsigned(sample.selector) >= candidate->orderCount) return MMS_E_ARGUMENT;
                        sample.sourceWindow = static_cast<const mdl::BoneOrderEntry*>(candidate->order)[sample.selector];
                        if (view.selectors && view.selectorCount != candidate->orderCount) return MMS_E_ARGUMENT;
                        if (!target.selectors) {
                            target.selectors = static_cast<const mdl::BoneOrderEntry*>(candidate->order);
                            target.selectorCount = candidate->orderCount;
                        }
                        sample.window = true;
                    }
                }
                BoneEvaluationSample result;
                if (auto status = SampleTrack(bone, index, model.boneCount, candidate->physicsMode,
                    unsigned((std::max)(frame, 0)), target, physicsSource, sample, result.scale)) return status;
                result.position = sample.after.position; result.rotation = sample.after.rotation;
                result.writePose = sample.writePose;
                sample.writePose = false;
                if (sample.seekPhysics && model.rigidCount && !model.rigidTable) return MMS_E_NOT_READY;
                bool update = true;
                if (candidate->signedSource) {
                    auto source = *frameLineSource;
                    // These samples hit the exact zero keys for the same selector.
                    source.selectors = target.selectors;
                    source.selectorCount = target.selectorCount;
                    BoneSample sourceSample;
                    BoneMotionSample registered;
                    if (const auto status = SampleTrack(bone, index, model.boneCount, candidate->physicsMode,
                        0, source, physicsSource, sourceSample, registered.scale)) return status;
                    if (sourceSample.seekPhysics && sourceSample.seekPhysics->plan.useWorkingPose)
                        sample.sourceZeroBackup = sourceSample.seekPhysics->working;
                    registered.position = sourceSample.after.position;
                    registered.rotation = sourceSample.after.rotation;
                    BoneMotionSample retimed{result.position, result.rotation, result.scale};
                    bool signedRows = false;
                    if (!candidate->signedSource->Sample(candidate->model, index, frame, registered, signedRows) ||
                        !candidate->signedSource->Sample(candidate->model, index, frame, retimed, signedRows))
                        return MMS_E_ARGUMENT;
                    update = SamePose(sample.before, {registered.position, registered.rotation}) &&
                        bone_scale::Pose(candidate->model, int(index)) == registered.scale;
                    result.position = retimed.position;
                    result.rotation = retimed.rotation;
                    result.scale = retimed.scale;
                    result.writePose |= signedRows;
                    if (!update) sample.seekPhysics.reset();
                }
                if (update) {
                    sample.after.position = result.position;
                    sample.after.rotation = result.rotation;
                    sample.writePose = result.writePose;
                    if (bone_scale::Identity(result.scale)) candidate->afterScale.erase(int(index));
                    else candidate->afterScale[int(index)] = result.scale;
                }
            }
            candidate->samples.push_back(sample);
        }
        if (std::any_of(candidate->samples.begin(), candidate->samples.end(), [](const BoneSample& sample) {
            return sample.seekPhysics && sample.seekPhysics->plan.mode != sample.physics;
        })) {
            candidate->rigidSources.reserve(candidate->rigidCount);
            for (unsigned i = 0; i < candidate->rigidCount; ++i) {
                const auto& rigid = candidate->rigids[i];
                const auto body = static_cast<btRigidBody*>(rigid.body);
                candidate->rigidSources.push_back({i, body, rigid.boneIndex, body ? body->getCollisionFlags() : 0,
                    rigid.mode, rigid.staticFlag, rigid.kinematicFlag});
            }
        }
        if (!candidate->afterScale.empty() && !bone_scale::HasPoseStorage(candidate->model)) return MMS_E_NOT_READY;
        if (!candidate->IsCurrent()) return MMS_E_STALE;
        out = std::move(candidate); return MMS_OK;
    });
}
}
#endif
