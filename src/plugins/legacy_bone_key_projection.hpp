#pragma once
#include "legacy_scene_memory.hpp"
#include <cstring>
#include <map>
#include <type_traits>
#include <unordered_map>

namespace mikumikustudio::plugins {
// Resolve the owner in each frozen image. Neither a pointer in the writable
// model nor a later lookup in the host chain can identify the original track.
template<bool Morph>
struct LegacyKeyProjection {
    using Key = std::conditional_t<Morph,mdl::MorphKey,mdl::BoneKey>;
    using Set = std::conditional_t<Morph,MmsMorphKeySetV1,MmsBoneKeySetV1>;
    using Delta = std::conditional_t<Morph,MmsMorphKeyDeltaV1,MmsBoneKeyDeltaV1>;
    using Edit = std::conditional_t<Morph,MmsMorphKeyModelEditV1,MmsBoneKeyModelEditV1>;
    using Batch = std::conditional_t<Morph,MmsMorphKeyBatchV1,MmsBoneKeyBatchV1>;
    using Block = LegacySceneMemoryEdits::Block;
    struct Model {
        Set header{};
        const Block* keys = nullptr;
        const Block* flags = nullptr;
        std::vector<Delta> changes;
    };
    std::map<unsigned,Model> models;
    std::vector<Edit> rows;
    Batch batch{{sizeof(Batch),1,0}};

    static MmsResult DecodeModel(Model& model, size_t& remaining) {
        if (!model.keys) return MMS_E_UNSUPPORTED;
        const auto& block = *model.keys;
        const auto& h = model.header;
        constexpr auto stride = sizeof(Key);
        const auto tracks = [&] {
            if constexpr (Morph) return h.morphCount;
            else return h.boneCount;
        }();
        const auto bytes = size_t(h.capacity) * stride;
        if (!tracks || h.slotCount > h.capacity || block.before.size() != bytes ||
            block.after.size() != bytes) return MMS_E_STALE;
        std::unordered_map<uint32_t,size_t> changed;
        // Disjoint byte runs within a slot become one delta in slot order.
        for (const auto& span : block.changed) {
            if (!span.bytes || span.offset >= bytes || span.bytes > bytes - span.offset) return MMS_E_STALE;
            const auto last = (span.offset + span.bytes - 1) / stride;
            for (auto index = span.offset / stride; index <= last; ++index) {
                if (!changed.emplace(uint32_t(index),changed.size()).second) continue;
                if (!remaining) return MMS_E_MEMORY;
                --remaining;
                const auto offset = index * stride;
                const size_t fields = offsetof(Key,reserved);
                if constexpr (Morph) {
                    // MorphKeyFrame ends with implicit compiler padding. A
                    // struct assignment may copy indeterminate tail bytes.
                    // Decode named fields only and refuse a padding-only edit.
                    if (!std::memcmp(block.before.data()+offset,block.after.data()+offset,fields))
                        return MMS_E_UNSUPPORTED;
                } else if (std::memcmp(block.before.data()+offset+fields,block.after.data()+offset+fields,
                                       sizeof(Key::reserved))) return MMS_E_UNSUPPORTED;
            }
        }
        model.changes.resize(changed.size());
        for (auto& delta : model.changes) delta.before.slot = delta.after.slot = UINT32_MAX;
        const auto read = [&](const auto& image, uint32_t slot) {
            Key key;
            std::memcpy(&key,image.data()+size_t(slot)*stride,stride);
            return key;
        };
        // A non-root has one predecessor and a strictly larger frame, so a
        // cycle or a shared tail fails without a capacity-sized visited map.
        for (bool after : {false,true}) {
            const auto& image = after ? block.after : block.before;
            uint32_t count = 0;
            for (uint32_t track = 0; track < tracks; ++track) {
                uint32_t slot = track, previous = 0, frame = 0;
                do {
                    if (slot >= h.capacity || ++count > h.capacity) return MMS_E_ARGUMENT;
                    const auto key = read(image,slot);
                    if (slot != track && (slot < tracks || key.previous != previous ||
                        key.frame <= frame)) return MMS_E_ARGUMENT;
                    if (key.next && key.next < tracks) return MMS_E_ARGUMENT;
                    if (const auto it = changed.find(slot); it != changed.end()) {
                        auto& delta = model.changes[it->second];
                        auto& row = after ? delta.after : delta.before;
                        row.slot = slot;
                        row.frame = key.frame;
                        row.previous = key.previous;
                        row.next = key.next;
                        row.selected = key.allocated;
                        if constexpr (Morph) {
                            row.morphIndex = track;
                            row.weight = key.value;
                        } else {
                            row.boneIndex = track;
                            row.physicsDisabled = key.physicsDisabled;
                            std::memcpy(row.translation,key.position,sizeof(row.translation));
                            std::memcpy(row.rotation,key.rotation,sizeof(row.rotation));
                            std::memcpy(row.interpolation,key.interpolation,sizeof(row.interpolation));
                        }
                    }
                    previous = slot;
                    frame = key.frame;
                    slot = key.next;
                } while (slot);
            }
            if (!after && count != h.keyCount) return MMS_E_STALE;
        }
        for (const auto& delta : model.changes) {
            if (delta.after.slot != UINT32_MAX) continue;
            if (delta.before.slot == UINT32_MAX) return MMS_E_UNSUPPORTED;
            const auto empty = read(block.after,delta.before.slot);
            if (empty.frame || empty.previous || empty.next || empty.allocated > 1) return MMS_E_UNSUPPORTED;
        }
        if (!model.flags) return MMS_OK;
        const auto& flags = *model.flags;
        const auto start = offsetof(mdl::ModelRecord,keyVisitMap);
        const auto end = start + sizeof(mdl::ModelRecord::keyVisitMap);
        if (flags.before.size() != sizeof(mdl::ModelRecord) || flags.after.size() != sizeof(mdl::ModelRecord))
            return MMS_E_STALE;
        // The bitmap is an assertion about reachability, never a write to the
        // native work buffer. Reject unrelated edits to the same model.
        for (const auto& span : flags.changed) {
            if (span.offset < start || span.offset >= end || span.bytes > end - span.offset)
                return MMS_E_UNSUPPORTED;
            for (size_t i = span.offset; i < span.offset + span.bytes; ++i) {
                const auto slot = uint32_t(i-start);
                const auto it = changed.find(slot);
                if (slot < tracks || it == changed.end()) return MMS_E_UNSUPPORTED;
                const auto& delta = model.changes[it->second];
                if (flags.before[i] != (delta.before.slot == slot) || flags.after[i] != (delta.after.slot == slot))
                    return MMS_E_UNSUPPORTED;
            }
        }
        return MMS_OK;
    }

