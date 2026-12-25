#include "native_bone_registration.hpp"
#include "../animation/negative_selection.hpp"
#include "../animation/negative_rate.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "native_key_move_source.hpp"
#include "native_key_selection.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "native_bone_evaluation.hpp"
#include "native_center_offset.hpp"
#include "native_model_multiply.hpp"
#include "native_display_keys.hpp"
#include "native_range_scale.hpp"
#include "native_model_paste.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "native_history_commands.hpp"
#include "scene_object_history.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bone_pose_safety.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/interpolation_link.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "../window/interpolation_link_state.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mikumikustudio::plugins {
namespace {
bool ValidateTailCursorStorage(MMDApp&,unsigned) noexcept;
struct KeyPatch {
    unsigned slot;
    mdl::BoneKey before{}, after{};
    bool data = false;
    bool writeMark = false;
};
// A frame-only move changes exactly one word. Keep the payload once, with
// the destination frame ready for sampling, and swap frames on publication.
// For removed slots keep the original payload and reconstruct the empty slot.
struct TimelineKey {
    unsigned slot;
    mdl::BoneKey key;
    union {
        unsigned sourceFrame;
        // Smoothing a neighbour can change its controls before that slot
        // is itself removed in native slot order.
        unsigned char removedInterpolation[16];
    };

