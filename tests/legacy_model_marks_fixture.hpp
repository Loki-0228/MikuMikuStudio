#pragma once

#include "legacy_scene_memory.hpp"
#include <mms/pose.h>
#include <mms/selection.h>
#include <array>
#include <cstring>
#include <iterator>
#include <type_traits>

namespace legacy_test {
// Synthetic scenes have no host, registry, or model identities. Supply
// their own reader for the duration of the synchronous snapshot constructor.
struct ModelMarks {
    const mikumikustudio::MMDAppState& state;
    uint64_t revision;
    MmsObjectRef (*identity)(const void*) = nullptr;
    struct Pool {
        size_t capacity, morphCapacity;
        uint64_t generation, morphGeneration;
        size_t displayCapacity;
        uint64_t displayGeneration;
    };
    std::array<Pool, 255> pools{};

    static MmsObjectRef Object(uint32_t slot) noexcept {
        return {{slot + 1u, 1}, 1};
    }
    template<class View>
    static MmsResult Resolve(void* context, View* view, uint8_t* bytes, uint32_t capacity,
                             const mikumikustudio::mdl::ModelRecord*& model) {
        const auto header = reinterpret_cast<uintptr_t>(view), data = reinterpret_cast<uintptr_t>(bytes);
        if (!context || !view || header > UINTPTR_MAX - sizeof(*view) || capacity > UINTPTR_MAX - data ||
            (capacity && data < header + sizeof(*view) && header < data + capacity) || (!bytes && capacity) ||
            view->h.size != sizeof(*view) || view->h.major != 1 || view->h.minor ||
            (!view->object.id.lo && !view->object.id.hi) || !view->object.generation) return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto slot = view->modelSlot;
        if (slot == UINT32_MAX && fixture.identity) {
            for (uint32_t i=0;i<std::size(fixture.state.modelSlots);++i) {
                const auto* raw = fixture.state.modelSlots[i];
                if (!raw) continue;
                const auto item = fixture.identity(raw);
                if (item.id.lo != view->object.id.lo || item.id.hi != view->object.id.hi ||
                    item.generation != view->object.generation) continue;
                if (slot != UINT32_MAX) return MMS_E_CONFLICT;
                slot = i;
            }
            if (slot == UINT32_MAX) return MMS_E_STALE;
        } else if (slot == UINT32_MAX) {
            if (!view->object.id.lo || view->object.id.lo > std::size(fixture.state.modelSlots)) return MMS_E_STALE;
            slot = uint32_t(view->object.id.lo - 1);
        } else if (slot >= std::size(fixture.state.modelSlots)) return MMS_E_ARGUMENT;
        model = static_cast<const mikumikustudio::mdl::ModelRecord*>(fixture.state.modelSlots[slot]);
        const auto expected = fixture.identity && model ? fixture.identity(model) : Object(slot);
        if (!model || view->object.id.lo != expected.id.lo || view->object.id.hi != expected.id.hi ||
            view->object.generation != expected.generation) return MMS_E_STALE;

        if constexpr (std::is_same_v<View, MmsDisplayKeySetV1>) {
            view->ikCount = model->ikChainCount;
            view->parentCount = model->boneOrderCount;
        } else if constexpr (std::is_same_v<View, MmsLocalMorphViewV1> || std::is_same_v<View, MmsMorphKeySetV1>) {
            view->morphCount = model->morphCount;
        } else {
            view->boneCount = model->boneCount;
            if (bytes && capacity < model->boneCount &&
                (std::is_same_v<View, MmsModelMarksV1> || model->bonePhysicsState)) return MMS_E_MEMORY;
        }
        view->modelSlot = slot;
        view->projectEpoch = 1;
        view->sceneRevision = fixture.revision;
        return MMS_OK;
    }
    static MmsResult MMS_CALL Read(void* context, MmsModelMarksV1* view, uint8_t* marks, uint32_t capacity) {
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, view, marks, capacity, model)) return result;
        view->activeBone = model->boneCount ? model->selectedBone : -1;
        view->focusedBone = view->activeBone;
        view->morphCount = model->morphCount;
        view->displayMark = model->displayKeyframesPresent;
        std::memcpy(view->morphPanel, model->selectedMorphs, sizeof(view->morphPanel));
        if (marks && model->boneCount) {
            if (model->boneSelection) std::memcpy(marks, model->boneSelection, model->boneCount);
            else std::memset(marks, 0, model->boneCount);
        }
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadEdits(void* context, MmsBoneEditsV1* view, uint8_t* flags, uint32_t capacity) {
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, view, flags, capacity, model)) return result;
        view->frame = static_cast<const ModelMarks*>(context)->state.currentFrame;
        view->available = model->boneCount && model->bonePhysicsState ? 1u : 0u;
        if (flags && view->available) std::memcpy(flags, model->bonePhysicsState, model->boneCount);
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadLocalBones(void* context, MmsLocalPoseViewV1* view,
                                             MmsLocalBonePoseV1* poses, uint32_t count) {
        if (!context || !view || (!poses && count) || view->h.size != sizeof(*view) ||
            view->h.major != 1 || view->h.minor || view->reserved) return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto sample = *view;
        sample.frame = fixture.state.currentFrame;
        sample.physicsMode = fixture.state.playbackPhysicsMode;
        if (!sample.object.id.lo && !sample.object.id.hi && !sample.object.generation) {
            if (sample.modelSlot != UINT32_MAX || count || poses) return MMS_E_ARGUMENT;
            sample.projectEpoch = 1;
            sample.sceneRevision = fixture.revision;
            sample.boneCount = sample.flags = 0;
            *view = sample;
            return MMS_OK;
        }
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, &sample, nullptr, 0, model)) return result;
        if (poses && count != model->boneCount) return MMS_E_ARGUMENT;
        if (model->boneCount && !model->boneTable) return MMS_E_NOT_READY;
        sample.flags = model->boneCount && model->bonePhysicsState ? MMS_POSE_HAS_EDITS : 0;
        for (uint32_t n = 0; n < count; ++n) {
            const auto& bone = model->boneTable[n];
            auto& pose = poses[n];
            std::memcpy(pose.translation, bone.trans, sizeof(pose.translation));
            std::memcpy(pose.rotation, bone.rotQuat, sizeof(pose.rotation));
            pose.edited = sample.flags ? model->bonePhysicsState[n] : 0;
            pose.hasRigidBody = bone.hasRigidBody;
            pose.physicsDisabled = bone.physicsDisabled;
            pose.reserved = 0;
            std::memcpy(pose.backupTranslation, bone.ikBackup, sizeof(pose.backupTranslation));
            std::memcpy(pose.backupRotation, bone.ikBackup + 3, sizeof(pose.backupRotation));
            pose.flags = sample.physicsMode == 3 && pose.hasRigidBody && !pose.edited ? MMS_POSE_READOUT_PHYSICS : 0u;
        }
        *view = sample;
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadLocalMorphs(void* context, MmsLocalMorphViewV1* view,
                                              float* weights, uint32_t capacity) {
        const auto header = reinterpret_cast<uintptr_t>(view), data = reinterpret_cast<uintptr_t>(weights);
        if (!context || !view || view->reserved || (!weights && capacity) || header > UINTPTR_MAX - sizeof(*view) ||
            capacity > (UINTPTR_MAX - data) / sizeof(*weights) ||
            (capacity && data < header + sizeof(*view) && header < data + size_t(capacity) * sizeof(*weights)))
            return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto sample = *view;
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, &sample, nullptr, 0, model)) return result;
        if (sample.morphCount && !model->morphs) return MMS_E_NOT_READY;
        if (weights && capacity < sample.morphCount) return MMS_E_MEMORY;
        sample.frame = fixture.state.currentFrame;
        sample.poolGeneration = sample.morphCount ? fixture.pools[sample.modelSlot].morphGeneration : 0;
        if (weights) for (uint32_t i = 0; i < sample.morphCount; ++i) weights[i] = model->morphs[i].value;
        *view = sample;
        return MMS_OK;
    }
    template<class View, class Row>
    static MmsResult ReadKeys(void* context, View* view, Row* rows, uint32_t capacity) {
        const auto header = reinterpret_cast<uintptr_t>(view), data = reinterpret_cast<uintptr_t>(rows);
        if (!context || !view || (!rows && capacity) || header > UINTPTR_MAX - sizeof(*view) ||
            capacity > (UINTPTR_MAX - data) / sizeof(*rows) ||
            (capacity && data < header + sizeof(*view) && header < data + size_t(capacity) * sizeof(*rows)))
            return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto sample = *view;
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, &sample, nullptr, 0, model)) return result;
        sample.frame = fixture.state.currentFrame;
        sample.capacity = sample.keyCount = sample.slotCount = 0;
        sample.poolGeneration = 0;
        constexpr bool morph = std::is_same_v<View, MmsMorphKeySetV1>;
        const auto count = morph ? model->morphCount : model->boneCount;
        const auto* keys = [&] {
            if constexpr (morph) return model->morphKeys;
            else return model->boneKeys;
        }();
        if (count) {
            // Some fixtures borrow small stack arrays. Only the supplied extent
            // is valid, even if the native registry has no entry for the pool.
            const auto pool = fixture.pools[sample.modelSlot];
            const auto extent = morph ? pool.morphCapacity : pool.capacity;
            if (!keys || extent < count || extent > INT32_MAX) return MMS_E_NOT_READY;
            sample.capacity = uint32_t(extent);
            sample.poolGeneration = morph ? pool.morphGeneration : pool.generation;
        }
        for (uint32_t index = 0; index < count; ++index) {
            uint32_t slot = index;
            do {
                const auto& key = keys[slot];
                if (slot >= sample.slotCount) sample.slotCount = slot + 1;
                ++sample.keyCount;
                if (key.next && (key.next < count || key.next >= sample.capacity ||
                    keys[key.next].previous != slot || keys[key.next].frame <= key.frame))
                    return MMS_E_CONFLICT;
                slot = key.next;
            } while (slot);
        }
        if (rows) {
            if (capacity < sample.keyCount) return MMS_E_MEMORY;
            for (uint32_t index = 0; index < count; ++index) {
                uint32_t slot = index;
                do {
                    const auto& key = keys[slot];
                    Row row{index, slot, key.frame, key.previous, key.next};
                    if constexpr (morph) {
                        row.weight = key.value;
                    } else {
                        std::memcpy(row.translation, key.position, sizeof(row.translation));
                        std::memcpy(row.rotation, key.rotation, sizeof(row.rotation));
                        std::memcpy(row.interpolation, key.interpolation, sizeof(row.interpolation));
                        row.physicsDisabled = key.physicsDisabled;
                    }
                    row.selected = key.allocated;
                    *rows++ = row;
                    slot = key.next;
                } while (slot);
            }
        }
        *view = sample;
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadBoneKeys(void* context, MmsBoneKeySetV1* view,
                                           MmsRegisteredBoneKeyV1* rows, uint32_t capacity) {
        return ReadKeys(context, view, rows, capacity);
    }
    static MmsResult MMS_CALL ReadMorphKeys(void* context, MmsMorphKeySetV1* view,
                                            MmsRegisteredMorphKeyV1* rows, uint32_t capacity) {
        return ReadKeys(context, view, rows, capacity);
    }
    static MmsResult MMS_CALL ReadDisplayKeys(void* context, MmsDisplayKeySetV1* view,
            MmsRegisteredDisplayKeyV1* rows, uint32_t capacity, uint8_t* ik, uint32_t ikCapacity,
            MmsDisplayParentV1* parents, uint32_t parentCapacity) {
        if (!context || !view || view->reserved || (!rows && (capacity || ik || parents)) ||
            (!ik && ikCapacity) || (!parents && parentCapacity)) return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto sample = *view;
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, &sample, nullptr, 0, model)) return result;
        sample.frame = fixture.state.currentFrame;
        sample.capacity = sample.keyCount = sample.slotCount = 0;
        sample.poolGeneration = 0;
        if (const auto* keys = model->displayKeys) {
            const auto& pool = fixture.pools[sample.modelSlot];
            if (!pool.displayCapacity || pool.displayCapacity > INT32_MAX || !pool.displayGeneration)
                return MMS_E_NOT_READY;
            sample.capacity = uint32_t(pool.displayCapacity);
            sample.poolGeneration = pool.displayGeneration;
            uint32_t slot = 0;
            do {
                const auto& key = keys[slot];
                if ((!slot && key.frame) || key.previous >= sample.capacity || key.next >= sample.capacity ||
                    (key.next && (keys[key.next].previous != slot || keys[key.next].frame <= key.frame)))
                    return MMS_E_CONFLICT;
                if (slot >= sample.slotCount) sample.slotCount = slot + 1;
                ++sample.keyCount;
                slot = key.next;
            } while (slot);
            if (rows) {
                if (capacity < sample.keyCount || ikCapacity < uint64_t(sample.keyCount) * sample.ikCount ||
                    parentCapacity < uint64_t(sample.keyCount) * sample.parentCount) return MMS_E_MEMORY;
                do {
                    const auto& key = keys[slot];
                    MmsRegisteredDisplayKeyV1 row{slot, key.frame, key.previous, key.next, key.visible, key.allocated};
                    if (sample.ikCount && key.ikStates) row.flags |= MMS_DISPLAY_KEY_HAS_IK;
                    if (sample.parentCount && key.selectorStates) row.flags |= MMS_DISPLAY_KEY_HAS_PARENTS;
                    *rows++ = row;
                    for (uint32_t i = 0; i < sample.ikCount; ++i)
                        *ik++ = key.ikStates ? key.ikStates[i] : 0;
                    for (uint32_t i = 0; i < sample.parentCount; ++i) {
                        if (key.selectorStates) {
                            const auto& pair = key.selectorStates[i];
                            *parents++ = {pair.modelIndex, pair.boneIndex};
                        } else *parents++ = {};
                    }
                    slot = key.next;
                } while (slot);
            }
        }
        *view = sample;
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadTrackStates(void* context, MmsPoseTrackViewV1* view,
                                              MmsPoseTrackStateV1* rows, uint32_t capacity) {
        const auto header = reinterpret_cast<uintptr_t>(view), data = reinterpret_cast<uintptr_t>(rows);
        if (!context || !view || view->reserved || view->reserved2 || (!rows && capacity) || header > UINTPTR_MAX - sizeof(*view) ||
            capacity > (UINTPTR_MAX - data) / sizeof(*rows) ||
            (capacity && data < header + sizeof(*view) && header < data + size_t(capacity) * sizeof(*rows)))
            return MMS_E_ARGUMENT;
        const auto& fixture = *static_cast<const ModelMarks*>(context);
        auto sample = *view;
        const mikumikustudio::mdl::ModelRecord* model = nullptr;
        if (auto result = Resolve(context, &sample, nullptr, 0, model)) return result;
        sample.morphCount = model->morphCount;
        if (rows && capacity < uint64_t(sample.boneCount) + sample.morphCount) return MMS_E_MEMORY;
        sample.frame = fixture.state.currentFrame;
        const auto& pool = fixture.pools[sample.modelSlot];
        sample.bonePoolGeneration = sample.boneCount ? pool.generation : 0;
        sample.morphPoolGeneration = sample.morphCount ? pool.morphGeneration : 0;
        sample.displayPoolGeneration = model->displayKeys ? pool.displayGeneration : 0;
        sample.keyframeSlotCursor = model->searchCursor;
        sample.display = {model->displayKeyCursor, model->displayTrackActive, {}};
        sample.flags = 0;
        const auto append = [&](uint32_t count, const uint32_t* cursors, const uint8_t* active,
                                uint32_t cursorFlag, uint32_t activeFlag) {
            if (count && cursors) sample.flags |= cursorFlag;
            if (count && active) sample.flags |= activeFlag;
            if (rows) for (uint32_t i = 0; i < count; ++i)
                *rows++ = {cursors ? cursors[i] : 0u, active ? active[i] : uint8_t{}, {}};
        };
        append(sample.boneCount, model->boneKeyCursors, model->boneTrackActive,
               MMS_POSE_HAS_BONE_CURSORS, MMS_POSE_HAS_BONE_ACTIVE);
        append(sample.morphCount, model->morphKeyCursors, model->morphTrackActive,
               MMS_POSE_HAS_MORPH_CURSORS, MMS_POSE_HAS_MORPH_ACTIVE);
        *view = sample;
        return MMS_OK;
    }

    mikumikustudio::plugins::LegacyMemoryCapacities Bind(
            mikumikustudio::plugins::LegacyMemoryCapacities caps = {}) {
        caps.marksContext = this;
        caps.readModelMarks = Read;
        caps.readBoneEdits = ReadEdits;
        caps.readLocalBones = ReadLocalBones;
        caps.readLocalMorphs = ReadLocalMorphs;
        caps.readBoneKeys = ReadBoneKeys;
        caps.readMorphKeys = ReadMorphKeys;
        caps.readDisplayKeys = ReadDisplayKeys;
        caps.readTrackStates = ReadTrackStates;
        for (uint32_t slot = 0; slot < std::size(state.modelSlots); ++slot) {
            auto& model = caps.models[slot];
            pools[slot] = {model.bones, model.morphs, model.boneIdentity ? model.boneIdentity : slot + 1u,
                           model.morphIdentity ? model.morphIdentity : slot + 1u, model.display,
                           model.displayIdentity ? model.displayIdentity : slot + 1u};
            if (state.modelSlots[slot]) model.object = identity ? identity(state.modelSlots[slot]) : Object(slot);
        }
        return caps;
    }
};
}  // namespace legacy_test