    MmsResult Decode(const LegacySceneMemoryView& view, const LegacySceneMemoryEdits& edits) {
        if (edits.ContainsPreviewKeys()) return MMS_E_BUSY;
        if (!edits.Meshes().empty()) return MMS_E_UNSUPPORTED;
        for (const auto& block : edits.Blocks()) {
            if (!block.allocationIndex || !block.storageType || !block.changedPointers.empty())
                return MMS_E_UNSUPPORTED;
            const bool keys = *block.storageType == typeid(Key);
            if (!keys && (Morph || *block.storageType != typeid(mdl::ModelRecord))) return MMS_E_UNSUPPORTED;
            Set h{};
            const bool owned = [&] {
                if constexpr (Morph) return view.MorphKeyBlockOwner(block,h);
                else return view.BoneKeyBlockOwner(block,h);
            }();
            if (!owned || !h.projectEpoch || h.modelSlot >= kModelSlotCount ||
                h.sceneRevision != edits.SceneRevision() || h.frame != edits.SceneFrame()) return MMS_E_STALE;
            auto& model = models[h.modelSlot];
            auto*& destination = keys ? model.keys : model.flags;
            if (destination || (model.header.poolGeneration && std::memcmp(&model.header,&h,sizeof(h))))
                return MMS_E_STALE;
            destination = &block;
            model.header = h;
        }
        rows.reserve(models.size());
        size_t remaining = (64u * 1024u * 1024u) / sizeof(Delta);
        for (auto& [slot,model] : models) {
            if (auto r = DecodeModel(model,remaining)) return r;
            rows.push_back({model.header,uint32_t(model.changes.size()),0,model.changes.data()});
        }
        batch.modelCount = uint32_t(rows.size());
        batch.models = rows.data();
        return MMS_OK;
    }
};
using LegacyBoneKeyProjection = LegacyKeyProjection<false>;
using LegacyMorphKeyProjection = LegacyKeyProjection<true>;
}