    mdl::BoneKey Removed() const noexcept {
        auto empty = key;
        std::memcpy(empty.interpolation, removedInterpolation, sizeof(empty.interpolation));
        empty.frame = empty.previous = empty.next = empty.allocated = 0;
        empty.position[0] = empty.position[1] = empty.position[2] = 0;
        empty.rotation[0] = empty.rotation[1] = empty.rotation[2] = 0;
        empty.rotation[3] = 1;
        return empty;
    }
    mdl::BoneKey Source(bool moving, bool forward) const noexcept {
        if (!moving) return forward ? key : Removed();
        auto current = key;
        current.frame = sourceFrame;
        return current;
    }
};
struct FlagPatch { unsigned slot; unsigned char before; };
struct TailCursor { unsigned bone; std::uint32_t before; unsigned char active; };
struct PoseValue { float position[3], rotation[4]; unsigned char dirty; };
struct PosePatch {
    unsigned bone;
    PoseValue before{}, after{};
    bone_scale::Matrix sourceScale;
    unsigned fields = 0;
    unsigned char physics;
    bool keyOnlyRedo = false;
};
struct BoneRule {
    unsigned bone;
    mdl::BoneType type;
    std::uint16_t flags;
    unsigned char hasRigidBody;
    int tailBone;
    float position[3], axis[3];
};
constexpr unsigned Rotation = 8, Dirty = 16;
PoseValue ReadPose(const mdl::ModelRecord& model, unsigned bone) {
    PoseValue value{};
    std::memcpy(value.position, model.boneTable[bone].trans, sizeof(value.position));
    std::memcpy(value.rotation, model.boneTable[bone].rotQuat, sizeof(value.rotation));
    value.dirty = model.bonePhysicsState[bone]; return value;
}
bool SamePose(const PoseValue& a, const PoseValue& b, unsigned fields) noexcept {
    for (unsigned axis = 0; axis < 3; ++axis)
        if ((fields & (1u << axis)) && std::memcmp(&a.position[axis], &b.position[axis], sizeof(float))) return false;
    return (!(fields & Rotation) || !std::memcmp(a.rotation, b.rotation, sizeof(a.rotation))) &&
        (!(fields & Dirty) || a.dirty == b.dirty);
}
bool SameKeyData(mdl::BoneKey a, mdl::BoneKey b) noexcept {
    a.allocated = b.allocated = 0; return !std::memcmp(&a, &b, sizeof(a));
}
bool SameCurveKeyData(mdl::BoneKey a, mdl::BoneKey b) noexcept {
    a.allocated = b.allocated = 0;
    a.reserved[0] = a.reserved[1] = b.reserved[0] = b.reserved[1] = 0;
    return !std::memcmp(&a, &b, sizeof(a));
}
void AddBytes(std::uint64_t& total, std::uint64_t amount) noexcept {
    total = amount > UINT64_MAX - total ? UINT64_MAX : total + amount;
}
struct RegistrationChange final : BoneKeyDeletion, std::enable_shared_from_this<RegistrationChange> {
    MMDApp& app;
    unsigned slot;
    unsigned char* model;
    std::shared_ptr<RetainedSceneObject> lifetime;
    mdl::BoneRecord* bones;
    unsigned count;
    std::uint64_t poolIdentity;
    mdl::MorphKey* morphPool;
    mdl::DisplayKey* displayPool;
    std::uint64_t morphIdentity, displayIdentity;
    std::size_t morphCapacity, displayCapacity;
    std::vector<KeyPatch> keys;
    std::vector<TimelineKey> timelineKeys;
    bool timelineForward = true;
    std::vector<unsigned> keyDependencies;
    std::vector<mdl::BoneKey> planningDependencies;
    struct PayloadOwner { unsigned bone, patch; };
    std::vector<PayloadOwner> ownersBefore, ownersAfter;
    std::optional<std::size_t> frameLineSourceKeyCount;
    std::vector<unsigned> evaluationBones;
    std::vector<TailCursor> tailCursors;
    std::uint32_t* tailCursorTable=nullptr;
    unsigned char* tailActiveTable=nullptr;
    int tailInitialFrame=0;
    std::shared_ptr<DisplayKeyDeletion> display;
    std::vector<int> displaySelectors;
    std::vector<BoneRule> rules;
    std::vector<std::array<char, 20>> pasteNames;
    std::vector<PosePatch> poses;
    int ordinaryRegistrationFrame = -1;
    std::vector<FlagPatch> morphFlags, displayFlags;
    std::unique_ptr<bone_curve::AuthoringState> curveBefore, curveAfter;
    bone_scale::AuthoringState scaleBefore, scaleAfter;
    std::uint32_t maxBefore, maxAfter, lastBefore, lastAfter;
    int searchBefore, searchAfter;
    bool scaleChanged = false, curvesChanged = false;
    bool observeAuthoring = false;
    bool publishMetadata = true;
    bool publishGlobalMaximum = true;
    bool preserveKeyMarks = false;
    bool positiveRateOnly = false;
    bool publishOccupancyMarks = false;
    bool useSeekPhysics = false;
    bool resetPhysics = true;
    bool RequiresPhysicsReset() const noexcept override { return resetPhysics; }
    bool published = false;
    bool deletionRecord = false,moving = false;
    bool signedRangeEdit = false;
    bool batchMotionRange = false;
    bool allowNegativePlayhead = false;
    std::optional<legacy_undo::Receipt> ordinaryMotionCursor;
    std::vector<unsigned char> moveMarks;
    unsigned char rulePhysicsMode = 0;
    void VisitRetainedModels(void* context,ModelDeletionOwnerVisitor visit) const override {
        visit(context,lifetime);
        if(display)display->VisitRetainedModels(context,visit);
    }
    RegistrationChange(MMDApp& a, unsigned s)
        : app(a), slot(s), model(a.ModelSlot(s)), lifetime(RetainSceneObject(a, MMS_OBJECT_MODEL, s)),
          bones(mdl::Mdl(model)->boneTable), count(mdl::Mdl(model)->boneCount),
          poolIdentity(mdl::BoneKeyPoolIdentity(mdl::Mdl(model)->boneKeys)),
          morphPool(mdl::Mdl(model)->morphKeys), displayPool(mdl::Mdl(model)->displayKeys),
          morphIdentity(mdl::MorphKeyPoolIdentity(morphPool)), displayIdentity(mdl::KeyPoolIdentity(displayPool)),
          morphCapacity(mdl::MorphKeyCapacity(morphPool)), displayCapacity(mdl::KeyPoolCapacity(displayPool)),
          maxBefore(mdl::Mdl(model)->maxFrame), maxAfter(maxBefore),
          lastBefore(a.state.lastRegisteredFrame), lastAfter(lastBefore),
          searchBefore(mdl::Mdl(model)->searchCursor), searchAfter(searchBefore) {}
    bool Present() const noexcept {
        return lifetime->Present() && app.ModelSlot(slot) == model && SceneObjectPresent(model, lifetime->Id());
    }
    bool MatchesCurrentTimeline() const noexcept override { return MatchesOrdinaryMotion(); }
    bool MatchesOrdinaryMotion() const noexcept {
        return !ordinaryMotionCursor || (!app.CameraMode() && app.SelectedModelSlot() == slot &&
            app.ModelSlot(slot) == model && legacy_undo::Matches(*mdl::Mdl(model), *ordinaryMotionCursor));
    }
    bool Structure() const noexcept {
        if (!Present()) return false;
        if (positiveRateOnly && !published && negative_frames::HasSelectedInterpolationKey(app, model)) return false;
        const auto& m = *mdl::Mdl(model);
        if (m.boneTable != bones || m.boneCount != count || !m.bonePhysicsState ||
            mdl::BoneKeyPoolIdentity(m.boneKeys) != poolIdentity) return false;
        if(moving&&!published) {
            if(mdl::BoneKeyCapacity(m.boneKeys)!=moveMarks.size())return false;
            for(std::size_t i=0;i<moveMarks.size();++i)if(m.boneKeys[i].allocated!=moveMarks[i])return false;
        }
        if(!tailCursors.empty()&&(m.boneKeyCursors!=tailCursorTable||m.boneTrackActive!=tailActiveTable||!ValidateTailCursorStorage(app,slot)))return false;
        for (std::size_t index = 0; index < displaySelectors.size(); ++index)
            if (bones[index].slotIndex != displaySelectors[index]) return false;
        if (!rules.empty() && m.physicsMode != rulePhysicsMode) return false;
        for (std::size_t index = 0; index < pasteNames.size(); ++index)
            if (std::memcmp(bones[index].name, pasteNames[index].data(), pasteNames[index].size())) return false;
        for (const auto& rule : rules) {
            const auto& bone = bones[rule.bone];
            if (bone.type != rule.type || bone.flags != rule.flags || bone.hasRigidBody != rule.hasRigidBody ||
                bone.tailBone != rule.tailBone || std::memcmp(bone.position, rule.position, sizeof(rule.position)) ||
                std::memcmp(bone.axis, rule.axis, sizeof(rule.axis))) return false;
        }
        if (!morphFlags.empty() && (morphIdentity ? mdl::MorphKeyPoolIdentity(m.morphKeys) != morphIdentity ||
            mdl::MorphKeyCapacity(m.morphKeys) < morphCapacity :
            m.morphKeys != morphPool || mdl::MorphKeyCapacity(m.morphKeys) != morphCapacity)) return false;
        if (!displayFlags.empty() && (displayIdentity ? mdl::KeyPoolIdentity(m.displayKeys) != displayIdentity ||
            mdl::KeyPoolCapacity(m.displayKeys) < displayCapacity :
            m.displayKeys != displayPool || mdl::KeyPoolCapacity(m.displayKeys) != displayCapacity)) return false;
        for (const auto& p : poses) if (bones[p.bone].physicsDisabled != p.physics) return false;
        return true;
    }
    // A terminal type-2 redo restores the track without consuming the
    // current edit mark a second time. Intermediate nodes must restore the
    // original result since a later step can depend on that exact pose.
    bool RedoKeysOnly(bool forward) const noexcept {
        if (!forward || !published || ordinaryRegistrationFrame < 0 ||
            app.CurrentFrame() != ordinaryRegistrationFrame) return false;
        auto* history = NativeHistory(&app);
        return history && history->RedoCount() == 1;
    }
    // A suffix can move intact between roots. Check its actual reachability,
    // visiting each affected prefix at most once in source-frame order.
    bool PayloadOwnersCurrent(const mdl::ModelRecord& m, std::size_t capacity, bool forward) const noexcept {
        unsigned bone = UINT32_MAX, cursor = 0;
        for (const auto& owner : forward ? ownersBefore : ownersAfter) {
            if (bone != owner.bone) {
                bone = cursor = owner.bone;
                if (cursor >= capacity || m.boneKeys[cursor].frame) return false;
            }
            const auto slot = keys[owner.patch].slot;
            while (cursor != slot) {
                const auto& key = m.boneKeys[cursor];
                const auto next = key.next;
                if (next < count || next >= capacity || m.boneKeys[next].previous != cursor ||
                    m.boneKeys[next].frame <= key.frame) return false;
                cursor = next;
            }
        }
        return true;
    }
    bool FrameLineSourceCurrent(const mdl::ModelRecord& m, std::size_t capacity) const noexcept {
        if (published || !frameLineSourceKeyCount) return true;
        if (capacity < count) return false;
        // The already occupied rows are checked individually. A count also
        // detects new rows, including an unlinked key in a previously empty slot.
        const auto occupied = std::count_if(m.boneKeys + count, m.boneKeys + capacity,
            [](const mdl::BoneKey& key) { return key.frame != 0; });
        return std::size_t(occupied) == *frameLineSourceKeyCount;
    }
    struct Candidate final : PreparedBoneKeyDeletion {
        std::shared_ptr<RegistrationChange> source;
        bool forward;
        std::unique_ptr<mdl::BoneKeyPoolGrowth> growth;
        // Keep the reversible reservation alive through both signed halves.
        // It must precede authoring guards that otherwise freeze absence.
        std::unique_ptr<bone_scale::PoseStorageLease> signedPoseStorage;
        std::unique_ptr<bone_scale::AuthoringRestore> scale;
        std::unique_ptr<bone_curve::AuthoringRestore> curves;
        std::unique_ptr<PreparedHistoryChange> evaluation;
        std::vector<unsigned char> currentMarks;
        std::vector<mdl::BoneKey> dependencyKeys;
        std::vector<PoseValue> currentPoses;
        std::vector<bone_scale::Matrix> currentScales;
        std::vector<unsigned char> currentMorph, currentDisplay;
        std::vector<std::uint32_t> currentTailCursors,targetTailCursors;
        std::vector<unsigned char> currentTailActive,targetTailActive;
        int tailFrame=0;
        unsigned char* dirty;
        mdl::MorphKey* morphs;
        mdl::DisplayKey* displays;
        std::size_t morphCapacity, displayCapacity;
        std::uint32_t currentMax, currentLast;
        int currentSearch;
        bool signedPreparation=false, deferPose=false, consumed=false, keyOnlyRedo=false;
        int sourceFrame=0, sourcePhysics=0;
        unsigned char sourceModelPhysics=0;
        std::uint64_t sourceGeneration=0;
        mdl::BoneOrderEntry* sourceOrder=nullptr;
        unsigned sourceOrderCount=0;
        struct SourceBone {
            unsigned bone; mdl::BoneType type; unsigned char rigid, physics; int selector;
            PoseValue pose; bone_scale::Matrix scale;
        };
        std::vector<SourceBone> signedBones;
        std::vector<mdl::BoneOrderEntry> sourceSelectors;
        std::vector<BoneDeletionTarget> zeroTargets;
        struct Parent {
            unsigned slot; unsigned char* model; mdl::BoneRecord* bones; unsigned count;
            std::uint64_t generation; std::shared_ptr<RetainedSceneObject> owner;
            bool Current(MMDApp& app) const noexcept {
                MmsObjectRef identity{};
                return owner->Present() && app.ModelSlot(slot)==model && SceneObjectPresent(model,owner->Id()) &&
                    FindSceneObjectIdentity(model,identity) && identity.generation==generation &&
                    mdl::Mdl(model)->boneTable==bones && mdl::Mdl(model)->boneCount==count;
            }
        };
        std::vector<Parent> parents;
        void VisitRetainedModels(void* context,ModelDeletionOwnerVisitor visit) const override {
            source->VisitRetainedModels(context,visit);
            for(const auto& parent:parents)visit(context,parent.owner);
        }
        const std::vector<BoneDeletionTarget>& ZeroTargets() const noexcept override { return zeroTargets; }
        Candidate(std::shared_ptr<RegistrationChange> s, bool f) : source(std::move(s)), forward(f) {}
        bool IsCurrent() const noexcept override {
            if (signedPreparation && consumed) return false;
            if (signedPoseStorage && !signedPoseStorage->IsCurrent()) return false;
            if (!source->MatchesOrdinaryMotion() || !source->Structure() || !growth || !growth->IsCurrent()) return false;
            if (keyOnlyRedo != source->RedoKeysOnly(forward)) return false;
            const auto& m = *mdl::Mdl(source->model);
            if(signedPreparation) {
                MmsObjectRef identity{};
                if(source->app.CurrentFrame()!=sourceFrame || source->app.PlaybackPhysicsMode()!=sourcePhysics ||
                    m.physicsMode!=sourceModelPhysics || m.bonePhysicsState!=dirty ||
                    !FindSceneObjectIdentity(source->model,identity) || identity.generation!=sourceGeneration ||
                    m.boneOrderTable!=sourceOrder || m.boneOrderCount!=sourceOrderCount)return false;
                if(!sourceSelectors.empty() && std::memcmp(sourceOrder,sourceSelectors.data(),sourceSelectors.size()*sizeof(mdl::BoneOrderEntry)))return false;
                for(const auto& bone:signedBones)if(m.boneTable[bone.bone].type!=bone.type ||
                    m.boneTable[bone.bone].hasRigidBody!=bone.rigid || m.boneTable[bone.bone].physicsDisabled!=bone.physics ||
                    m.boneTable[bone.bone].slotIndex!=bone.selector ||
                    !SamePose(ReadPose(m,bone.bone),bone.pose,7|Rotation|Dirty) ||
                    bone_scale::Pose(source->model,int(bone.bone))!=bone.scale)return false;
                for(const auto& parent:parents)if(!parent.Current(source->app))return false;
            }
            if (m.bonePhysicsState != dirty || m.morphKeys != morphs || m.displayKeys != displays ||
                mdl::MorphKeyCapacity(morphs) != morphCapacity || mdl::KeyPoolCapacity(displays) != displayCapacity ||
                (source->publishMetadata && (m.maxFrame != currentMax || m.searchCursor != currentSearch ||
                (source->publishGlobalMaximum && source->app.state.lastRegisteredFrame != currentLast)))) return false;
            const auto capacity = mdl::BoneKeyCapacity(m.boneKeys);
            if (!source->FrameLineSourceCurrent(m, capacity) ||
                !source->PayloadOwnersCurrent(m, capacity, forward)) return false;
            if(!source->tailCursors.empty()&&source->app.CurrentFrame()!=tailFrame)return false;
            for(std::size_t n=0;n<source->tailCursors.size();++n){const auto bone=source->tailCursors[n].bone;
                if((source->tailCursorTable&&source->tailCursorTable[bone]!=currentTailCursors[n])||
                    (source->tailActiveTable&&source->tailActiveTable[bone]!=currentTailActive[n]))return false;}
            for (std::size_t n = 0; n < source->keys.size(); ++n) {
                const auto& patch = source->keys[n];
                const auto live = patch.slot < capacity ? m.boneKeys[patch.slot] : mdl::BoneKey{};
                if (live.allocated != currentMarks[n] ||
                    (patch.data && !SameKeyData(live, forward ? patch.before : patch.after))) return false;
            }
            if (!source->timelineKeys.empty() && forward != source->timelineForward) return false;
            for (std::size_t n = 0; n < source->timelineKeys.size(); ++n) {
                const auto& patch = source->timelineKeys[n];
                if (patch.slot >= capacity) return false;
                const auto& live = m.boneKeys[patch.slot];
                if (live.allocated != currentMarks[source->keys.size() + n] ||
                    !SameKeyData(live, patch.Source(source->moving, forward))) return false;
            }
            for (std::size_t n = 0; n < source->keyDependencies.size(); ++n) {
                const auto index = source->keyDependencies[n];
                if (index >= capacity || std::memcmp(&m.boneKeys[index], &dependencyKeys[n], sizeof(mdl::BoneKey))) return false;
            }
            for (std::size_t n = 0; n < source->poses.size(); ++n) {
                const auto bone = source->poses[n].bone;
                // The key payload was derived from the pose, including fields
                // registration itself does not repair. Freeze those inputs for
                // this short candidate as well as the owned output fields.
                if (!SamePose(ReadPose(m, bone), currentPoses[n], 7 | Rotation | Dirty) ||
                    bone_scale::Pose(source->model, int(bone)) != currentScales[n]) return false;
            }
            for (std::size_t n = 0; n < source->morphFlags.size(); ++n)
                if (morphs[source->morphFlags[n].slot].allocated != currentMorph[n]) return false;
            for (std::size_t n = 0; n < source->displayFlags.size(); ++n)
                if (displays[source->displayFlags[n].slot].allocated != currentDisplay[n]) return false;
            return (!scale || scale->IsCurrent()) && (!curves || curves->IsCurrent()) &&
                (!evaluation || evaluation->IsCurrent());
        }
        void Publish() noexcept override {
            if(signedPreparation && !IsCurrent())std::terminate();
            // SharedHistory validates the complete aggregate before this call.
            // None of these independent side-table exchanges reads native keys.
            if (!growth->Publish()) std::terminate();
            auto& m = *mdl::Mdl(source->model);
            for (const auto& patch : source->keys) {
                const auto& target = forward ? patch.after : patch.before;
                if (patch.data) {
                    const auto mark = m.boneKeys[patch.slot].allocated;
                    std::memcpy(&m.boneKeys[patch.slot], &target, sizeof(target));
                    const bool occupancyChanged = source->publishOccupancyMarks && patch.slot >= source->count &&
                        bool(patch.before.frame) != bool(patch.after.frame);
                    if (source->preserveKeyMarks && !occupancyChanged && !patch.writeMark)
                        m.boneKeys[patch.slot].allocated = mark;
                }
                else m.boneKeys[patch.slot].allocated = target.allocated;
            }
            for (auto& patch : source->timelineKeys) {
                auto& live = m.boneKeys[patch.slot];
                if (source->moving) {
                    live.frame = patch.key.frame;
                    std::swap(patch.key.frame, patch.sourceFrame);
                } else {
                    live = forward ? patch.Removed() : patch.key;
                }
            }
            if (!source->timelineKeys.empty()) source->timelineForward = !forward;
            if(!deferPose)for (const auto& patch : source->poses) {
                const auto& target = forward ? patch.after : patch.before;
                auto& bone = m.boneTable[patch.bone];
                for (unsigned axis = 0; axis < 3; ++axis)
                    if (patch.fields & (1u << axis)) bone.trans[axis] = target.position[axis];
                if (patch.fields & Rotation) std::memcpy(bone.rotQuat, target.rotation, sizeof(target.rotation));
                if ((patch.fields & Dirty) && !(keyOnlyRedo && patch.keyOnlyRedo && !bone.hasRigidBody))
                    m.bonePhysicsState[patch.bone] = target.dirty;
            }
            for (const auto& patch : source->morphFlags) m.morphKeys[patch.slot].allocated = forward ? 0 : patch.before;
            for (const auto& patch : source->displayFlags) m.displayKeys[patch.slot].allocated = forward ? 0 : patch.before;
            if (source->publishMetadata) {
                m.maxFrame = forward ? source->maxAfter : source->maxBefore;
                m.searchCursor = forward ? source->searchAfter : source->searchBefore;
                if (source->publishGlobalMaximum)
                    source->app.state.lastRegisteredFrame = forward ? source->lastAfter : source->lastBefore;
            }
            if (scale && !scale->Publish()) std::terminate();
            if (curves && !curves->Publish()) std::terminate();
            for(std::size_t n=0;n<source->tailCursors.size();++n){const auto bone=source->tailCursors[n].bone;
                if(source->tailCursorTable)source->tailCursorTable[bone]=targetTailCursors[n];
                if(source->tailActiveTable)source->tailActiveTable[bone]=targetTailActive[n];}
            if (evaluation) evaluation->Publish();
            if (!growth->Accept()) std::terminate();
            source->published=true;
            consumed=true;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();std::unique_ptr<PreparedBoneKeyDeletion> candidate;
        const auto result=PrepareImpl(forward,false,nullptr,candidate);
        if(!result)out=std::move(candidate);return result;
    }
    MmsResult PrepareSigned(bool forward,const std::vector<mdl::BoneOrderEntry>* zeroSelectors,
        std::unique_ptr<PreparedBoneKeyDeletion>& out) noexcept override {
        out.reset();if(!deletionRecord)return MMS_E_NOT_READY;
        if(app.CurrentFrame()<frame_limits::minimum || app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
        if(display && !zeroSelectors)return MMS_E_ARGUMENT;
        return PrepareImpl(forward,true,zeroSelectors,out);
    }
    MmsResult PrepareSignedBudgeted(bool forward,const std::vector<mdl::BoneOrderEntry>* zeroSelectors,
        std::uint64_t& remainingBytes,std::unique_ptr<PreparedBoneKeyDeletion>& out) noexcept override {
        out.reset();if(!deletionRecord)return MMS_E_NOT_READY;
        if(!Structure())return MMS_E_STALE;
        if(app.CurrentFrame()<frame_limits::minimum||app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
        const auto& m=*mdl::Mdl(model);
        if((display&&!zeroSelectors)||(zeroSelectors&&zeroSelectors->size()!=m.boneOrderCount))return MMS_E_ARGUMENT;
        return Boundary([&]()->MmsResult {
            model_delete_budget::Bytes bytes;bytes.Add(sizeof(Candidate));
            bytes.Add(keys.size());bytes.Add(timelineKeys.size());bytes.Array<mdl::BoneKey>(keyDependencies.size());
            bytes.Array<PoseValue>(poses.size());bytes.Array<bone_scale::Matrix>(poses.size());
            bytes.Add(morphFlags.size());bytes.Add(displayFlags.size());
            bytes.Array<std::uint32_t>(tailCursors.size());bytes.Array<std::uint32_t>(tailCursors.size());
            bytes.Add(tailCursors.size());bytes.Add(tailCursors.size());
            bytes.Array<mdl::BoneOrderEntry>(m.boneOrderCount);
            bytes.Array<Candidate::SourceBone>(evaluationBones.size());
            bytes.Array<BoneDeletionTarget>(evaluationBones.size());
            // At most two distinct parents per evaluated bone (source/zero).
            const auto parentCapacity=evaluationBones.size()>kModelSlotCount/2?kModelSlotCount:evaluationBones.size()*2;
            bytes.Array<Candidate::Parent>(parentCapacity);
            std::array<bool,kModelSlotCount> parents{};
            const auto parent=[&](const mdl::BoneOrderEntry& window) {
                if(window.linkedModel==-1)return;
                if(window.linkedModel<0||window.linkedModel>=kModelSlotCount||!app.ModelSlot(window.linkedModel))
                    throw std::invalid_argument("signed bone selector parent");
                parents[window.linkedModel]=true;
            };
            for(const auto bone:evaluationBones) {
                if(bone>=m.boneCount)return MMS_E_ARGUMENT;
                const auto selector=m.boneTable[bone].slotIndex;
                if(selector<0)continue;
                if(!zeroSelectors||!m.boneOrderTable||unsigned(selector)>=m.boneOrderCount)return MMS_E_ARGUMENT;
                parent(static_cast<const mdl::BoneOrderEntry*>(m.boneOrderTable)[selector]);parent((*zeroSelectors)[selector]);
            }
            for(unsigned index=0;index<parents.size();++index)if(parents[index])
                bytes.Add(ModelDeletionOwnerPreparationBytes(app,index));
            // Deletions and frame-only moves never grow a pool; the token owns its
            // cancellable visit snapshot and its small private token.
            const auto capacity=mdl::BoneKeyCapacity(m.boneKeys);
            std::uint64_t needed=capacity;
            for(const auto& patch:keys)needed=(std::max)(needed,std::uint64_t(patch.slot)+1);
            if(needed>capacity) {
                if(!signedRangeEdit)return MMS_E_STALE;
                const auto grown=mdl::BoneKeyPlanCapacity(capacity,needed);
                if(!grown)return MMS_E_MEMORY;
                bytes.Add(grown,sizeof(mdl::BoneKey)+1);
                bytes.Add(256);
            }
            bytes.Add(mdl::BoneKeyPoolGrowth::NoGrowthPreparationBytes(capacity));
            const bool evaluates=app.CurrentFrame()>=0&&!evaluationBones.empty();
            bytes.Add(bone_scale::DeletionPreparationBytes(model,forward?&scaleAfter:&scaleBefore,
                scaleChanged||observeAuthoring,app.CurrentFrame()<0&&!evaluationBones.empty(),evaluates));
            if(curvesChanged||observeAuthoring)bytes.Add(bone_curve::DeletionPreparationBytes(model,forward?curveAfter.get():curveBefore.get()));
            if(evaluates) {
                const unsigned rigids = useSeekPhysics && app.PlaybackPhysicsMode() >= 2 ? m.rigidCount : 0;
                bytes.Add(BoneDeletionEvaluationStorageBytes(evaluationBones.size(), rigids));
                if(display)bytes.Add(display->SelectorPreparationBytes());
            }
            auto remaining=remainingBytes;bytes.Take(remaining);
            std::unique_ptr<PreparedBoneKeyDeletion> prepared;
            if(auto result=PrepareSigned(forward,zeroSelectors,prepared))return result;
            if(!prepared)return MMS_E_NOT_READY;
            out=std::move(prepared);remainingBytes=remaining;return MMS_OK;
        });
    }
    MmsResult PrepareImpl(bool forward,bool signedPreparation,const std::vector<mdl::BoneOrderEntry>* zeroSelectors,
        std::unique_ptr<PreparedBoneKeyDeletion>& out) {
        out.reset();
        if (!MatchesOrdinaryMotion()) return MMS_E_CONFLICT;
        if (!Structure()) return MMS_E_STALE;
        if(signedPreparation && !zeroSelectors)for(const auto bone:evaluationBones)
            if(bone>=count || bones[bone].slotIndex>=0)return MMS_E_ARGUMENT;
        return Boundary([&]() -> MmsResult {
            auto& m = *mdl::Mdl(model);
            if(!published&&!forward)return MMS_E_STALE;
            if (publishMetadata && (m.maxFrame != (forward ? maxBefore : maxAfter) ||
                m.searchCursor != (forward ? searchBefore : searchAfter) ||
                (publishGlobalMaximum && app.state.lastRegisteredFrame != (forward ? lastBefore : lastAfter))))
                return MMS_E_STALE;
            const auto capacity = mdl::BoneKeyCapacity(m.boneKeys);
            if (!FrameLineSourceCurrent(m, capacity) || !PayloadOwnersCurrent(m, capacity, forward)) return MMS_E_STALE;
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            if(signedPreparation) {
                candidate->currentMarks.reserve(keys.size() + timelineKeys.size());candidate->dependencyKeys.reserve(keyDependencies.size());
                candidate->currentPoses.reserve(poses.size());candidate->currentScales.reserve(poses.size());
                candidate->currentMorph.reserve(morphFlags.size());candidate->currentDisplay.reserve(displayFlags.size());
                candidate->currentTailCursors.reserve(tailCursors.size());candidate->targetTailCursors.reserve(tailCursors.size());
                candidate->currentTailActive.reserve(tailCursors.size());candidate->targetTailActive.reserve(tailCursors.size());
            }
            candidate->signedPreparation=signedPreparation;
            candidate->keyOnlyRedo=RedoKeysOnly(forward);
            candidate->deferPose=signedPreparation && app.CurrentFrame()<0;
            if(signedPreparation) {
                candidate->signedBones.reserve(evaluationBones.size());candidate->zeroTargets.reserve(evaluationBones.size());
                candidate->parents.reserve(evaluationBones.size()>kModelSlotCount/2?kModelSlotCount:evaluationBones.size()*2);
                candidate->sourceFrame=app.CurrentFrame();candidate->sourcePhysics=app.PlaybackPhysicsMode();
                candidate->sourceModelPhysics=m.physicsMode;candidate->sourceGeneration=SceneObjectIdentity(model).generation;
                candidate->sourceOrder=static_cast<mdl::BoneOrderEntry*>(m.boneOrderTable);candidate->sourceOrderCount=m.boneOrderCount;
                if(candidate->sourceOrder && m.boneOrderCount)candidate->sourceSelectors.assign(candidate->sourceOrder,candidate->sourceOrder+m.boneOrderCount);
                if(zeroSelectors && zeroSelectors->size()!=m.boneOrderCount)return MMS_E_ARGUMENT;
                const auto parent=[&](const mdl::BoneOrderEntry& window) {
                    if(window.linkedModel==-1)return;
                    if(window.linkedModel<0 || window.linkedModel>=kModelSlotCount || window.linkedBone<0 ||
                        !app.ModelSlot(window.linkedModel))throw std::invalid_argument("signed bone selector parent");
                    auto* raw=app.ModelSlot(window.linkedModel);const auto& record=*mdl::Mdl(raw);
                    if(!record.boneTable || unsigned(window.linkedBone)>=record.boneCount)throw std::invalid_argument("signed bone selector parent bone");
                    if(std::none_of(candidate->parents.begin(),candidate->parents.end(),[&](const auto& p){return p.model==raw;}))
                        candidate->parents.push_back({unsigned(window.linkedModel),raw,record.boneTable,record.boneCount,
                            SceneObjectIdentity(raw).generation,RetainSceneObject(app,MMS_OBJECT_MODEL,unsigned(window.linkedModel))});
                };
                for(const auto bone:evaluationBones) {
                    if(bone>=m.boneCount)return MMS_E_ARGUMENT;
                    const auto& record=m.boneTable[bone];
                    candidate->signedBones.push_back({bone,record.type,record.hasRigidBody,record.physicsDisabled,record.slotIndex,
                        ReadPose(m,bone),bone_scale::Pose(model,int(bone))});
                    if(record.slotIndex>=0) {
                        if(!m.boneOrderTable || unsigned(record.slotIndex)>=m.boneOrderCount)return MMS_E_ARGUMENT;
                        parent(candidate->sourceOrder[record.slotIndex]);
                        if(zeroSelectors)parent((*zeroSelectors)[record.slotIndex]);
                    }
                }
            }
            candidate->dirty = m.bonePhysicsState; candidate->morphs = m.morphKeys; candidate->displays = m.displayKeys;
            candidate->morphCapacity = mdl::MorphKeyCapacity(m.morphKeys); candidate->displayCapacity = mdl::KeyPoolCapacity(m.displayKeys);
            candidate->currentMax = m.maxFrame; candidate->currentSearch = m.searchCursor;
            candidate->currentLast = app.state.lastRegisteredFrame;
            std::uint64_t needed = count;
            for (const auto& patch : keys) {
                const auto live = patch.slot < capacity ? m.boneKeys[patch.slot] : mdl::BoneKey{};
                if (patch.data && !SameKeyData(live, forward ? patch.before : patch.after)) return MMS_E_STALE;
                if (!published && patch.writeMark && live.allocated != patch.before.allocated) return MMS_E_STALE;
                candidate->currentMarks.push_back(live.allocated);
                needed = (std::max)(needed, std::uint64_t(patch.slot) + 1);
            }
            if (!timelineKeys.empty() && forward != timelineForward) return MMS_E_STALE;
            for (const auto& patch : timelineKeys) {
                if (patch.slot >= capacity || !SameKeyData(m.boneKeys[patch.slot], patch.Source(moving, forward)))
                    return MMS_E_STALE;
                candidate->currentMarks.push_back(m.boneKeys[patch.slot].allocated);
            }
            for (std::size_t n=0;n<keyDependencies.size();++n) {const auto index=keyDependencies[n];
                if (index >= capacity) return MMS_E_STALE;
                if(!published&&(n>=planningDependencies.size()||!SameCurveKeyData(m.boneKeys[index],planningDependencies[n])))return MMS_E_STALE;
                candidate->dependencyKeys.push_back(m.boneKeys[index]);
            }
            for (const auto& patch : poses) {
                if(!published&&(!SamePose(ReadPose(m,patch.bone),patch.before,7|Rotation|Dirty)||
                    bone_scale::Pose(model,int(patch.bone))!=patch.sourceScale))return MMS_E_STALE;
                candidate->currentPoses.push_back(ReadPose(m, patch.bone));
                candidate->currentScales.push_back(bone_scale::Pose(model, int(patch.bone)));
            }
            for (const auto& patch : morphFlags) candidate->currentMorph.push_back(m.morphKeys[patch.slot].allocated);
            for (const auto& patch : displayFlags) candidate->currentDisplay.push_back(m.displayKeys[patch.slot].allocated);
            if ((scaleChanged || observeAuthoring) && !bone_scale::AuthoringState::Capture(model).Equals(forward ? scaleBefore : scaleAfter)) return MMS_E_STALE;
            if ((curvesChanged || observeAuthoring) && !bone_curve::AuthoringState::Capture(model)->Equals(forward ? *curveBefore : *curveAfter)) return MMS_E_STALE;
            if (!mdl::BoneKeyPoolGrowth::Prepare(m, needed, candidate->growth)) return MMS_E_MEMORY;
            const bool signedFrameLine = (batchMotionRange || allowNegativePlayhead || (published && frameLineSourceKeyCount)) &&
                app.CurrentFrame() < 0;
            if ((candidate->deferPose || (signedFrameLine && !bone_scale::HasPoseStorage(model))) && !evaluationBones.empty())
                candidate->signedPoseStorage = bone_scale::PoseStorageLease::Prepare(model);
            if (scaleChanged || observeAuthoring) candidate->scale = bone_scale::AuthoringRestore::Prepare(model,
                forward ? scaleAfter : scaleBefore, candidate->growth->CandidateCapacity());
            if (curvesChanged || observeAuthoring) candidate->curves = bone_curve::AuthoringRestore::Prepare(model, forward ? *curveAfter : *curveBefore);
            candidate->tailFrame=app.CurrentFrame();
            for(const auto& entry:tailCursors){
                if(!published&&((tailCursorTable&&tailCursorTable[entry.bone]!=entry.before)||
                    (tailActiveTable&&tailActiveTable[entry.bone]!=entry.active)))return MMS_E_STALE;
                candidate->currentTailCursors.push_back(tailCursorTable?tailCursorTable[entry.bone]:0);
                candidate->currentTailActive.push_back(tailActiveTable?tailActiveTable[entry.bone]:0);
                unsigned cursor=entry.bone;
                if(!moving&&published&&candidate->tailFrame!=tailInitialFrame){
                    if ((candidate->tailFrame < 0 && !signedPreparation && !batchMotionRange && !allowNegativePlayhead) ||
                        candidate->tailFrame > frame_limits::maximum) return MMS_E_NOT_READY;
                    const auto cursorFrame=unsigned((std::max)(candidate->tailFrame,0));
                    for(std::size_t hop=0;hop<candidate->growth->CandidateCapacity();++hop){
                        const auto found=std::lower_bound(keys.begin(),keys.end(),cursor,[](const KeyPatch& patch,unsigned index){return patch.slot<index;});
                        const auto* key=found!=keys.end()&&found->slot==cursor&&found->data?(forward?&found->after:&found->before):
                            cursor<capacity?&m.boneKeys[cursor]:nullptr;
                        if(!key)return MMS_E_STALE;
                        if(key->frame>=cursorFrame||!key->next)break;
                        cursor=key->next;
                    }
                }else if(!forward&&(!moving||candidate->tailFrame==tailInitialFrame))cursor=entry.before;
                candidate->targetTailCursors.push_back(cursor);
                candidate->targetTailActive.push_back(forward||(moving&&candidate->tailFrame!=tailInitialFrame)?1:entry.active);
            }
            if (!evaluationBones.empty()) {
                struct Target { const RegistrationChange& change; bool forward; } target{*this, forward};
                BoneEvaluationView view;
                view.context = &target; view.keyCapacity = candidate->growth->CandidateCapacity();
                view.key = [](const void* context, std::uint32_t index) noexcept -> const mdl::BoneKey* {
                    const auto& target = *static_cast<const Target*>(context);
                    const auto& patches = target.change.keys;
                    const auto found = std::lower_bound(patches.begin(), patches.end(), index,
                        [](const KeyPatch& patch, unsigned slot) { return patch.slot < slot; });
                    if (found != patches.end() && found->slot == index && found->data)
                        return target.forward ? &found->after : &found->before;
                    const auto& batch = target.change.timelineKeys;
                    const auto item = std::lower_bound(batch.begin(), batch.end(), index,
                        [](const TimelineKey& patch, unsigned slot) { return patch.slot < slot; });
                    if (item != batch.end() && item->slot == index)
                        return target.change.moving || !target.forward ? &item->key : nullptr;
                    const auto* pool = mdl::Mdl(target.change.model)->boneKeys;
                    return index < mdl::BoneKeyCapacity(pool) ? &pool[index] : nullptr;
                };
                view.scale = forward ? &scaleAfter : &scaleBefore;
                view.curves = forward ? curveAfter.get() : curveBefore.get();
                if(signedPreparation) {
                    view.selectors=zeroSelectors&&!zeroSelectors->empty()?zeroSelectors->data():nullptr;
                    view.selectorCount=zeroSelectors?zeroSelectors->size():0;
                    for(const auto bone:evaluationBones) {
                        BoneEvaluationSample sample;
                        const int mode = candidate->deferPose ? app.PlaybackPhysicsMode() : 0;
                        if (auto result = SampleBoneEvaluation(m.boneTable[bone], bone, count, mode, 0, view,
                            sample, candidate->deferPose ? &view : nullptr)) return result;
                        const auto* zero = view.key(view.context, bone);
                        const auto* next = zero->next ? view.key(view.context, zero->next) : nullptr;
                        candidate->zeroTargets.push_back({bone, sample, zero->physicsDisabled, next && next->physicsDisabled == 1});
                    }
                    view.selectors=nullptr;view.selectorCount=0;
                }
                std::vector<mdl::BoneOrderEntry> selectors;
                if (display && !candidate->deferPose) {
                    if (auto result = display->TargetSelectors(forward, selectors)) return result;
                    view.selectors = selectors.data(); view.selectorCount = selectors.size();
                }
                if (!candidate->deferPose) {
                    BoneEvaluationView source;
                    const bool applySeekPhysics = (useSeekPhysics || frameLineSourceKeyCount.has_value()) &&
                        (app.CurrentFrame() >= 0 || signedFrameLine);
                    if (signedFrameLine || applySeekPhysics) {
                        source.context = m.boneKeys;
                        source.keyCapacity = capacity;
                        source.key = [](const void* pool, std::uint32_t index) noexcept {
                            return static_cast<const mdl::BoneKey*>(pool) + index;
                        };
                        source.scale = forward ? &scaleBefore : &scaleAfter;
                        source.curves = forward ? curveBefore.get() : curveAfter.get();
                    }
                    if (auto result = PrepareBoneEvaluation(app, slot, evaluationBones, view, candidate->evaluation,
                        signedFrameLine ? &source : nullptr, applySeekPhysics ? &source : nullptr)) return result;
                }
            }
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        std::uint64_t result = sizeof(*this) + 4 * sizeof(void*);
        AddBytes(result, timelineKeys.capacity() * sizeof(TimelineKey));
        AddBytes(result, keys.capacity() * sizeof(KeyPatch)); AddBytes(result, poses.capacity() * sizeof(PosePatch));
        AddBytes(result, keyDependencies.capacity() * sizeof(unsigned)); AddBytes(result, rules.capacity() * sizeof(BoneRule));
        AddBytes(result,planningDependencies.capacity()*sizeof(mdl::BoneKey));
        AddBytes(result, (ownersBefore.capacity() + ownersAfter.capacity()) * sizeof(PayloadOwner));
        AddBytes(result, evaluationBones.capacity() * sizeof(unsigned));
        AddBytes(result,tailCursors.capacity()*sizeof(TailCursor));AddBytes(result,moveMarks.capacity());
        AddBytes(result, pasteNames.capacity() * sizeof(std::array<char, 20>));
        AddBytes(result, displaySelectors.capacity() * sizeof(int));
        AddBytes(result, morphFlags.capacity() * sizeof(FlagPatch)); AddBytes(result, displayFlags.capacity() * sizeof(FlagPatch));
        AddBytes(result, scaleBefore.RetainedBytes()); AddBytes(result, scaleAfter.RetainedBytes());
        if (curveBefore) AddBytes(result, curveBefore->RetainedBytes());
        if (curveAfter) AddBytes(result, curveAfter->RetainedBytes());
        return result;
    }
};
// A sparse private view: traversal reads untouched slots from the live pool,
// while every write gets a complete before/after key. No native function with
// old-ring, UI or solver side effects runs during planning or publication.
struct KeyPlan {
    const mdl::ModelRecord& model;
    std::size_t capacity;
    const std::size_t initialCapacity;
    std::map<unsigned, KeyPatch> patches;
    bool trackReads;
    mutable std::set<unsigned> reads;
    explicit KeyPlan(const mdl::ModelRecord& m, bool track = false)
        : model(m), capacity(mdl::BoneKeyCapacity(m.boneKeys)), initialCapacity(capacity), trackReads(track) {}
    mdl::BoneKey Read(unsigned slot) const {
        if (trackReads && slot < initialCapacity) reads.insert(slot);
        const auto it = patches.find(slot); if (it != patches.end()) return it->second.after;
        return slot < initialCapacity ? model.boneKeys[slot] : mdl::BoneKey{};
    }
    mdl::BoneKey& Write(unsigned slot, bool data = true) {
        auto found = patches.find(slot);
        if (found == patches.end()) {
            const auto original = slot < initialCapacity ? model.boneKeys[slot] : mdl::BoneKey{};
            found = patches.emplace(slot, KeyPatch{slot, original, original, data}).first;
        }
        found->second.data |= data; return found->second.after;
    }
    void ValidateChain(unsigned bone) const {
        unsigned slot = bone, previous = 0, frame = 0;
        for (std::size_t hops = 0; hops < capacity; ++hops) {
            if (slot >= capacity || (hops && slot < model.boneCount)) throw std::invalid_argument("invalid bone chain slot");
            const auto key = Read(slot);
            if ((!hops && key.frame) || (hops && (key.previous != previous || key.frame <= frame)))
                throw std::invalid_argument("invalid bone chain link");
            if (!key.next) return;
            previous = slot; frame = key.frame; slot = key.next;
        }
        throw std::invalid_argument("cyclic bone key chain");
    }
    void Smooth(unsigned slot, int lane) {
        auto& record = Write(slot);
        const auto reset = [&] { record.interpolation[lane] = record.interpolation[lane + 4] = 20;
            record.interpolation[lane + 8] = record.interpolation[lane + 12] = 107; };
        if (lane == 3 || slot < model.boneCount) { reset(); return; }
        const auto previous = Read(record.previous);
        const float currentValue = record.position[lane], previousValue = previous.position[lane];
        if (previousValue == currentValue) { reset(); return; }
        if (record.previous < model.boneCount) { record.interpolation[lane] = 64; record.interpolation[lane + 4] = 0; }
        else {
            const float beforeValue = Read(previous.previous).position[lane];
            auto& prior = Write(record.previous);
            const bool rising = (previousValue - beforeValue) * (currentValue - previousValue) > 0;
            prior.interpolation[lane + 8] = rising ? 87 : 64;
            prior.interpolation[lane + 12] = rising ? 87 : 127;
            record.interpolation[lane] = rising ? 40 : 64; record.interpolation[lane + 4] = rising ? 40 : 0;
        }
        if (!record.next) { record.interpolation[lane + 8] = 64; record.interpolation[lane + 12] = 127; return; }
        auto& next = Write(record.next);
        const bool rising = (next.position[lane] - currentValue) * (currentValue - previousValue) > 0;
        record.interpolation[lane + 8] = rising ? 87 : 64; record.interpolation[lane + 12] = rising ? 87 : 127;
        next.interpolation[lane] = rising ? 40 : 64; next.interpolation[lane + 4] = rising ? 40 : 0;
    }
};
using KeyOwners = std::map<unsigned, unsigned>;
template<class Visit>
void VisitBoneChains(const KeyPlan& plan, Visit visit) {
    for (unsigned bone = 0; bone < plan.model.boneCount; ++bone) {
        unsigned index = bone, previous = 0, frame = 0;
        bool ended = false;
        for (std::size_t hops = 0; hops < plan.capacity; ++hops) {
            if (index >= plan.capacity || (hops && index < plan.model.boneCount))
                throw std::invalid_argument("invalid bone chain slot");
            const auto key = plan.Read(index);
            // Legacy tail deletion writes bone zero's previous field even for
            // another track. Root previous is therefore a bounded sentinel,
            // not necessarily zero; non-root links must remain reciprocal.
            if (key.previous >= plan.capacity || key.frame > unsigned(frame_limits::maximum) ||
                (!hops && key.frame) || (hops && (key.previous != previous || key.frame <= frame)))
                throw std::invalid_argument("invalid bone chain link or frame");
            visit(index, bone, key);
            if (!key.next) { ended = true; break; }
            previous = index; frame = key.frame; index = key.next;
        }
        if (!ended) throw std::invalid_argument("cyclic bone key chain");
    }
}
KeyOwners ValidateOwners(const KeyPlan& plan) {
    KeyOwners owners;
    VisitBoneChains(plan, [&](unsigned index, unsigned bone, const mdl::BoneKey&) {
        if (!owners.emplace(index, bone).second) throw std::invalid_argument("shared bone chain slot");
    });
    return owners;
}
template<class Key> bool AnyMarks(const Key* keys, std::size_t capacity) noexcept {
    for (std::size_t index = 0; keys && index < capacity; ++index) if (keys[index].allocated) return true;
    return false;
}
bool ReadyForKeyPlan(MMDApp& app, unsigned slot) {
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return false;
    const auto& model = *mdl::Mdl(app.ModelSlot(slot));
    return model.boneCount && model.boneTable && model.bonePhysicsState &&
        model.boneCount <= mdl::BoneKeyCapacity(model.boneKeys) && mdl::BoneKeyPoolIdentity(model.boneKeys);
}
std::shared_ptr<RegistrationChange> NewKeyChange(MMDApp& app, unsigned slot) {
    auto change = std::make_shared<RegistrationChange>(app, slot);
    change->scaleBefore = bone_scale::AuthoringState::Capture(change->model);
    change->scaleAfter = change->scaleBefore.Clone();
    change->curveBefore = bone_curve::AuthoringState::Capture(change->model);
    change->curveAfter = change->curveBefore->Clone();
    change->observeAuthoring = true;
    change->rulePhysicsMode = mdl::Mdl(change->model)->physicsMode;
    return change;
}
void CaptureRules(RegistrationChange& change, const std::set<unsigned>& indices) {
    change.rules.reserve(indices.size());
    for (auto index : indices) {
        const auto& bone = change.bones[index];
        BoneRule rule{index, bone.type, bone.flags, bone.hasRigidBody, bone.tailBone, {}, {}};
        std::memcpy(rule.position, bone.position, sizeof(rule.position));
        std::memcpy(rule.axis, bone.axis, sizeof(rule.axis));
        change.rules.push_back(rule);
    }
}
void ClearAuxiliaryMarks(RegistrationChange& change) {
    const auto& model = *mdl::Mdl(change.model);
    for (std::size_t index = 0; index < change.morphCapacity; ++index)
        if (model.morphKeys[index].allocated) change.morphFlags.push_back({unsigned(index), model.morphKeys[index].allocated});
    for (std::size_t index = 0; index < change.displayCapacity; ++index)
        if (model.displayKeys[index].allocated) change.displayFlags.push_back({unsigned(index), model.displayKeys[index].allocated});
}
void DeletePlannedKeys(KeyPlan& plan, const std::vector<unsigned>& selected,
                       bone_scale::AuthoringState& scale, bool automaticInterpolation) {
    for (auto index : selected) {
        auto& key = plan.Write(index);
        const auto previous = key.previous, next = key.next;
        if (previous >= plan.capacity || next >= plan.capacity) throw std::invalid_argument("invalid deletion neighbour");
        scale.ClearKey(int(index));
        key.frame = 0;
        if (index >= plan.model.boneCount) {
            plan.Write(previous).next = next;
            plan.Write(next).previous = previous;
        }
        key.allocated = 0;
        key.position[0] = key.position[1] = key.position[2] = 0;
        key.rotation[0] = key.rotation[1] = key.rotation[2] = 0; key.rotation[3] = 1;
        if (automaticInterpolation) for (int lane = 0; lane < 4; ++lane) plan.Smooth(next ? next : previous, lane);
        if (index >= plan.model.boneCount) key.next = 0;
        key.previous = 0;
        if (index < plan.model.boneCount && plan.model.boneTable[index].hasRigidBody) key.physicsDisabled = 0;
    }
}
using CurveRegistrations = std::map<unsigned, std::vector<int>>;
using CurveFrameMaps = std::map<unsigned, std::vector<std::pair<int,int>>>;
using BakedAuthors = std::map<unsigned, const bone_curve::Tracks*>;
void ReconcilePlannedCurves(const KeyPlan& plan, RegistrationChange& change, std::set<unsigned>& affected,
    const CurveRegistrations& registrations, const CurveFrameMaps* frameMaps = nullptr, bool frameOnlyMove = false,
    const std::pair<int,int>* replacedRange = nullptr, const BakedAuthors* authors = nullptr,
    const std::vector<bool>* relinkedBones = nullptr) {
    struct Context { const KeyPlan& plan; const bone_scale::AuthoringState& scale; } context{plan,change.scaleAfter};
    bone_curve::NativeKeyView view;view.context=&context;view.capacity=plan.capacity;
    view.key=[](const void* pointer,std::uint32_t slot) noexcept ->const mdl::BoneKey* {
        const auto& plan=static_cast<const Context*>(pointer)->plan;
        if(slot>=plan.capacity)return nullptr;
        const auto found=plan.patches.find(slot);if(found!=plan.patches.end())return &found->second.after;
        if(slot<plan.initialCapacity)return plan.model.boneKeys+slot;
        static const mdl::BoneKey empty{};return &empty;
    };
    view.scale=[](const void* pointer,std::uint32_t slot,bone_scale::Matrix& matrix,bone_scale::Curve& curve) noexcept {
        const auto& context=*static_cast<const Context*>(pointer);if(slot>=context.plan.capacity)return false;
        matrix=context.scale.Key(int(slot));curve=context.scale.KeyCurve(int(slot));return true;
    };
    std::optional<KeyPlan> original;if(frameOnlyMove)original.emplace(plan.model);
    Context originalContext{frameOnlyMove?*original:plan,change.scaleBefore};
    auto sourceView=view;sourceView.context=&originalContext;
    auto targets=affected;for(const auto& entry:registrations)targets.insert(entry.first);
    if(authors)for(const auto& entry:*authors)targets.insert(entry.first);
    const std::vector<int> none;
    const std::vector<std::pair<int,int>> emptyMap;
    for(const auto bone:targets){
        if(authors){
            const auto found=authors->find(bone);
            if(found!=authors->end()){
                if(change.curveAfter->Replace(int(bone),*found->second,view))affected.insert(bone);
                continue;
            }
        }
        const auto registered=registrations.find(bone);
        const auto mapped=frameMaps?frameMaps->find(bone):CurveFrameMaps::const_iterator{};
        const auto* map=frameMaps?(mapped==frameMaps->end()?&emptyMap:&mapped->second):nullptr;
        if(frameOnlyMove) {
            if(!map)throw std::invalid_argument("missing bone move frame map");
            if(relinkedBones&&bone<relinkedBones->size()&&(*relinkedBones)[bone]) {
                // Crossing/overwriting moves change chain order or drop exact-destination keys.
                // Reconcile out-of-band native edits first, then remap survivors by frame.
                change.curveAfter->ReconcileTarget(int(bone),sourceView,none,nullptr,nullptr);
                if(change.curveAfter->ReconcileTarget(int(bone),view,none,map,nullptr))affected.insert(bone);
            } else if(change.curveAfter->RetimeTarget(int(bone),sourceView,view,*map))affected.insert(bone);
        } else if(change.curveAfter->ReconcileTarget(int(bone),view,registered==registrations.end()?none:registered->second,map,replacedRange))affected.insert(bone);
    }
}
CurveFrameMaps RetainedFrameMaps(const std::map<std::pair<unsigned,unsigned>,unsigned>& winners) {
    CurveFrameMaps result;
    for(const auto& winner:winners)result[winner.first.first].push_back({int(winner.second),int(winner.first.second)});
    return result;
}
bool FinishValidatedKeyPlan(KeyPlan& plan, RegistrationChange& change, const KeyOwners& originalOwners,
    const KeyOwners& owners,
    const CurveRegistrations& registrations = {}, const CurveFrameMaps* frameMaps = nullptr, bool frameOnlyMove = false,
    const std::pair<int,int>* replacedRange = nullptr, const BakedAuthors* authors = nullptr,
    std::size_t removedSlots = 0) {
    change.timelineKeys.reserve(removedSlots);
    std::set<unsigned> affected;
    const auto affect = [&](const KeyOwners& source, unsigned index) {
        const auto found = source.find(index);
        if (found != source.end()) affected.insert(found->second);
    };
    for (const auto& item : plan.patches) {
        const auto& patch = item.second;
        // Native curve hashes exclude marks/reserved bytes, and include scale
        // matrices and scale interpolation. Rebuild only affected authors,
        // including both owners when a freed slot was reused by another bone.
        if (!SameCurveKeyData(patch.before, patch.after) ||
            change.scaleBefore.Key(int(patch.slot)) != change.scaleAfter.Key(int(patch.slot)) ||
            change.scaleBefore.KeyCurve(int(patch.slot)) != change.scaleAfter.KeyCurve(int(patch.slot))) {
            affect(originalOwners, patch.slot); affect(owners, patch.slot);
        }
        if (!std::memcmp(&patch.before, &patch.after, sizeof(mdl::BoneKey))) continue;
        if (removedSlots && patch.data) {
            // The patch already guards all payload bytes. Keep read-only
            // dependencies only for slots not covered by the write set.
            plan.reads.erase(patch.slot);
            if (patch.slot >= change.count && patch.before.frame && !patch.after.frame) {
                TimelineKey removed{patch.slot, patch.before, {}};
                std::memcpy(removed.removedInterpolation, patch.after.interpolation, sizeof(removed.removedInterpolation));
                const auto empty = removed.Removed();
                if (!std::memcmp(&empty, &patch.after, sizeof(empty))) {
                    change.timelineKeys.push_back(removed);
                    continue;
                }
            }
        }
        change.keys.push_back(patch);
    }
    ReconcilePlannedCurves(plan,change,affected,registrations,frameMaps,frameOnlyMove,replacedRange,authors);
    change.scaleChanged = !change.scaleBefore.Equals(change.scaleAfter);
    change.curvesChanged = !change.curveBefore->Equals(*change.curveAfter);
    change.keyDependencies.assign(plan.reads.begin(), plan.reads.end());
    change.planningDependencies.reserve(change.keyDependencies.size());
    for(const auto index:change.keyDependencies)change.planningDependencies.push_back(plan.model.boneKeys[index]);
    change.evaluationBones.assign(affected.begin(), affected.end());
    return !change.keys.empty() || !change.timelineKeys.empty() || !change.morphFlags.empty() || !change.displayFlags.empty() ||
        change.scaleChanged || change.curvesChanged;
}
bool FinishKeyPlan(KeyPlan& plan, RegistrationChange& change, const KeyOwners& originalOwners,
    const CurveRegistrations& registrations = {}, const CurveFrameMaps* frameMaps = nullptr, bool frameOnlyMove = false,
    const std::pair<int,int>* replacedRange = nullptr, const BakedAuthors* authors = nullptr,
    std::size_t removedSlots = 0) {
    return FinishValidatedKeyPlan(plan, change, originalOwners, ValidateOwners(plan), registrations,
        frameMaps, frameOnlyMove, replacedRange, authors, removedSlots);
}
void AttachDisplay(RegistrationChange& change, std::shared_ptr<DisplayKeyDeletion> display) {
    change.display = std::move(display);
    if (!change.display) return;
    for (unsigned index = 0; index < change.count; ++index) {
        change.displaySelectors.push_back(change.bones[index].slotIndex);
        if (change.bones[index].slotIndex >= 0) change.evaluationBones.push_back(index);
    }
    std::sort(change.evaluationBones.begin(), change.evaluationBones.end());
    change.evaluationBones.erase(std::unique(change.evaluationBones.begin(), change.evaluationBones.end()), change.evaluationBones.end());
}
struct RangeKeyCopy {
    unsigned owner, frame;
    mdl::BoneKey key;
    bone_scale::Matrix scale;
    bone_scale::Curve scaleCurve = bone_scale::LinearCurve();
};
unsigned ScaledBoneFrame(unsigned frame, const BoneRangeScaleOptions& options) {
    // Check in floating point before conversion. This preserves the legacy
    // truncate-toward-zero mapping without its intermediate uint32 wraparound.
    const double span = double(frame <= options.end ? frame - options.start : options.end - options.start) * options.scale;
    if (!std::isfinite(span) || span < 0 || span > double(frame_limits::maximum))
        throw std::invalid_argument("scaled bone frame overflow");
    const auto distance = std::uint64_t(span);
    const auto target = std::uint64_t(options.start) + distance + (frame > options.end ? std::uint64_t(frame - options.end) : 0);
    if (target > std::uint64_t(frame_limits::maximum)) throw std::invalid_argument("scaled bone frame overflow");
    return unsigned(target);
}
bool PrepareRangeRotation(const mdl::ModelRecord& model, RangeKeyCopy& copy, std::set<unsigned>& rules,
    bool mirror = false) {
    const auto& bone = model.boneTable[copy.owner];
    if (bone.type != mdl::BoneType::FixedAxis &&
        !(bone.type == mdl::BoneType::UnderIk && (bone.flags & mdl::kBoneFlagFixedAxis))) {
        if (mirror) { copy.key.rotation[1] = -copy.key.rotation[1]; copy.key.rotation[2] = -copy.key.rotation[2]; }
        return true;
    }
    auto& math = d3dx::Get();
    if (!math.Load() || !math.quatToAxisAngle || !math.quatNormalize || !math.vec3Normalize) return false;
    float axis[3];
    if (model.physicsMode == 2) std::memcpy(axis, bone.axis, sizeof(axis));
    else {
        if (bone.tailBone < 0 || unsigned(bone.tailBone) >= model.boneCount)
            throw std::invalid_argument("fixed-axis bone tail outside model");
        rules.insert(unsigned(bone.tailBone));
        const auto& tail = model.boneTable[bone.tailBone];
        for (int coordinate = 0; coordinate < 3; ++coordinate) axis[coordinate] = tail.position[coordinate] - bone.position[coordinate];
        math.vec3Normalize(axis, axis);
    }
    auto* rotation = copy.key.rotation;
    float sourceAxis[3], angle;
    math.quatToAxisAngle(rotation, sourceAxis, &angle);
    if (!std::isfinite(rotation[3])) rotation[3] = 1;
    const float square = rotation[3] * rotation[3];
    float sine = square <= 1 ? std::sqrt(1 - square) : 0;
    if (square > 1) rotation[3] = 1;
    // Follow the mirrored registrar's exact comparison order. Reflecting the
    // input quaternion first differs when the projection dot is exactly zero.
    if (mirror) { sourceAxis[0] = -sourceAxis[0]; sine = -sine; }
    const float dot = axis[0] * sourceAxis[0] + axis[1] * sourceAxis[1] + axis[2] * sourceAxis[2];
    const float lengthA = std::sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]);
    const float lengthB = std::sqrt(sourceAxis[0]*sourceAxis[0] + sourceAxis[1]*sourceAxis[1] + sourceAxis[2]*sourceAxis[2]);
    if (dot / (lengthA * lengthB) < 0) sine = -sine;
    for (int coordinate = 0; coordinate < 3; ++coordinate) rotation[coordinate] = sine * axis[coordinate];
    if (mirror) { rotation[1] = -rotation[1]; rotation[2] = -rotation[2]; }
    math.quatNormalize(rotation, rotation);
    // FillMirroredBoneRecord reflects the corrected native payload once more.
    if (mirror) { rotation[1] = -rotation[1]; rotation[2] = -rotation[2]; }
    for (auto value : copy.key.rotation) if (!std::isfinite(value)) throw std::invalid_argument("invalid fixed-axis rotation");
    return true;
}
unsigned InsertRangeCopy(KeyPlan& plan, const RangeKeyCopy& copy, unsigned start, unsigned& cursor,
                     RegistrationChange& change, unsigned* chainCursor = nullptr) {
    unsigned current = chainCursor ? *chainCursor : copy.owner;
    mdl::BoneKey curKey = plan.Read(current);
    for (std::size_t hops = 0; current != copy.owner && curKey.frame > copy.frame; ++hops) {
        if (hops >= plan.capacity) throw std::invalid_argument("cyclic planned bone chain");
        current = curKey.previous;
        curKey = plan.Read(current);
    }
    for (std::size_t hops = 0; curKey.frame < copy.frame && curKey.next; ++hops) {
        if (hops >= plan.capacity) throw std::invalid_argument("cyclic planned bone chain");
        current = curKey.next;
        curKey = plan.Read(current);
    }
    const auto existing = curKey;
    const bool fresh = existing.frame != copy.frame;
    const bool appended = fresh && existing.frame < copy.frame;
    unsigned target = current;
    if (fresh) {
        while (std::uint64_t(cursor) < mdl::kBoneKeyCapacityLimit && plan.Read(cursor).frame) ++cursor;
        if (std::uint64_t(cursor) >= mdl::kBoneKeyCapacityLimit) throw std::bad_alloc();
        target = cursor;
        plan.capacity = (std::max)(plan.capacity, std::size_t(target) + 1);
        auto& key = plan.Write(target);
        if (appended) { plan.Write(current).next = target; key.previous = current; key.next = 0; }
        else {
            plan.Write(existing.previous).next = target; key.previous = existing.previous;
            plan.Write(current).previous = target; key.next = current;
        }
        key.frame = copy.frame;
    }
    if (chainCursor) *chainCursor = target;
    if (!change.scaleAfter.RegisterKey(int(target), copy.scale, fresh)) throw std::invalid_argument("invalid keyed bone scale");
    if (!change.scaleAfter.SetKeyCurve(int(target), copy.scaleCurve)) throw std::invalid_argument("invalid keyed bone scale curve");
    auto& destination = plan.Write(target);
    const auto type = plan.model.boneTable[copy.owner].type;
    if (type == mdl::BoneType::RotateMove || type == mdl::BoneType::Move || type == mdl::BoneType::Ik)
        std::memcpy(destination.position, copy.key.position, sizeof(destination.position));
    std::memcpy(destination.rotation, copy.key.rotation, sizeof(destination.rotation));
    std::memcpy(destination.interpolation, copy.key.interpolation, sizeof(destination.interpolation));
    destination.physicsDisabled = copy.key.physicsDisabled; destination.allocated = 1;
    // RegisterBoneKey bumps by target frame only on append. Its overwrite and
    // insert-before branches retain the original raw-offset maximum quirk.
    change.maxAfter = (std::max)(change.maxAfter, appended ? copy.frame : start);
    return target;
}
struct BoneTailView {
    const KeyPlan& plan;const bone_scale::AuthoringState& scale;
    bone_curve::NativeKeyView View()const noexcept{
        return {this,plan.capacity,[](const void* p,std::uint32_t slot)noexcept->const mdl::BoneKey*{
            const auto& plan=static_cast<const BoneTailView*>(p)->plan;if(slot>=plan.capacity)return nullptr;
            const auto found=plan.patches.find(slot);if(found!=plan.patches.end())return &found->second.after;
            if(slot<plan.initialCapacity)return &plan.model.boneKeys[slot];static const mdl::BoneKey empty{};return &empty;},
            [](const void* p,std::uint32_t slot,bone_scale::Matrix& value,bone_scale::Curve& curve)noexcept{
                const auto& target=*static_cast<const BoneTailView*>(p);if(slot>=target.plan.capacity)return false;
                value=target.scale.Key(int(slot));curve=target.scale.KeyCurve(int(slot));return true;}};
    }
};
std::vector<unsigned> BoneTailChain(const KeyPlan& plan,unsigned bone){
    plan.ValidateChain(bone);std::vector<unsigned> slots;unsigned index=bone;
    for(;;){slots.push_back(index);const auto key=plan.Read(index);if(!key.next)break;index=key.next;}return slots;
}
void BoneTailQuaternion(const bone_curve::Tracks& tracks,int frame,float* q){
    constexpr double pi=3.14159265358979323846;
    const double x=animation_curve::Evaluate(tracks[3],frame).value*pi/360,y=animation_curve::Evaluate(tracks[4],frame).value*pi/360,
        z=animation_curve::Evaluate(tracks[5],frame).value*pi/360;
    const double sx=std::sin(x),cx=std::cos(x),sy=std::sin(y),cy=std::cos(y),sz=std::sin(z),cz=std::cos(z);
    q[0]=float(cy*sx*cz+sy*cx*sz);q[1]=float(sy*cx*cz-cy*sx*sz);
    q[2]=float(cy*cx*sz-sy*sx*cz);q[3]=float(cy*cx*cz+sy*sx*sz);
}
bone_scale::Matrix BoneTailScale(const bone_curve::Tracks& tracks,int frame,bone_scale::Matrix matrix){
    for(unsigned row=0;row<3;++row){double norm=0;for(unsigned c=0;c<3;++c)norm+=double(matrix.v[row*3+c])*matrix.v[row*3+c];
        norm=std::sqrt(norm);const double value=animation_curve::Evaluate(tracks[6+row],frame).value;
        for(unsigned c=0;c<3;++c)matrix.v[row*3+c]=float(norm>1e-12?matrix.v[row*3+c]*value/norm:(c==row?value:0));}
    return matrix;
}
// Reproduce bone_curve::Write against the post-standard private pool. This
// participant never calls a live registrar, side-table swap or TLS import scope.
bool MirrorBoneTail(KeyPlan& plan,bone_scale::AuthoringState& scale,bone_curve::AuthoringState& curves,
    const bone_curve::VmdTrackImport& imported,std::set<unsigned>& marks,unsigned& maximum,std::string& error){
    if(!bone_curve::ValidateFreeTracks(imported.tracks,error))return false;
    const unsigned bone=unsigned(imported.bone);const auto oldSlots=BoneTailChain(plan,bone);
    std::set<int> frames;for(const auto& track:imported.tracks)for(const auto& key:track.keys)frames.insert(key.frame);
    for(auto slot:oldSlots)if(!frames.count(int(plan.Read(slot).frame))){error="The free-curve VMD overlaps existing bone motion.";return false;}
    // Every old frame is present. If the tail adds no keys, preserve the
    // standard import's selection, including an unselected zero anchor when
    // the motion starts later. The private pool can still contain old marks.
    const bool sameFrames=oldSlots.size()==frames.size();
    std::vector<mdl::BoneKey> original;original.reserve(oldSlots.size());
    std::vector<bone_scale::Matrix> matrices;std::vector<bone_scale::Curve> controls;
    for(auto index:oldSlots){original.push_back(plan.Read(index));matrices.push_back(scale.Key(int(index)));controls.push_back(scale.KeyCurve(int(index)));}
    std::vector<unsigned> slots=oldSlots;
    for(std::size_t index=plan.model.boneCount;slots.size()<frames.size()&&index<plan.capacity;++index)
        if(!plan.Read(unsigned(index)).frame&&std::find(oldSlots.begin(),oldSlots.end(),unsigned(index))==oldSlots.end())slots.push_back(unsigned(index));
    while(slots.size()<frames.size()){
        if(plan.capacity>=mdl::kBoneKeyCapacityLimit)throw std::bad_alloc();slots.push_back(unsigned(plan.capacity++));}
    std::size_t at=0,n=0;
    int previousFrame=-1;
    for(int frame:frames){while(at+1<original.size()&&original[at+1].frame<=unsigned(frame))++at;
        auto key=original[at];key.frame=unsigned(frame);
        if(!sameFrames)marks.insert(slots[n]);
        key.allocated=std::uint8_t(!sameFrames||marks.count(slots[n]));
        key.previous=n?slots[n-1]:0;key.next=n+1<frames.size()?slots[n+1]:0;
        for(unsigned c=0;c<3;++c)key.position[c]=float(animation_curve::Evaluate(imported.tracks[c],frame).value);
        BoneTailQuaternion(imported.tracks,frame,key.rotation);
        const bool existing=original[at].frame==unsigned(frame);
        const auto rate=bone_curve::MirrorTiming(imported.tracks,previousFrame,existing,key,
            existing?controls[at]:bone_scale::LinearCurve());
        auto matrix=matrices[at];
        if(at+1<original.size()){const float time=float(std::clamp((double(frame)-original[at].frame)/double(original[at+1].frame-original[at].frame),0.0,1.0));
            matrix=bone_scale::Interpolate(matrix,matrices[at+1],bone_scale::CurveTime(controls[at+1],time));}
        matrix=BoneTailScale(imported.tracks,frame,matrix);
        if(!bone_scale::Valid(matrix)){error="Invalid bone scale.";return false;}
        if(!scale.SetKey(int(slots[n]),matrix)||!scale.SetKeyCurve(int(slots[n]),rate))throw std::invalid_argument("bone tail scale storage");
        plan.Write(slots[n])=key;++n;previousFrame=frame;
    }
    for(std::size_t index=frames.size();index<oldSlots.size();++index){plan.Write(oldSlots[index])={};scale.ClearKey(int(oldSlots[index]));}
    const BoneTailView view{plan,scale};curves.Replace(imported.bone,imported.tracks,view.View());
    curves.SetQuaternionInterpolation(imported.bone,imported.quaternionInterpolation);
    maximum=(std::max)(maximum,unsigned(*frames.rbegin()));return true;
}
struct BoneTailResult {bool applied=false,skipped=false;std::set<unsigned> bones;};
bool ValidateTailCursorStorage(MMDApp& app,unsigned ownSlot)noexcept{
    if(ownSlot>=kModelSlotCount||!app.ModelSlot(ownSlot))return false;
    const auto& own=*mdl::Mdl(app.ModelSlot(ownSlot));
    struct Range{std::uintptr_t first=0,last=0;};std::array<Range,2> writes{};unsigned writeCount=0;
    const auto range=[](const void* p,std::size_t count,std::size_t size,Range& out)noexcept{const auto first=reinterpret_cast<std::uintptr_t>(p);
        if(!size||count>(UINTPTR_MAX-first)/size)return false;out={first,first+count*size};return true;};
    if(own.boneKeyCursors&&!range(own.boneKeyCursors,own.boneCount,sizeof(std::uint32_t),writes[writeCount++]))return false;
    if(own.boneTrackActive&&!range(own.boneTrackActive,own.boneCount,1,writes[writeCount++]))return false;
    if(writeCount==2&&writes[0].first<writes[1].last&&writes[1].first<writes[0].last)return false;
    if(!writeCount)return true;
    const auto protect=[&](const void* p,std::size_t count,std::size_t size)noexcept{if(!p||!count)return true;Range target;
        if(!range(p,count,size,target))return false;for(unsigned i=0;i<writeCount;++i)if(writes[i].first<target.last&&target.first<writes[i].last)return false;return true;};
    if(!protect(&app.state,1,sizeof app.state))return false;
    for(unsigned slot=0;slot<kModelSlotCount;++slot)if(app.ModelSlot(slot)){
        const auto& m=*mdl::Mdl(app.ModelSlot(slot));
        if(!protect(&m,1,sizeof m)||!protect(m.boneTable,m.boneCount,sizeof(mdl::BoneRecord))||
            !protect(m.bonePhysicsState,m.boneCount,1)||!protect(m.boneSelection,m.boneCount,1)||
            !protect(m.boneKeyIndices,m.boneCount,sizeof(std::uint32_t))||!protect(m.morphKeyIndices,m.morphCount,sizeof(std::uint32_t))||
            !protect(m.morphs,m.morphCount,sizeof(mdl::MorphRecord))||!protect(m.morphKeyCursors,m.morphCount,sizeof(std::uint32_t))||!protect(m.morphTrackActive,m.morphCount,1))return false;
        if(slot!=ownSlot&&(!protect(m.boneKeyCursors,m.boneCount,sizeof(std::uint32_t))||!protect(m.boneTrackActive,m.boneCount,1)))return false;
        if(m.boneKeys&&!protect(m.boneKeys,mdl::BoneKeyCapacity(m.boneKeys),sizeof(mdl::BoneKey)))return false;
        if(m.morphKeys&&mdl::MorphKeyPoolIdentity(m.morphKeys)&&!protect(m.morphKeys,mdl::MorphKeyCapacity(m.morphKeys),sizeof(mdl::MorphKey)))return false;
        if(m.displayKeys&&mdl::KeyPoolIdentity(m.displayKeys)){const auto capacity=mdl::KeyPoolCapacity(m.displayKeys);if(!protect(m.displayKeys,capacity,sizeof(mdl::DisplayKey)))return false;
            for(std::size_t i=0;i<capacity;++i)if(!protect(m.displayKeys[i].ikStates,m.ikChainCount,1)||!protect(m.displayKeys[i].selectorStates,m.boneOrderCount,sizeof(mdl::BoneReference)))return false;}
        if(!protect(m.ikChains,m.ikChainCount,sizeof(mdl::IkChain))||!protect(m.boneOrderTable,m.boneOrderCount,sizeof(mdl::BoneOrderEntry)))return false;
        if(m.ikChains)for(unsigned i=0;i<m.ikChainCount;++i)if(!protect(m.ikChains[i].links,m.ikChains[i].linkCount,sizeof(std::uint16_t)))return false;
    }
    return true;
}
BoneTailResult ApplyBoneTail(KeyPlan& plan,RegistrationChange& change,const ModelPasteSource& input,std::set<unsigned>& marks){
    BoneTailResult result;if(input.boneCurveBlock.empty())return result;
    std::string error;std::vector<bone_curve::VmdTrackImport> imports;
    if(!bone_curve::DecodeVmdTracks(change.model,input.boneCurveBlock.data(),input.boneCurveBlock.size(),int(input.frameOffset),
        input.curveTargetsResolved?&input.boneCurveTargets:nullptr,imports,error)){result.skipped=true;return result;}
    if(imports.empty())return result;
    // A failure in any bone abandons the complete author block, while the
    // earlier private standard+scale import remains available for publication.
    KeyPlan target=plan;auto scale=change.scaleAfter.Clone();auto curves=change.curveAfter->Clone();
    auto targetMarks=marks;auto maximum=change.maxAfter;
    try{for(const auto& imported:imports){
            if(!MirrorBoneTail(target,scale,*curves,imported,targetMarks,maximum,error)){result.skipped=true;return result;}
            result.bones.insert(unsigned(imported.bone));
        }}catch(const std::bad_alloc&){throw;}catch(const std::exception&){result.bones.clear();result.skipped=true;return result;}
    plan.patches.swap(target.patches);plan.reads.swap(target.reads);plan.capacity=target.capacity;
    change.scaleAfter=std::move(scale);change.curveAfter=std::move(curves);change.maxAfter=maximum;
    marks.swap(targetMarks);result.applied=true;return result;
}
}
MmsResult PlanBoneKeyPaste(MMDApp& app, unsigned slot, bool mirror,
    std::shared_ptr<HistoryChange>& out, ModelPasteFamilyResult* aggregate,
    std::shared_ptr<DisplayKeyDeletion> display) noexcept {
    out.reset();if(aggregate)*aggregate={};
    if(!ReadyForKeyPlan(app,slot))return MMS_E_NOT_READY;
    ModelPasteSource source;
    if(auto result=CaptureModelPasteSource(app,source,ModelPasteBones))return result;
    return PlanBoneKeyPaste(app,slot,mirror,source,out,aggregate,std::move(display));
}
MmsResult PlanBoneKeyPaste(MMDApp& app,unsigned slot,bool mirror,const ModelPasteSource& input,
    std::shared_ptr<HistoryChange>& out,ModelPasteFamilyResult* aggregate,
    std::shared_ptr<DisplayKeyDeletion> display,bool allowNegativePlayhead) noexcept {
    out.reset();
    if(aggregate)*aggregate={};
    if(auto result=ValidateModelPasteSource(input,ModelPasteBones))return result;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if(aggregate){aggregate->maxFrame=model.maxFrame;aggregate->searchCursor=model.searchCursor;}
        const auto displayOnly=[&]()->MmsResult {
            if(aggregate&&display) {
                if(auto result=PlanBoneDisplayEvaluation(app,slot,display,out,allowNegativePlayhead))return result;
                aggregate->change=out;
            }
            return MMS_OK;
        };
        const auto count = input.bones.size();
        if (!count&&input.boneCurveBlock.empty()) return displayOnly();
        if (count > mdl::kBoneKeyCapacityLimit || app.CurrentFrame() < (allowNegativePlayhead ? frame_limits::minimum : 0))
            return MMS_E_ARGUMENT;
        KeyPlan plan(model, true);
        const auto owners = ValidateOwners(plan);
        std::vector<std::string> names;
        const bool resolved=std::all_of(input.bones.begin(),input.bones.end(),[](const auto& record){return record.targetResolved;});
        auto change = NewKeyChange(app, slot);
        change->publishMetadata=aggregate==nullptr;
        change->preserveKeyMarks=aggregate!=nullptr;
        change->allowNegativePlayhead=allowNegativePlayhead;
        // Freeze the name table which selected the destination, including
        // unmatched names and the native suffix-only left/right search.
        for (unsigned bone = 0; bone < model.boneCount; ++bone) {
            const auto length = strnlen_s(model.boneTable[bone].name, sizeof(model.boneTable[bone].name));
            if (length == sizeof(model.boneTable[bone].name)&&!resolved) return MMS_E_ARGUMENT;
            names.emplace_back(model.boneTable[bone].name, length);
            std::array<char, 20> name{};
            std::memcpy(name.data(), model.boneTable[bone].name, name.size());
            change->pasteNames.push_back(name);
        }
        std::unordered_map<std::string_view, int> exactNameMap;
        exactNameMap.reserve(names.size());
        for (unsigned bone = 0; bone < names.size(); ++bone) {
            auto [it, inserted] = exactNameMap.emplace(names[bone], int(bone));
            if (!inserted) it->second = -2;
        }
        const auto find = [&](std::string_view source) -> int {
            if (mirror) for (const auto& markers : {std::pair<const char*, const char*>{"\x8d\xb6", "\x89\x45"},
                                                   {"\x89\x45", "\x8d\xb6"}}) {
                const auto hit = source.find(markers.first);
                if (hit == std::string_view::npos) continue;
                int target = -1;
                for (unsigned bone = 0; bone < names.size(); ++bone) {
                    const auto other = names[bone].find(markers.second);
                    if (other != std::string::npos && source.substr(hit + 2) == std::string_view(names[bone]).substr(other + 2)) {
                        if (target >= 0) return -2;
                        target = int(bone);
                    }
                }
                if (target >= 0) return target;
            }
            const auto it = exactNameMap.find(source);
            return it == exactNameMap.end() ? -1 : it->second;
        };
        struct Copy { RangeKeyCopy key; bone_scale::Curve curve; };
        std::vector<Copy> copies;
        copies.reserve(count);
        std::set<unsigned> rules;
        for (unsigned index = 0; index < count; ++index) {
            const auto& record=input.bones[index];const auto& source=record.key;
            const auto length = strnlen_s(source.name, sizeof(source.name));
            unsigned frame;
            if ((!record.targetResolved&&length == sizeof(source.name)) || !frame_limits::Add(int(input.frameOffset), source.frame, frame)) return MMS_E_ARGUMENT;
            const int bone=record.targetResolved?record.targetIndex:find(std::string_view(source.name,length));
            // Unrelated duplicate names are harmless. Every destination used
            // by this paste, including suffix-based mirror mapping, must be unique.
            if (bone == -2) return MMS_E_ARGUMENT;
            if (bone < 0) continue;
            if(unsigned(bone)>=model.boneCount)return MMS_E_ARGUMENT;
            Copy copy{{unsigned(bone),frame,{},record.scale},record.scaleCurve};
            if(mirror)for(int axis:{1,2,3,6})copy.key.scale.v[axis]=-copy.key.scale.v[axis];
            std::memcpy(copy.key.key.position, source.position, sizeof(source.position));
            std::memcpy(copy.key.key.rotation, source.rotation, sizeof(source.rotation));
            std::memcpy(copy.key.key.interpolation, source.interpolation, sizeof(source.interpolation));
            copy.key.key.physicsDisabled = source.physicsDisabled;
            for (float value : copy.key.key.position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            for (float value : copy.key.key.rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            for (auto value : copy.key.key.interpolation) if (value > 127) return MMS_E_ARGUMENT;
            for(auto value:copy.curve)if(value>127)return MMS_E_ARGUMENT;
            if (!bone_scale::Valid(copy.key.scale)) return MMS_E_ARGUMENT;
            if (mirror) {
                copy.key.key.position[0] = -copy.key.key.position[0];
            }
            rules.insert(unsigned(bone));
            if (!PrepareRangeRotation(model, copy.key, rules, mirror)) return MMS_E_NOT_READY;
            copies.push_back(copy);
        }
        if (copies.empty()&&input.boneCurveBlock.empty()) {
            if(aggregate&&!display) {
                FinishKeyPlan(plan,*change,owners);
                out=change;aggregate->change=std::move(change);
                return MMS_OK;
            }
            return displayOnly();
        }
        if(!aggregate) {
            ClearAuxiliaryMarks(*change);
            for (unsigned index = 0; index < plan.initialCapacity; ++index)
                if (model.boneKeys[index].allocated) plan.Write(index, false).allocated = 0;
        }
        std::set<unsigned> pastedSlots;
        CurveRegistrations registrations;
        std::vector<unsigned> boneCursors(model.boneCount);
        for (unsigned b = 0; b < model.boneCount; ++b) boneCursors[b] = b;
        unsigned cursor = model.boneCount;
        while (cursor < plan.capacity && plan.Read(cursor).frame) ++cursor;
        for (const auto& copy : copies) {
            const auto target = InsertRangeCopy(plan, copy.key, input.frameOffset, cursor, *change,
                &boneCursors[copy.key.owner]);
            pastedSlots.insert(target);
            registrations[copy.key.owner].push_back(int(copy.key.frame));
            // Mirror registrar writes translation even for rotation-only bones.
            if (mirror) std::memcpy(plan.Write(target).position, copy.key.key.position, sizeof(copy.key.key.position));
            if (!change->scaleAfter.SetKeyCurve(int(target), copy.curve)) return MMS_E_ARGUMENT;
        }
        const auto registrationMaximum=change->maxAfter;
        const auto tail=ApplyBoneTail(plan,*change,input,pastedSlots);
        bool tailCursorChanged=false;
        if(tail.applied){if(!ValidateTailCursorStorage(app,slot))return MMS_E_ARGUMENT;change->tailCursorTable=model.boneKeyCursors;change->tailActiveTable=model.boneTrackActive;
            change->tailInitialFrame=app.CurrentFrame();
            for(auto bone:tail.bones){registrations.erase(bone);rules.insert(bone);
                change->tailCursors.push_back({bone,model.boneKeyCursors?model.boneKeyCursors[bone]:0,
                    static_cast<unsigned char>(model.boneTrackActive?model.boneTrackActive[bone]:0)});
                tailCursorChanged|=(model.boneKeyCursors&&model.boneKeyCursors[bone]!=bone)||(model.boneTrackActive&&model.boneTrackActive[bone]!=1);}}
        // Ordinary paste resets the shared cursor to the display pool even
        // when that clipboard is empty; mirror paste keeps the bone cursor.
        if (!mirror&&!aggregate&&!input.forceDestination) {
            cursor = 1;
            while (cursor < change->displayCapacity && model.displayKeys[cursor].frame) ++cursor;
        }
        change->searchAfter = tail.applied?int(model.boneCount):int(cursor);
        // Pasting does not update the last-registration UI marker.
        CaptureRules(*change, rules);
        const bool changed=FinishKeyPlan(plan,*change,owners,registrations);
        if(tail.applied){change->evaluationBones.insert(change->evaluationBones.end(),tail.bones.begin(),tail.bones.end());
            std::sort(change->evaluationBones.begin(),change->evaluationBones.end());
            change->evaluationBones.erase(std::unique(change->evaluationBones.begin(),change->evaluationBones.end()),change->evaluationBones.end());}
        AttachDisplay(*change,std::move(display));
        if(aggregate) {
            aggregate->hasKeys=!copies.empty()||tail.applied;aggregate->maxFrame=change->maxAfter;aggregate->searchCursor=change->searchAfter;
            aggregate->markedSlots.assign(pastedSlots.begin(),pastedSlots.end());
            aggregate->overridesSearchCursor=tail.applied;aggregate->curveBlockSkipped=tail.skipped;
            if(tail.applied){aggregate->hasRegistrationExtent=true;aggregate->registrationMaxFrame=registrationMaximum;}
            aggregate->dataChanged=change->scaleChanged||change->curvesChanged||tailCursorChanged;
            for(const auto& patch:change->keys)aggregate->dataChanged|=!SameKeyData(patch.before,patch.after);
            // An unchanged source family still participates when another family
            // changes, so its selection and target display sampling are retained.
            out=change;aggregate->change=std::move(change);
        } else if(changed||tailCursorChanged||change->display||change->searchBefore!=change->searchAfter||change->maxBefore!=change->maxAfter)
            out=std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanBoneKeyPayload(MMDApp& app, unsigned slot, const std::vector<BoneKeyPayloadEdit>& edits,
    std::shared_ptr<HistoryChange>& out, uint32_t& registeredMaximum) noexcept {
    out.reset();
    registeredMaximum = 0;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        KeyPlan plan(model);
        const auto owners = ValidateOwners(plan);
        const mdl::BoneKey empty{};
        for (const auto& edit : edits) {
            if (edit.slot >= plan.capacity || plan.patches.count(edit.slot)) return MMS_E_UNSUPPORTED;
            const auto& after = edit.after;
            const auto live = plan.Read(edit.slot);
            const auto owner = owners.find(edit.slot);
            const bool fresh = owner == owners.end();
            const bool removing = !fresh && edit.slot >= model.boneCount && !after.frame;
            if (edit.bone != UINT32_MAX) {
                if (edit.bone >= model.boneCount || (edit.insert && edit.remove) ||
                    ((edit.insert || edit.remove) && edit.slot < model.boneCount)) return MMS_E_ARGUMENT;
                if (fresh != edit.insert || (!fresh && owner->second != edit.bone)) return MMS_E_STALE;
                if (edit.remove != removing) return MMS_E_ARGUMENT;
            }
            if (removing) {
                if (!SameKeyData(live, edit.before) || live.allocated != edit.before.allocated) return MMS_E_STALE;
                if (after.previous || after.next || after.allocated > 1) return MMS_E_UNSUPPORTED;
                plan.Write(edit.slot) = empty;
                plan.patches.at(edit.slot).writeMark = true;
                continue;
            }
            if (fresh) {
                if (live.frame || live.allocated || std::memcmp(&edit.before, &empty, sizeof(empty))) return MMS_E_STALE;
                if (!after.frame || after.allocated > 1 || after.physicsDisabled > 1) return MMS_E_ARGUMENT;
            } else {
                if (!SameKeyData(live, edit.before)) return MMS_E_STALE;
                if (after.allocated != edit.before.allocated && live.allocated != edit.before.allocated)
                    return MMS_E_STALE;
                if ((after.allocated != edit.before.allocated && after.allocated > 1) ||
                    (after.physicsDisabled != edit.before.physicsDisabled && after.physicsDisabled > 1))
                    return MMS_E_ARGUMENT;
                if (edit.slot < model.boneCount && (after.frame || after.previous != edit.before.previous))
                    return MMS_E_UNSUPPORTED;
            }
            if (std::memcmp(after.reserved, edit.before.reserved, sizeof(after.reserved)))
                return MMS_E_UNSUPPORTED;
            for (float value : after.position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            double lengthSquared = 0;
            for (float value : after.rotation) {
                if (!std::isfinite(value)) return MMS_E_ARGUMENT;
                lengthSquared += double(value) * value;
            }
            if (std::memcmp(after.rotation, edit.before.rotation, sizeof(after.rotation)) &&
                (lengthSquared < 1e-12 || lengthSquared > 1e12)) return MMS_E_ARGUMENT;
            for (size_t point = 0; point < sizeof(after.interpolation); ++point)
                if (after.interpolation[point] > 127 && after.interpolation[point] != edit.before.interpolation[point])
                    return MMS_E_ARGUMENT;
            auto& staged = plan.Write(edit.slot);
            staged = after;
            const bool writeMark = fresh || after.allocated != edit.before.allocated;
            if (!writeMark) staged.allocated = live.allocated;
            plan.patches.at(edit.slot).writeMark = writeMark;
        }
        const auto finalOwners = ValidateOwners(plan);
        // An unreachable slot can still contain a complete old key. A link
        // alone must never resurrect that data as an implicit insertion.
        for (const auto& entry : finalOwners)
            if (!owners.count(entry.first) && !plan.patches.count(entry.first)) return MMS_E_UNSUPPORTED;
        for (const auto& edit : edits) {
            if (edit.bone == UINT32_MAX) continue;
            const auto target = finalOwners.find(edit.slot);
            if (edit.remove ? target != finalOwners.end() :
                target == finalOwners.end() || target->second != edit.bone) return MMS_E_ARGUMENT;
        }
        for (const auto& [index, bone] : owners) {
            const auto target = finalOwners.find(index);
            if (target == finalOwners.end()) {
                const auto patch = plan.patches.find(index);
                if (patch == plan.patches.end() || patch->second.after.frame) return MMS_E_UNSUPPORTED;
            } else if (target->second != bone) {
                return MMS_E_UNSUPPORTED;
            }
        }
        std::set<unsigned> affected;
        CurveRegistrations registrations;
        auto change = NewKeyChange(app, slot);
        change->publishMetadata = false;
        change->publishGlobalMaximum = false;
        change->preserveKeyMarks = true;
        change->publishOccupancyMarks = true;
        change->useSeekPhysics = true;
        uint32_t maximum = 0;
        bool moved = false;
        for (const auto& item : plan.patches) {
            const auto index = item.first;
            const auto target = finalOwners.find(index);
            const auto source = owners.find(index);
            if (target == finalOwners.end()) {
                if (source == owners.end()) return MMS_E_UNSUPPORTED;
                affected.insert(source->second);
                change->scaleAfter.ClearKey(int(index));
                change->publishMetadata = true;
                change->searchAfter = (std::min)(change->searchAfter, int(index));
                continue;
            }
            const auto bone = target->second;
            affected.insert(bone);
            const auto frame = item.second.after.frame;
            if (source != owners.end()) {
                if (frame != item.second.before.frame) {
                    moved = true;
                    maximum = (std::max)(maximum, frame);
                }
                continue;
            }
            if (!change->scaleAfter.RegisterKey(int(index), bone_scale::Sample(change->model, int(bone), frame), true))
                return MMS_E_ARGUMENT;
            registrations[bone].push_back(int(frame));
            maximum = (std::max)(maximum, frame);
        }
        if (maximum || change->publishMetadata) {
            change->publishMetadata = true;
            change->maxAfter = (std::max)(change->maxBefore, maximum);
            if (change->searchAfter >= int(model.boneCount)) {
                auto cursor = unsigned(change->searchAfter);
                while (cursor < plan.capacity) {
                    plan.reads.insert(cursor);
                    if (!plan.Read(cursor).frame) break;
                    ++cursor;
                }
                change->searchAfter = int(cursor);
            }
        }
        CurveFrameMaps frameMaps;
        if (moved) {
            // Match retained endpoints by slot even when a move changes both
            // the ordering and the key payload in the same callback.
            for (const auto& [index, bone] : owners) {
                if (affected.count(bone) && finalOwners.count(index))
                    frameMaps[bone].push_back({int(model.boneKeys[index].frame), int(plan.Read(index).frame)});
            }
        }
        // The ownership scans span all tracks. Only the source tracks used
        // by this edit contribute payload dependencies to its candidate.
        for (const auto& [index, bone] : owners)
            if (affected.count(bone)) plan.reads.insert(index);
        if (FinishValidatedKeyPlan(plan, *change, owners, finalOwners, registrations, moved ? &frameMaps : nullptr)) {
            const auto remember = [&](const KeyOwners& tracks, auto& guards, auto side) {
                const auto& keys = change->keys;
                for (unsigned i = 0; i < keys.size(); ++i) {
                    if (keys[i].slot < model.boneCount || !(keys[i].*side).frame) continue;
                    guards.push_back({tracks.at(keys[i].slot), i});
                }
                std::sort(guards.begin(), guards.end(), [&](const auto& a, const auto& b) {
                    return a.bone != b.bone ? a.bone < b.bone :
                        (keys[a.patch].*side).frame < (keys[b.patch].*side).frame;
                });
            };
            remember(owners, change->ownersBefore, &KeyPatch::before);
            remember(finalOwners, change->ownersAfter, &KeyPatch::after);
            change->resetPhysics = !change->evaluationBones.empty();
            change->observeAuthoring = change->resetPhysics;
            if (change->resetPhysics) CaptureRules(*change, affected);
            registeredMaximum = maximum;
            out = std::move(change);
        }
        return MMS_OK;
    });
}
MmsResult SplitSignedBoneMotionRange(int first, int last, const std::vector<BoneMotionRangeTrack>& tracks,
    std::vector<BoneMotionRangeTrack>& positive, std::vector<BoneMotionRangeTrack>& negative) noexcept {
    return Boundary([&]() -> MmsResult {
        if (first < frame_limits::minimum || last > frame_limits::maximum || first > last) return MMS_E_ARGUMENT;
        std::set<unsigned> bones;
        if (last >= 0) positive.reserve(tracks.size());
        if (first < 0) negative.reserve(tracks.size());
        for (const auto& track : tracks) {
            if (!bones.insert(track.bone).second || (track.count && !track.keys)) return MMS_E_ARGUMENT;
            int previous = first - 1;
            uint32_t split = 0;
            for (uint32_t i = 0; i < track.count; ++i) {
                const auto& key = track.keys[i];
                constexpr auto allowed = MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS |
                    MMS_MOTION_KEY_PHYSICS_KNOWN | MMS_MOTION_KEY_PHYSICS_DISABLED;
                if (!Valid(&key) || key.reserved || (key.flags & ~allowed) || key.frame <= previous || key.frame > last)
                    return MMS_E_ARGUMENT;
                previous = key.frame;
                if (key.frame < 0) ++split;
            }
            if (first < 0) negative.push_back({track.bone, track.keys, split});
            if (last >= 0) positive.push_back({track.bone, track.count ? track.keys + split : nullptr, track.count - split});
        }
        return MMS_OK;
    });
}

MmsResult PlanBoneMotionRange(MMDApp& app, unsigned slot, int first, int last,
    const std::vector<BoneMotionRangeTrack>& tracks, std::shared_ptr<HistoryChange>& out,
    bool signedCandidate, uint32_t* aggregateMaximum, const unsigned* bakeDisplayExtent, uint32_t morphExtent) noexcept {
    out.reset();
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        if (first < 0 || last < first || last > frame_limits::maximum) return MMS_E_ARGUMENT;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        std::set<unsigned> bones;
        for (const auto& track : tracks) {
            if (track.bone >= model.boneCount || !bones.insert(track.bone).second ||
                (track.count && !track.keys) || (!first && (!track.count || track.keys[0].frame))) return MMS_E_ARGUMENT;
            int previous = first - 1;
            for (uint32_t i = 0; i < track.count; ++i) {
                const auto& key = track.keys[i];
                constexpr auto required = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN;
                constexpr auto allowed = required | MMS_MOTION_KEY_PHYSICS_DISABLED | MMS_MOTION_KEY_SELECTED;
                if (!Valid(&key) || key.h.minor || key.reserved || (key.flags & required) != required ||
                    (key.flags & ~allowed) || key.frame <= previous || key.frame > last) return MMS_E_ARGUMENT;
                previous = key.frame;
            }
        }

        KeyPlan plan(model, true);
        const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        change->deletionRecord=change->signedRangeEdit=signedCandidate;
        change->batchMotionRange = aggregateMaximum != nullptr;
        change->publishGlobalMaximum = !change->batchMotionRange;
        change->preserveKeyMarks = true;
        change->publishOccupancyMarks = true;
        change->useSeekPhysics = true;
        unsigned freeSlot = model.boneCount;
        std::vector<unsigned> removed;
        for (const auto& track : tracks) {
            const auto old = BoneTailChain(plan, track.bone);
            std::vector<unsigned> ordered;
            auto current = old.begin();
            while (current != old.end() && plan.Read(*current).frame < unsigned(first)) ordered.push_back(*current++);
            for (uint32_t i = 0; i < track.count; ++i) {
                const auto& key = track.keys[i];
                const unsigned frame = unsigned(key.frame);
                while (current != old.end() && plan.Read(*current).frame < frame) removed.push_back(*current++);
                const bool fresh = current == old.end() || plan.Read(*current).frame != frame;
                unsigned target;
                if (fresh) {
                    while (uint64_t(freeSlot) < mdl::kBoneKeyCapacityLimit &&
                           (plan.Read(freeSlot).frame || plan.Read(freeSlot).allocated)) ++freeSlot;
                    if (uint64_t(freeSlot) >= mdl::kBoneKeyCapacityLimit) return MMS_E_MEMORY;
                    target = freeSlot++;
                    plan.capacity = (std::max)(plan.capacity, std::size_t(target) + 1);
                } else target = *current++;

                auto& native = plan.Write(target);
                const auto retained = native;
                if (fresh) native = {};
                if(fresh&&bakeDisplayExtent)native.allocated=1;
                native.frame = frame;
                const auto convert = [](double value) {
                    if (!std::isfinite(value) || std::abs(value) > (std::numeric_limits<float>::max)())
                        throw std::invalid_argument("bone motion key value");
                    return static_cast<float>(value);
                };
                std::transform(std::begin(key.position), std::end(key.position), native.position, convert);
                std::transform(std::begin(key.rotation), std::end(key.rotation), native.rotation, convert);
                double lengthSquared = 0;
                for (float value : native.rotation) lengthSquared += double(value) * value;
                if ((fresh || std::memcmp(retained.rotation, native.rotation, sizeof(native.rotation))) &&
                    (lengthSquared < 1e-12 || lengthSquared > 1e12)) return MMS_E_ARGUMENT;
                for (size_t n = 0; n < sizeof(native.interpolation); ++n) {
                    if (key.interpolation[n] > 127 && (fresh || key.interpolation[n] != native.interpolation[n]))
                        return MMS_E_ARGUMENT;
                    native.interpolation[n] = key.interpolation[n];
                }
                native.physicsDisabled = (key.flags & MMS_MOTION_KEY_PHYSICS_DISABLED) != 0;
                bone_scale::Matrix scale;
                bone_scale::Curve curve;
                std::transform(std::begin(key.scale), std::end(key.scale), scale.v.begin(), convert);
                std::copy_n(key.scaleInterpolation, curve.size(), curve.begin());
                if (std::any_of(curve.begin(), curve.end(), [](uint8_t value) { return value > 127; }) ||
                    !change->scaleAfter.RegisterKey(int(target), scale, fresh) ||
                    !change->scaleAfter.SetKeyCurve(int(target), curve)) return MMS_E_ARGUMENT;
                ordered.push_back(target);
                change->maxAfter = (std::max)(change->maxAfter, frame);
                change->lastAfter = (std::max)(change->lastAfter, frame);
            }
            while (current != old.end() && plan.Read(*current).frame <= unsigned(last)) removed.push_back(*current++);
            ordered.insert(ordered.end(), current, old.end());
            if (ordered.empty() || ordered.front() != track.bone) return MMS_E_ARGUMENT;
            for (size_t i = 0; i < ordered.size(); ++i) {
                auto key = plan.Read(ordered[i]);
                const auto previous = i ? ordered[i - 1] : key.previous;
                const auto next = i + 1 < ordered.size() ? ordered[i + 1] : 0;
                if (key.previous != previous || key.next != next) {
                    key.previous = previous;
                    key.next = next;
                    plan.Write(ordered[i]) = key;
                }
            }
        }
        for (const auto index : removed) {
            plan.Write(index) = {};
            change->scaleAfter.ClearKey(int(index));
            change->searchAfter = (std::min)(change->searchAfter, int(index));
        }
        if (change->searchAfter >= int(model.boneCount)) {
            auto cursor = unsigned(change->searchAfter);
            while (cursor < plan.capacity && (plan.Read(cursor).frame || plan.Read(cursor).allocated)) ++cursor;
            change->searchAfter = int(cursor);
        }
        CaptureRules(*change, bones);
        const std::pair<int,int> range{first,last};
        BakedAuthors authors;
        for(const auto& track:tracks)if(track.bakedAuthor)authors.emplace(track.bone,track.bakedAuthor);
        const bool changed=FinishKeyPlan(plan,*change,owners,{},nullptr,false,&range,authors.empty()?nullptr:&authors);
        if(!changed&&(!bakeDisplayExtent||*bakeDisplayExtent<=change->maxBefore))return MMS_OK;
        change->maxAfter = (std::max)(change->maxAfter, morphExtent);
        change->lastAfter = (std::max)(change->lastAfter, morphExtent);
        if(bakeDisplayExtent){
            change->maxAfter=(std::max)(change->maxAfter,*bakeDisplayExtent);
            change->lastAfter=(std::max)(change->lastAfter,*bakeDisplayExtent);
        }
        if (!change->batchMotionRange && !BoundNativePoseHistory(&app)) {
            const auto receipt = legacy_undo::Capture(model);
            if (!receipt) return MMS_E_NOT_READY;
            change->ordinaryMotionCursor = receipt;
        }
        if (model.boneKeyCursors || model.boneTrackActive) {
            if (!ValidateTailCursorStorage(app, slot)) return MMS_E_ARGUMENT;
            change->tailCursorTable = model.boneKeyCursors;
            change->tailActiveTable = model.boneTrackActive;
            change->tailInitialFrame = app.CurrentFrame();
            for (auto bone : change->evaluationBones) {
                const auto cursor = model.boneKeyCursors ? model.boneKeyCursors[bone] : bone;
                if (model.boneKeyCursors && (!model.boneTrackActive || model.boneTrackActive[bone])) {
                    const auto found = owners.find(cursor);
                    if (found == owners.end() || found->second != bone) return MMS_E_ARGUMENT;
                }
                const auto active = model.boneTrackActive ? model.boneTrackActive[bone] : 0;
                change->tailCursors.push_back({bone, cursor, static_cast<unsigned char>(active)});
            }
        }
        if (aggregateMaximum) *aggregateMaximum = (std::max)(*aggregateMaximum, change->lastAfter);
        out = std::move(change);
        return MMS_OK;
    });
}

MmsResult PlanBoneInterpolationEdit(MMDApp& app, unsigned slot, const BoneInterpolationOptions& options,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if ((options.channels & ~31u) || options.handle > 2 || (!options.handle && options.link)) return MMS_E_ARGUMENT;
    const unsigned first = options.handle == 2 ? 2 : 0, end = options.handle == 1 ? 2 : 4;
    for (unsigned channel = 0; channel < options.values.size(); ++channel)
        if (options.channels & (1u << channel))
            for (unsigned point = first; point < end; ++point)
                if (options.values[channel][point] > 127) return MMS_E_ARGUMENT;
    bool signedSelection = false;
    const auto result = Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!options.channels) return MMS_OK;
        signedSelection = negative_frames::HasSelectedInterpolationKey(app, app.ModelSlot(slot));
        KeyPlan plan(model, true);
        auto marked = std::count_if(model.boneKeys, model.boneKeys + plan.capacity,
            [](const mdl::BoneKey& key) { return key.allocated != 0; });
        if (!marked) return MMS_OK;
        const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        const auto original = [&](unsigned index, unsigned channel) -> bone_scale::Curve {
            if (channel == 4) return change->scaleBefore.KeyCurve(int(index));
            const auto* p = model.boneKeys[index].interpolation + channel;
            return {p[0], p[4], p[8], p[12]};
        };
        // Visit each destination once. Validated links are reciprocal, so a
        // start drag arrives from the next key, an end drag from the previous.
        // Clamp against the destination's own new handle, independent of slot
        // order, before publishing the new controls.
        const bool start = options.handle == 1;
        for (const auto& owner : owners) {
            const auto index = owner.first;
            const auto& key = model.boneKeys[index];
            const auto source = start ? key.next : key.previous;
            const bool linked = options.link && key.frame && (!start || source) && model.boneKeys[source].allocated;
            if (!key.allocated && !linked) continue;
            if (key.allocated) --marked;
            mdl::BoneKey* target = nullptr;
            for (unsigned channel = 0; channel < options.values.size(); ++channel) {
                if (!(options.channels & (1u << channel))) continue;
                const auto& value = options.values[channel];
                const auto before = original(index, channel);
                auto curve = before;
                if (key.allocated)
                    std::copy(value.begin() + first, value.begin() + end, curve.begin() + first);
                if (linked) {
                    const auto from = original(source, channel);
                    if (from[first] != value[first] || from[first + 1] != value[first + 1])
                        interpolation_link::Mirror(curve, value, start);
                }
                if (curve == before) continue;
                // Scale-only edits also need a sparse slot for free-curve reconciliation.
                if (!target) target = &plan.Write(index);
                if (channel == 4) {
                    if (!change->scaleAfter.SetKeyCurve(int(index), curve)) return MMS_E_ARGUMENT;
                } else {
                    for (unsigned point = 0; point < 4; ++point)
                        target->interpolation[point * 4 + channel] = curve[point];
                }
            }
        }
        if (marked) return MMS_E_ARGUMENT; // Marked slot outside all validated bone chains.
        if (plan.patches.empty()) return MMS_OK;
        const bool changed = FinishKeyPlan(plan, *change, owners);
        // The old apply/reset buttons only repaint the interpolation panel.
        // Keep their no-seek semantics in both history directions as well.
        change->evaluationBones.clear();
        change->publishMetadata = false;
        change->preserveKeyMarks = true;
        change->positiveRateOnly = !signedSelection;
        if (changed) out = std::move(change);
        return MMS_OK;
    });
    if (result || !signedSelection) return result;
    return negative_frames::JoinRateEdit(app, slot, options.channels, options.handle,
                                        options.link, options.values.data(), out);
}
MmsResult PlanBoneKeyMultiply(MMDApp& app, unsigned slot, const BoneMultiplyOptions& options,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    bool changed = false, rotate = false, resize = false;
    for (unsigned lane = 0; lane < 9; ++lane) {
        if (!std::isfinite(options.scale[lane]) || !std::isfinite(options.offset[lane])) return MMS_E_ARGUMENT;
        if (options.scale[lane] != 1.f || options.offset[lane] != 0.f) {
            changed = true; rotate |= lane >= 3 && lane < 6; resize |= lane >= 6;
        }
    }
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!changed || !AnyMarks(model.boneKeys, mdl::BoneKeyCapacity(model.boneKeys))) return MMS_OK;
        KeyPlan plan(model, true); const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        auto& api = d3dx::Get();
        if (rotate && !api.Load()) return MMS_E_NOT_READY;
        constexpr float pi = 3.141592f;
        auto add = options.offset;
        add[3] *= pi / 180.f; add[4] *= -pi / 180.f; add[5] *= -pi / 180.f;
        for (std::size_t index = 0; index < plan.capacity; ++index) {
            const auto original = model.boneKeys[index];
            if (!original.allocated) continue;
            if (!owners.count(unsigned(index))) return MMS_E_ARGUMENT;
            auto target = original;
            for (unsigned axis = 0; axis < 3; ++axis) {
                if (options.scale[axis] != 1.f || add[axis] != 0.f)
                    target.position[axis] = target.position[axis] * options.scale[axis] + add[axis];
                if (!std::isfinite(target.position[axis])) return MMS_E_ARGUMENT;
            }
            auto stretch = change->scaleBefore.Key(int(index));
            if (resize) {
                for (unsigned axis = 0; axis < 3; ++axis) {
                    if (options.scale[axis + 6] == 1.f && add[axis + 6] == 0.f) continue;
                    double length = 0;
                    for (unsigned column = 0; column < 3; ++column)
                        length += double(stretch.v[axis * 3 + column]) * stretch.v[axis * 3 + column];
                    length = std::sqrt(length);
                    const double result = length * options.scale[axis + 6] + add[axis + 6];
                    if (!(length > 0) || !(result > 0) || !std::isfinite(result)) return MMS_E_ARGUMENT;
                    for (unsigned column = 0; column < 3; ++column)
                        stretch.v[axis * 3 + column] = float(stretch.v[axis * 3 + column] * result / length);
                }
                if (!bone_scale::Valid(stretch)) return MMS_E_ARGUMENT;
            }
            if (rotate) {
                for (float value : target.rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
                d3dx::D3DXMATRIXF matrix{}, rotation{}, axisMatrix{};
                api.matrixRotationQuaternion(&matrix, target.rotation);
                const float x = std::asin(std::fmax(-1.f, std::fmin(1.f, -matrix.m[2][1])));
                float y = std::atan2(matrix.m[2][0], matrix.m[2][2]);
                float z = std::atan2(matrix.m[0][1], matrix.m[1][1]);
                if (std::fabs(std::cos(x)) < 1e-6f) {
                    z += matrix.m[0][1] > 0.f ? pi : -pi;
                    y += matrix.m[2][0] > 0.f ? pi : -pi;
                }
                api.rotZ(&rotation, z * options.scale[5] + add[5]);
                api.rotX(&axisMatrix, x * options.scale[3] + add[3]);
                api.multiply(&rotation, &rotation, &axisMatrix);
                api.rotY(&axisMatrix, y * options.scale[4] + add[4]);
                api.multiply(&rotation, &rotation, &axisMatrix);
                api.quatFromMatrix(target.rotation, &rotation);
                for (float value : target.rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            }
            const bool scaleChanged = stretch != change->scaleBefore.Key(int(index));
            if (!std::memcmp(&original, &target, sizeof(target)) && !scaleChanged) continue;
            plan.Write(unsigned(index)) = target;
            if (scaleChanged && !change->scaleAfter.SetKey(int(index), stretch)) return MMS_E_ARGUMENT;
        }
        if (plan.patches.empty()) return MMS_OK;
        const bool authored = FinishKeyPlan(plan, *change, owners);
        change->publishMetadata = false; change->preserveKeyMarks = true;
        CaptureRules(*change, std::set<unsigned>(change->evaluationBones.begin(), change->evaluationBones.end()));
        if (authored) out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanBoneCenterOffset(MMDApp& app, unsigned slot, const std::array<float, 3>& offset,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    for (float value : offset) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        // Besides avoiding needless work, this preserves negative zero bits.
        if (offset[0] == 0 && offset[1] == 0 && offset[2] == 0) return MMS_OK;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!AnyMarks(model.boneKeys, mdl::BoneKeyCapacity(model.boneKeys))) return MMS_OK;
        KeyPlan plan(model, true);
        const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        for (std::size_t index = 0; index < plan.capacity; ++index) {
            if (!model.boneKeys[index].allocated) continue;
            const auto owner = owners.find(unsigned(index));
            if (owner == owners.end()) return MMS_E_ARGUMENT;
            if (model.boneTable[owner->second].parent != -1) continue;
            auto target = model.boneKeys[index];
            for (unsigned axis = 0; axis < offset.size(); ++axis) {
                if (offset[axis] == 0) continue;
                // Keep the legacy float += rounding, without a double step.
                target.position[axis] += offset[axis];
                if (!std::isfinite(target.position[axis])) return MMS_E_ARGUMENT;
            }
            if (std::memcmp(target.position, model.boneKeys[index].position, sizeof(target.position)))
                plan.Write(unsigned(index)) = target;
        }
        if (plan.patches.empty()) return MMS_OK;
        const bool changed = FinishKeyPlan(plan, *change, owners);
        change->publishMetadata = false;
        change->preserveKeyMarks = true;
        if (changed) {
            std::shared_ptr<HistoryChange> guarded = std::move(change);
            if (auto result = WrapCenterOffsetParentDependencies(app, slot, guarded)) return result;
            out = std::move(guarded);
        }
        return MMS_OK;
    });
}
MmsResult PlanBoneFrameLine(MMDApp& app, unsigned slot, int frame, bool insert, bool automaticInterpolation,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (frame < 0 || frame > frame_limits::maximum) return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        KeyPlan plan(model, true); const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        std::map<std::pair<unsigned,unsigned>,unsigned> retained;
        for(const auto& owner:owners){const auto& key=model.boneKeys[owner.first];unsigned target=key.frame;
            if(owner.first>=model.boneCount&&key.frame>=unsigned(frame)){
                if(insert){if(key.frame>=unsigned(frame_limits::maximum))return MMS_E_ARGUMENT;target=key.frame+1;}
                else {if(key.frame==unsigned(frame))continue;target=key.frame-1;}
            }
            // Removing line zero may merge the former frame-one row into its
            // root. That source row owns the retained authored endpoint too.
            retained[{owner.second,target}]=key.frame;
        }
        const auto clear = [](mdl::BoneKey& key) {
            key.frame = 0; key.allocated = 0;
            std::memset(key.position, 0, sizeof(key.position));
            key.rotation[0] = key.rotation[1] = key.rotation[2] = 0; key.rotation[3] = 1;
        };
        std::size_t sourceKeyCount = 0;
        for (std::size_t index=model.boneCount;index<plan.capacity;++index) {
            if (!model.boneKeys[index].frame) continue;
            ++sourceKeyCount;
            const auto key = plan.Read(unsigned(index));
            if (!key.frame || key.frame < unsigned(frame)) continue;
            if (owners.find(unsigned(index)) == owners.end()) return MMS_E_ARGUMENT;
            if (insert) {
                if (key.frame >= unsigned(frame_limits::maximum)) return MMS_E_ARGUMENT;
                plan.Write(unsigned(index)).frame = key.frame + 1;
                change->maxAfter = (std::max)(change->maxAfter, key.frame + 1);
                continue;
            }
            if (key.frame == unsigned(frame)) {
                plan.Write(key.previous).next = key.next; plan.Write(key.next).previous = key.previous;
                change->scaleAfter.ClearKey(int(index)); clear(plan.Write(unsigned(index)));
                if (automaticInterpolation) for (int lane=0;lane<4;++lane) plan.Smooth(key.next ? key.next : key.previous,lane);
                plan.Write(unsigned(index)).next = plan.Write(unsigned(index)).previous = 0;
            } else {
                auto& target = plan.Write(unsigned(index)); target.frame = key.frame - 1;
                if (!target.frame) {
                    auto& previous = plan.Write(key.previous); previous.next = key.next;
                    std::memcpy(previous.interpolation,key.interpolation,sizeof(key.interpolation));
                    std::memcpy(previous.position,key.position,sizeof(key.position));
                    std::memcpy(previous.rotation,key.rotation,sizeof(key.rotation));
                    previous.allocated = key.allocated; previous.physicsDisabled = key.physicsDisabled;
                    std::memcpy(previous.reserved,key.reserved,sizeof(key.reserved));
                    if (!change->scaleAfter.SetKey(int(key.previous),change->scaleAfter.Key(int(index))) ||
                        !change->scaleAfter.SetKeyCurve(int(key.previous),change->scaleAfter.KeyCurve(int(index)))) return MMS_E_ARGUMENT;
                    if (key.next) plan.Write(key.next).previous = key.previous;
                    if (automaticInterpolation) for (int lane=0;lane<4;++lane) plan.Smooth(key.next ? key.next : key.previous,lane);
                    change->scaleAfter.ClearKey(int(index)); clear(target);
                }
            }
        }
        change->frameLineSourceKeyCount = sourceKeyCount;
        const auto frameMaps=RetainedFrameMaps(retained);
        if (FinishKeyPlan(plan,*change,owners,{},&frameMaps)) out = std::move(change);
        return MMS_OK;
    });
}

MmsResult PlanBoneKeyDeletion(MMDApp& app, unsigned slot, bool automaticInterpolation,
    std::shared_ptr<HistoryChange>& out, bool selectedAtCurrentFrame,
    bool allowOtherMarks, std::shared_ptr<DisplayKeyDeletion> display,
    const std::vector<unsigned>* selectedSlots) noexcept {
    out.reset();std::shared_ptr<BoneKeyDeletion> change;
    const auto result=PlanSignedBoneKeyDeletion(app,slot,automaticInterpolation,change,selectedAtCurrentFrame,
        allowOtherMarks,std::move(display),selectedSlots);
    if(!result)out=std::move(change);return result;
}
MmsResult PlanSignedBoneKeyDeletion(MMDApp& app, unsigned slot, bool automaticInterpolation,
    std::shared_ptr<BoneKeyDeletion>& out, bool selectedAtCurrentFrame,
    bool allowOtherMarks, std::shared_ptr<DisplayKeyDeletion> display,
    const std::vector<unsigned>* selectedSlots) noexcept {
    out.reset();
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        const bool otherMarks = AnyMarks(model.morphKeys, mdl::MorphKeyCapacity(model.morphKeys)) ||
            AnyMarks(model.displayKeys, mdl::KeyPoolCapacity(model.displayKeys));
        if (otherMarks && !allowOtherMarks) return MMS_E_NOT_READY;
        const auto capacity = mdl::BoneKeyCapacity(model.boneKeys);
        if (selectedSlots && !ValidKeySelection(*selectedSlots, capacity)) return MMS_E_ARGUMENT;
        const bool explicitMarks = selectedSlots ? !selectedSlots->empty() : AnyMarks(model.boneKeys, capacity);
        const bool fallback = !selectedSlots && !explicitMarks && !otherMarks && selectedAtCurrentFrame && app.CurrentFrame() != 0;
        if (!explicitMarks && !fallback && !display) return MMS_OK;
        if (fallback) {
            if (!model.boneSelection) return MMS_E_NOT_READY;
            if (app.CurrentFrame() < 0 || app.CurrentFrame() > frame_limits::maximum) return MMS_E_ARGUMENT;
        }
        KeyPlan plan(model, true);
        const auto owners = ValidateOwners(plan);
        std::vector<unsigned> selected;
        std::set<unsigned> rules;
        // Preserve native slot-order deletion. Keyboard fallback is a private
        // predicate; it never temporarily changes the live allocation marks.
        for (std::size_t index = 0; index < capacity; ++index) {
            const auto& key = model.boneKeys[index];
            const auto owner = owners.find(unsigned(index));
            const bool wanted = selectedSlots ? SelectedKeySlot(*selectedSlots, unsigned(index)) : explicitMarks ? key.allocated != 0 : fallback &&
                owner != owners.end() && model.boneSelection[owner->second] && key.frame == unsigned(app.CurrentFrame());
            if (!wanted) continue;
            if (owner == owners.end()) return MMS_E_ARGUMENT;
            selected.push_back(unsigned(index));
            if (index < model.boneCount) rules.insert(unsigned(index));
        }
        if (selected.empty() && !display) return MMS_OK;
        auto change = NewKeyChange(app, slot);
        change->deletionRecord=true;
        DeletePlannedKeys(plan, selected, change->scaleAfter, automaticInterpolation);
        CaptureRules(*change, rules);
        const bool changed = FinishKeyPlan(plan, *change, owners, {}, nullptr, false, nullptr, nullptr, selected.size());
        AttachDisplay(*change, std::move(display));
        if (changed || change->display) out = std::move(change);
        return MMS_OK;
    });
}
static MmsResult PlanSignedBoneKeyMoveImpl(MMDApp& app,unsigned slot,int offset,std::shared_ptr<BoneKeyDeletion>& out,
    std::shared_ptr<DisplayKeyDeletion> display,bool sourceOnly) noexcept {
    return Boundary([&]()->MmsResult {
        if(!ReadyForKeyPlan(app,slot))return MMS_E_NOT_READY;
        const auto& model=*mdl::Mdl(app.ModelSlot(slot));
        if(!sourceOnly&&!offset&&!display){out.reset();return MMS_OK;}
        // A move preserves topology. Validate both frame orders in the same
        // traversal and keep one snapshot for each occupied slot, including
        // stationary neighbours. Only authored rows need explicit curve maps.
        KeyPlan plan(model);
        std::vector<unsigned> owners(plan.capacity, model.boneCount);
        std::vector<std::vector<unsigned>> chains(model.boneCount);
        std::size_t occupied = 0;
        std::set<unsigned> affected;
        std::vector<bool> relinked(model.boneCount, false);
        CurveFrameMaps maps;
        bool authored = false;
        VisitBoneChains(plan, [&](unsigned index, unsigned bone, const mdl::BoneKey& key) {
            if (owners[index] != model.boneCount) throw std::invalid_argument("shared bone chain slot");
            owners[index] = bone;
            chains[bone].push_back(index);
            ++occupied;
            if (index == bone) authored = !sourceOnly && bone_curve::HasAuthoredTrack(app.ModelSlot(slot), int(bone));
            if (index != bone && key.allocated) {
                const auto frame = std::int64_t(key.frame) + offset;
                if (frame <= 0 || frame > frame_limits::maximum)
                    throw std::invalid_argument("bone move destination out of range");
                if (frame != key.frame) affected.insert(bone);
            }
        });
        for (std::size_t index = 0; index < plan.capacity; ++index)
            if (owners[index] == model.boneCount && (model.boneKeys[index].frame || model.boneKeys[index].allocated))
                return MMS_E_ARGUMENT;
        if (!sourceOnly && affected.empty() && !display) { out.reset(); return MMS_OK; }
        auto change = NewKeyChange(app, slot);
        change->moving = change->deletionRecord = true;
        change->publishMetadata = false;
        change->moveMarks.reserve(plan.capacity);
        for (unsigned index = 0; index < plan.capacity; ++index)
            change->moveMarks.push_back(model.boneKeys[index].allocated);
        std::vector<mdl::BoneKey> afterKeys;
        if (!sourceOnly) {
            for (unsigned bone = 0; bone < model.boneCount; ++bone) {
                const auto& chain = chains[bone];
                std::int64_t prevFrame = 0;
                bool needsRelink = false;
                for (std::size_t pos = 1; pos < chain.size(); ++pos) {
                    const auto& key = model.boneKeys[chain[pos]];
                    const auto frame = std::int64_t(key.frame) + (key.allocated ? offset : 0);
                    if (frame <= prevFrame) { needsRelink = true; break; }
                    prevFrame = frame;
                }
                if (!needsRelink) continue;
                relinked[bone] = true;
                if (afterKeys.empty()) afterKeys.assign(model.boneKeys, model.boneKeys + plan.capacity);
                std::set<std::uint32_t> destFrames;
                for (std::size_t pos = 1; pos < chain.size(); ++pos) {
                    const auto idx = chain[pos];
                    const auto& key = model.boneKeys[idx];
                    if (key.allocated)
                        destFrames.insert(std::uint32_t(std::int64_t(key.frame) + offset));
                }
                std::vector<unsigned> survivors;
                survivors.reserve(chain.size());
                survivors.push_back(bone);
                for (std::size_t pos = 1; pos < chain.size(); ++pos) {
                    const auto idx = chain[pos];
                    const auto& key = model.boneKeys[idx];
                    if (key.allocated) {
                        afterKeys[idx].frame = std::uint32_t(std::int64_t(key.frame) + offset);
                        survivors.push_back(idx);
                    } else if (destFrames.count(key.frame)) {
                        // Exact destination collision: overwrite (unlink and clear) unselected key.
                        afterKeys[idx] = {};
                        affected.insert(bone);
                    } else {
                        survivors.push_back(idx);
                    }
                }
                std::sort(survivors.begin() + 1, survivors.end(), [&](unsigned a, unsigned b) {
                    return afterKeys[a].frame < afterKeys[b].frame;
                });
                for (std::size_t pos = 0; pos < survivors.size(); ++pos) {
                    const unsigned cur = survivors[pos];
                    afterKeys[cur].previous = pos ? survivors[pos - 1] : 0;
                    afterKeys[cur].next = pos + 1 < survivors.size() ? survivors[pos + 1] : 0;
                }
            }
        }
        change->timelineKeys.reserve(occupied);
        for (unsigned bone = 0; bone < model.boneCount; ++bone) {
            const bool isAuthored = !sourceOnly && bone_curve::HasAuthoredTrack(app.ModelSlot(slot), int(bone));
            for (const unsigned idx : chains[bone]) {
                const auto& before = model.boneKeys[idx];
                if (relinked[bone]) {
                    const auto& after = afterKeys[idx];
                    if (isAuthored && (idx == bone || after.frame != 0))
                        maps[bone].emplace_back(int(before.frame), int(after.frame));
                    if (std::memcmp(&before, &after, sizeof(mdl::BoneKey)) != 0)
                        change->keys.push_back({idx, before, after, true, true});
                    if (isAuthored) plan.Write(idx) = after;
                } else {
                    const unsigned newFrame = (idx >= model.boneCount && before.allocated && !sourceOnly)
                        ? unsigned(std::int64_t(before.frame) + offset)
                        : before.frame;
                    if (isAuthored) maps[bone].emplace_back(int(before.frame), int(newFrame));
                    change->timelineKeys.push_back({idx, before, {before.frame}});
                    change->timelineKeys.back().key.frame = newFrame;
                    if (isAuthored && newFrame != before.frame) plan.Write(idx).frame = newFrame;
                }
            }
        }
        if (!maps.empty()) {
            ReconcilePlannedCurves(plan, *change, affected, {}, &maps, true, nullptr, nullptr, &relinked);
            change->curvesChanged = !change->curveBefore->Equals(*change->curveAfter);
        }
        change->evaluationBones.assign(affected.begin(), affected.end());
        AttachDisplay(*change, std::move(display));
        CaptureRules(*change, std::set<unsigned>(change->evaluationBones.begin(), change->evaluationBones.end()));
        if(model.boneKeyCursors||model.boneTrackActive) {
            if(!ValidateTailCursorStorage(app,slot))return MMS_E_ARGUMENT;
            change->tailCursorTable=model.boneKeyCursors;change->tailActiveTable=model.boneTrackActive;
            change->tailInitialFrame=app.CurrentFrame();
            for(auto bone:change->evaluationBones) {
                const auto cursor=model.boneKeyCursors?model.boneKeyCursors[bone]:bone;
                // Fresh imports zero every cursor while playback is inactive.
                // Inactive cursors are opaque saved state; the playback walker
                // never dereferences them. Preserve them for undo, and validate
                // track ownership only when the cursor can actually be consumed.
                if(model.boneKeyCursors&&(!model.boneTrackActive||model.boneTrackActive[bone])) {
                    if (cursor >= owners.size() || owners[cursor] != bone) return MMS_E_ARGUMENT;
                }
                change->tailCursors.push_back({bone,cursor,static_cast<unsigned char>(model.boneTrackActive?model.boneTrackActive[bone]:0)});
            }
        }
        out=std::move(change);return MMS_OK;
    });
}
MmsResult PlanSignedBoneKeyMove(MMDApp& app,unsigned slot,int offset,std::shared_ptr<BoneKeyDeletion>& out,
    std::shared_ptr<DisplayKeyDeletion> display) noexcept {
    return PlanSignedBoneKeyMoveImpl(app,slot,offset,out,std::move(display),false);
}
MmsResult key_move_source::Bone(MMDApp& app,unsigned slot,std::shared_ptr<BoneKeyDeletion>& out,
    std::shared_ptr<DisplayKeyDeletion> display) noexcept {
    out.reset();return PlanSignedBoneKeyMoveImpl(app,slot,0,out,std::move(display),true);
}
MmsResult PlanBoneRangeScale(MMDApp& app, unsigned slot, const BoneRangeScaleOptions& options,
    std::shared_ptr<HistoryChange>& out, RangeScaleResult* aggregate,
    std::shared_ptr<DisplayKeyDeletion> display) noexcept {
    out.reset();
    if (aggregate) *aggregate = {};
    if (options.start >= options.end || options.end > unsigned(frame_limits::maximum) ||
        !std::isfinite(options.scale) || options.scale <= 0) return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        if (options.scale == 1 && !aggregate) return MMS_OK;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (aggregate) { aggregate->maxFrame = model.maxFrame; aggregate->searchCursor = model.searchCursor; }
        KeyPlan plan(model, true);
        const auto owners = ValidateOwners(plan);
        std::vector<unsigned> selected;
        std::vector<RangeKeyCopy> copies;
        std::set<unsigned> rules;
        bool moved = false;
        for (std::size_t index = 0; index < plan.capacity; ++index) {
            const auto& key = model.boneKeys[index];
            if ((!key.frame && index >= model.boneCount) || key.frame < options.start) continue;
            const auto owner = owners.find(unsigned(index));
            if (owner == owners.end()) return MMS_E_ARGUMENT;
            const auto frame = ScaledBoneFrame(key.frame, options);
            moved |= frame != key.frame;
            selected.push_back(unsigned(index));
            copies.push_back({owner->second, frame, key, bone_scale::Key(app.ModelSlot(slot), int(index)),
                bone_scale::KeyCurve(app.ModelSlot(slot),int(index))});
            rules.insert(owner->second);
        }
        // Identity after integer truncation leaves selection and redo intact.
        if (!moved && !aggregate) return MMS_OK;
        for (auto& copy : copies) if (!PrepareRangeRotation(model, copy, rules)) return MMS_E_NOT_READY;
        auto change = NewKeyChange(app, slot);
        std::map<std::pair<unsigned,unsigned>,unsigned> retained;
        for(const auto& owner:owners){const auto& key=model.boneKeys[owner.first];
            if(key.frame<options.start)retained[{owner.second,key.frame}]=key.frame;}
        for(const auto& copy:copies)retained[{copy.owner,copy.frame}]=copy.key.frame;
        const auto frameMaps=RetainedFrameMaps(retained);
        change->publishMetadata = aggregate == nullptr;
        if (!aggregate) ClearAuxiliaryMarks(*change);
        unsigned cursor = unsigned(model.searchCursor);
        if (!selected.empty()) {
            for (std::size_t index = 0; index < plan.capacity; ++index)
                if (model.boneKeys[index].allocated) plan.Write(unsigned(index), false).allocated = 0;
            DeletePlannedKeys(plan, selected, change->scaleAfter, options.automaticInterpolation);
            cursor = model.boneCount;
            while (cursor < plan.capacity && plan.Read(cursor).frame) ++cursor;
        }
        // Deliberately preserve ascending original pool slot order, not frame
        // order. When truncation collides, the last source slot wins.
        for (const auto& copy : copies) InsertRangeCopy(plan, copy, options.start, cursor, *change);
        change->searchAfter = int(cursor);
        change->lastAfter = (std::max)(change->lastBefore, change->maxAfter);
        CaptureRules(*change, rules);
        const bool changed = FinishKeyPlan(plan, *change, owners,{},&frameMaps);
        AttachDisplay(*change, std::move(display));
        if (aggregate) {
            aggregate->maxFrame = change->maxAfter; aggregate->searchCursor = change->searchAfter;
            aggregate->hasKeys = !selected.empty(); aggregate->moved = moved;
            for (std::size_t index = 0; index < plan.capacity; ++index)
                if (plan.Read(unsigned(index)).allocated) aggregate->markedSlots.push_back(unsigned(index));
        }
        if (changed || change->display) out = std::move(change);
        if (aggregate) aggregate->change = out;
        return MMS_OK;
    });
}
MmsResult PlanBoneDisplayEvaluation(MMDApp& app, unsigned slot, std::shared_ptr<DisplayKeyDeletion> display,
    std::shared_ptr<HistoryChange>& out, bool allowNegativePlayhead) noexcept {
    out.reset();
    if (!display) return MMS_OK;
    return Boundary([&]() -> MmsResult {
        if (!ReadyForKeyPlan(app, slot)) return MMS_E_NOT_READY;
        KeyPlan plan(*mdl::Mdl(app.ModelSlot(slot)), true);
        const auto owners = ValidateOwners(plan);
        auto change = NewKeyChange(app, slot);
        change->publishMetadata = false;
        change->allowNegativePlayhead = allowNegativePlayhead;
        FinishKeyPlan(plan, *change, owners); AttachDisplay(*change, std::move(display));
        out = std::move(change); return MMS_OK;
    });
}
MmsResult PlanBoneRegistration(MMDApp& app, unsigned slot, const BoneRegistrationOptions& options,
                               std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (slot >= kModelSlotCount || !app.ModelSlot(slot) || options.frame < 0 ||
        unsigned(options.frame) > frame_limits::maximum || app.PlaybackActive() || app.FrameStepPlayback() ||
        app.state.recordPlaybackStartPending || app.SceneMutationInProgress()) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        auto* raw = app.ModelSlot(slot); auto& model = *mdl::Mdl(raw);
        if (!model.boneCount || !model.boneTable || !model.boneSelection || !model.bonePhysicsState ||
            model.boneCount > mdl::BoneKeyCapacity(model.boneKeys) || !mdl::BoneKeyPoolIdentity(model.boneKeys)) return MMS_E_NOT_READY;
        std::vector<unsigned> selected;
        for (unsigned bone = 0; bone < model.boneCount; ++bone) if (model.boneSelection[bone]) {
            if (model.boneTable[bone].hasRigidBody &&
                model.boneTable[bone].physicsDisabled != (options.physicsEnabled ? 0 : 1)) return MMS_E_NOT_READY;
            selected.push_back(bone);
        }
        if (selected.empty()) return MMS_OK;
        KeyPlan plan(model,true);
        for (auto bone : selected) plan.ValidateChain(bone);
        auto change = std::make_shared<RegistrationChange>(app, slot);
        if (options.ordinaryCommand) change->ordinaryRegistrationFrame = options.frame;
        change->scaleBefore = bone_scale::AuthoringState::Capture(raw); change->scaleAfter = change->scaleBefore.Clone();
        change->curveBefore = bone_curve::AuthoringState::Capture(raw); change->curveAfter = change->curveBefore->Clone();
        change->observeAuthoring=true;
        for (std::size_t n = 0; n < plan.capacity; ++n) if (model.boneKeys[n].allocated) plan.Write(unsigned(n), false).allocated = 0;
        for (std::size_t n = 0; n < change->morphCapacity; ++n)
            if (model.morphKeys[n].allocated) change->morphFlags.push_back({unsigned(n), model.morphKeys[n].allocated});
        for (std::size_t n = 0; n < change->displayCapacity; ++n)
            if (model.displayKeys[n].allocated) change->displayFlags.push_back({unsigned(n), model.displayKeys[n].allocated});
        unsigned cursor = model.boneCount;
        while (cursor < plan.capacity && plan.Read(cursor).frame) ++cursor;
        for (auto boneIndex : selected) {
            const auto& bone = model.boneTable[boneIndex];
            unsigned current = boneIndex;
            while (plan.Read(current).frame < unsigned(options.frame) && plan.Read(current).next) current = plan.Read(current).next;
            const bool fresh = plan.Read(current).frame != unsigned(options.frame);
            unsigned target = current;
            if (fresh) {
                while (std::uint64_t(cursor) < mdl::kBoneKeyCapacityLimit && plan.Read(cursor).frame) ++cursor;
                if (std::uint64_t(cursor) >= mdl::kBoneKeyCapacityLimit) return MMS_E_MEMORY;
                plan.capacity=(std::max)(plan.capacity,std::size_t(cursor)+1);
                target = cursor; auto& key = plan.Write(target); key = {};
                if (plan.Read(current).frame < unsigned(options.frame)) {
                    plan.Write(current).next = target; key.previous = current;
                } else {
                    const auto previous = plan.Read(current).previous;
                    plan.Write(previous).next = target; key.previous = previous;
                    plan.Write(current).previous = target; key.next = current;
                }
                key.frame = unsigned(options.frame);
            }
            PosePatch pose{}; pose.bone = boneIndex; pose.physics = bone.physicsDisabled;
            pose.before = pose.after = ReadPose(model, boneIndex);
            pose.sourceScale=bone_scale::Pose(raw,int(boneIndex));
            const bool physicsPose = bone.hasRigidBody && (options.physicsMode == 1 ||
                (options.physicsMode >= 2 && !bone.physicsDisabled));
            if (physicsPose) {
                std::memcpy(pose.after.position, bone.ikBackup, sizeof(pose.after.position));
                std::memcpy(pose.after.rotation, bone.ikBackup + 3, sizeof(pose.after.rotation));
            }
            RepairBonePose(pose.after.position, pose.after.rotation, bone.trans, bone.rotQuat);
            pose.after.dirty = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
                if (std::memcmp(&pose.before.position[axis], &pose.after.position[axis], sizeof(float))) pose.fields |= 1u << axis;
            if (std::memcmp(pose.before.rotation, pose.after.rotation, sizeof(pose.before.rotation))) pose.fields |= Rotation;
            if (pose.before.dirty != pose.after.dirty) pose.fields |= Dirty;
            auto& key = plan.Write(target);
            std::memcpy(key.position, pose.after.position, sizeof(key.position));
            std::memcpy(key.rotation, pose.after.rotation, sizeof(key.rotation));
            if (bone.hasRigidBody) key.physicsDisabled = bone.physicsDisabled;
            for (int lane = 0; lane < 4; ++lane) {
                if (options.automaticInterpolation) plan.Smooth(target, lane);
                else { key.interpolation[lane] = key.interpolation[lane + 4] = 20;
                    key.interpolation[lane + 8] = key.interpolation[lane + 12] = 107; }
            }
            if (!change->scaleAfter.RegisterKey(int(target), pose.sourceScale, fresh)) return MMS_E_ARGUMENT;
            key.allocated = 1;
            // A pure mark change, repaired pose or physics handoff needs
            // exact replay even when this is the last registration.
            pose.keyOnlyRedo = options.ordinaryCommand && pose.fields == Dirty && !bone.hasRigidBody &&
                (fresh || !SameKeyData(key,model.boneKeys[target]));
            change->poses.push_back(pose);
        }
        CurveRegistrations registrations;for(const auto bone:selected)registrations[bone].push_back(options.frame);
        std::set<unsigned> affected(selected.begin(),selected.end());ReconcilePlannedCurves(plan,*change,affected,registrations);
        change->scaleChanged = !change->scaleBefore.Equals(change->scaleAfter);
        change->curvesChanged = !change->curveBefore->Equals(*change->curveAfter);
        change->keyDependencies.assign(plan.reads.begin(),plan.reads.end());
        for(const auto index:change->keyDependencies)change->planningDependencies.push_back(model.boneKeys[index]);
        for (auto& pair : plan.patches) if (std::memcmp(&pair.second.before, &pair.second.after, sizeof(mdl::BoneKey)))
            change->keys.push_back(pair.second);
        bool poseChanged = false; for (const auto& pose : change->poses) poseChanged |= pose.fields != 0;
        if (change->keys.empty() && change->morphFlags.empty() && change->displayFlags.empty() &&
            !poseChanged && !change->scaleChanged && !change->curvesChanged) return MMS_OK;
        change->searchAfter = int(cursor); change->maxAfter = (std::max)(change->maxBefore, unsigned(options.frame));
        change->lastAfter = (std::max)(change->lastBefore, change->maxAfter);
        out = std::move(change); return MMS_OK;
    });
}
bool TryRegisterBoundBones(MMDApp* app) noexcept {
    if (!app) return false;
    auto* bound = BoundNativePoseHistory(app);
    auto* history = bound ? bound : NativeHistory(app);
    if (!history) return false;
    if (app->CameraMode()) return true;
    if (history->Enter() != MMS_OK) return true; history->Leave();
    Boundary([&]() -> MmsResult {
        const unsigned slot = app->SelectedModelSlot();
        BoneRegistrationOptions options;
        options.ordinaryCommand = !bound;
        options.frame = app->CurrentFrame(); options.physicsMode = app->PlaybackPhysicsMode();
        options.automaticInterpolation = curve_host::LinkAdjacent(*app);
        options.physicsEnabled = IsDlgButtonChecked(app->MainWindow(), panel::kPhysicsCheckbox) == BST_CHECKED;
        std::shared_ptr<HistoryChange> change;
        if (auto result = PlanBoneRegistration(*app, slot, options, change)) return result;
        if (!change) return MMS_OK;
        if (!bound) {
            if (auto result = GuardOrdinaryTimelineChange(*app, *history, int(slot), change)) return result;
        }
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if (auto result = history->PrepareNative(kBoneRegisterHistoryLabel, change, transaction)) return result;
        if (auto result = history->CommitNative(std::move(transaction))) return result;
        if (!bound) DiscardOrdinaryTimelineRedo(*app, int(slot));
        PublishBoundPoseEdit(*app, *history);
        RefreshTimelineKeyUi(*app);
        curve_host::NotifyModelRegistered(app, false);
        return MMS_OK;
    });
    return true;
}
}
#endif
