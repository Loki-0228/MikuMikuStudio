#pragma once
#include "legacy_scene_memory.hpp"
#include "legacy_bone_key_projection.hpp"
#include <cstring>
#include <map>

namespace mikumikustudio::plugins {
// Decode only owned, frozen compatibility rows. Never infer the owner from
// the address of a model table or from a plugin-supplied pointer.
struct LegacyPoseProjection {
    using Block = LegacySceneMemoryEdits::Block;
    struct Model {
        MmsPoseModelEditV1 edit{};
        std::vector<MmsKeyedBoneEditV1> bones;
        std::vector<MmsMorphWeightEditV1> morphs;
        std::vector<MmsBoneEditFlagV1> flags;
        MmsMorphKeyModelEditV1 keyEdit{};
        std::vector<MmsMorphKeyDeltaV1> keys;
    };
    std::map<unsigned,Model> models;
    std::vector<MmsPoseModelEditV1> rows;
    MmsPoseBatchV1 batch{{sizeof(MmsPoseBatchV1),1,0}};

    template<class Sample>
    Model* Bind(const Sample& sample, const LegacySceneMemoryEdits& edits) {
        if (!sample.projectEpoch || sample.modelSlot >= kModelSlotCount ||
            sample.sceneRevision != edits.SceneRevision() || sample.frame != edits.SceneFrame() ||
            (batch.projectEpoch && sample.projectEpoch != batch.projectEpoch)) return nullptr;
        batch.projectEpoch = sample.projectEpoch;
        batch.sceneRevision = sample.sceneRevision;
        batch.frame = sample.frame;
        auto& model = models[sample.modelSlot];
        const auto& old = model.edit.object;
        if (old.generation && (old.generation != sample.object.generation ||
            old.id.lo != sample.object.id.lo || old.id.hi != sample.object.id.hi)) return nullptr;
        model.edit.object = sample.object;
        model.edit.modelSlot = sample.modelSlot;
        return &model;
    }

    // Multiple disjoint byte runs in a single row are one typed edit.
    template<class Record, class Decode>
    static MmsResult DecodeRows(const Block& block, uint32_t count, size_t begin, size_t end, Decode decode) {
        const size_t stride = sizeof(Record);
        if (block.elementBytes != stride || block.snapshotCount != count ||
            block.before.size() != count*stride || block.after.size() != block.before.size()) return MMS_E_STALE;
        size_t previous = SIZE_MAX;
        for (const auto& span : block.changed) {
            const auto index = span.offset / stride, offset = span.offset % stride;
            if (index >= count || offset < begin || offset >= end || span.bytes > end-offset)
                return MMS_E_UNSUPPORTED;
            if (previous == index) continue;
            previous = index;
            if (auto r = decode(uint32_t(index),block.before.data()+index*stride,
                                block.after.data()+index*stride)) return r;
        }
        return MMS_OK;
    }

    MmsResult Decode(const LegacySceneMemoryView& view, const LegacySceneMemoryEdits& edits) {
        if (edits.ContainsPreviewKeys()) return MMS_E_BUSY;
        if (!edits.Meshes().empty()) return MMS_E_UNSUPPORTED;
        size_t remaining = (64u * 1024u * 1024u) / sizeof(MmsMorphKeyDeltaV1);
        for (const auto& block : edits.Blocks()) {
            if (!block.allocationIndex || !block.storageType || !block.changedPointers.empty())
                return MMS_E_UNSUPPORTED;
            if (*block.storageType == typeid(mdl::BoneRecord)) {
                MmsBoneKeySetV1 sample{};
                if (!view.BonePoseBlockOwner(block,sample)) return MMS_E_STALE;
                auto* model = Bind(sample,edits);
                if (!model || !model->bones.empty() || (model->edit.bonePoolGeneration &&
                    model->edit.bonePoolGeneration != sample.poolGeneration)) return MMS_E_STALE;
                model->edit.bonePoolGeneration = sample.poolGeneration;
                using Record = mdl::BoneRecord;
                const auto xyz = offsetof(Record,trans), quat = offsetof(Record,rotQuat);
                const auto decode = [&](uint32_t index, const unsigned char* before,
                                         const unsigned char* after) -> MmsResult {
                    MmsKeyedBoneEditV1 row{};
                    std::memcpy(row.beforeTranslation,before+xyz,sizeof(row.beforeTranslation));
                    std::memcpy(row.beforeRotation,before+quat,sizeof(row.beforeRotation));
                    std::memcpy(row.translation,after+xyz,sizeof(row.translation));
                    std::memcpy(row.rotation,after+quat,sizeof(row.rotation));
                    for (unsigned axis = 0; axis < 3; ++axis)
                        if (std::memcmp(row.beforeTranslation+axis,row.translation+axis,sizeof(float)))
                            row.components |= 1u << axis;
                    if (std::memcmp(row.beforeRotation,row.rotation,sizeof(row.rotation)))
                        row.components |= MMS_POSE_ROTATION;
                    if (!row.components) return MMS_E_UNSUPPORTED;
                    mdl::BoneKey key{};
                    size_t slot = SIZE_MAX;
                    if (!view.CapturedBoneKey(sample.modelSlot,index,sample.frame,slot,key)) return MMS_E_STALE;
                    if (slot != SIZE_MAX && slot > UINT32_MAX) return MMS_E_UNSUPPORTED;
                    row.key.boneIndex = index;
                    row.key.slot = slot == SIZE_MAX ? UINT32_MAX : uint32_t(slot);
                    row.key.frame = slot == SIZE_MAX ? uint32_t(sample.frame) : key.frame;
                    row.key.previous = key.previous;
                    row.key.next = key.next;
                    row.key.selected = key.allocated;
                    row.key.physicsDisabled = key.physicsDisabled;
                    std::memcpy(row.key.translation,key.position,sizeof(row.key.translation));
                    std::memcpy(row.key.rotation,key.rotation,sizeof(row.key.rotation));
                    std::memcpy(row.key.interpolation,key.interpolation,sizeof(row.key.interpolation));
                    model->bones.push_back(row);
                    return MMS_OK;
                };
                if (auto r = DecodeRows<Record>(block,sample.boneCount,xyz,quat+sizeof(Record::rotQuat),decode)) return r;
            } else if (*block.storageType == typeid(mdl::MorphKey)) {
                LegacyMorphKeyProjection::Model keys;
                if (!view.MorphKeyBlockOwner(block,keys.header)) return MMS_E_STALE;
                auto* model = Bind(keys.header,edits);
                if (!model || !model->keys.empty() || (model->edit.morphPoolGeneration &&
                    model->edit.morphPoolGeneration != keys.header.poolGeneration)) return MMS_E_STALE;
                keys.keys = &block;
                if (auto r = LegacyMorphKeyProjection::DecodeModel(keys,remaining)) return r;
                model->keys = std::move(keys.changes);
                model->edit.morphPoolGeneration = keys.header.poolGeneration;
                model->keyEdit = {keys.header,uint32_t(model->keys.size()),0,model->keys.data()};
                model->edit.morphKeys = &model->keyEdit;
                batch.morphKeyCount += model->keys.size();
            } else if (*block.storageType == typeid(mdl::MorphRecord)) {
                MmsLocalMorphViewV1 sample{};
                if (!view.MorphBlockOwner(block,sample)) return MMS_E_STALE;
                auto* model = Bind(sample,edits);
                if (!model || !model->morphs.empty() || (model->edit.morphPoolGeneration &&
                    model->edit.morphPoolGeneration != sample.poolGeneration)) return MMS_E_STALE;
                model->edit.morphPoolGeneration = sample.poolGeneration;
                const auto weight = offsetof(mdl::MorphRecord,value);
                const auto decode = [&](uint32_t index, const unsigned char* before, const unsigned char* after) {
                    MmsMorphWeightEditV1 row{index};
                    std::memcpy(&row.before,before+weight,sizeof(row.before));
                    std::memcpy(&row.after,after+weight,sizeof(row.after));
                    model->morphs.push_back(row);
                    return MMS_OK;
                };
                if (auto r = DecodeRows<mdl::MorphRecord>(block,sample.morphCount,weight,weight+sizeof(float),decode))
                    return r;
            } else {
                MmsBoneKeySetV1 sample{};
                int32_t mode = 0;
                if (!view.BoneEditBlockOwner(block,sample,mode)) return MMS_E_UNSUPPORTED;
                auto* model = Bind(sample,edits);
                if (!model || !model->flags.empty() || (model->edit.bonePoolGeneration &&
                    model->edit.bonePoolGeneration != sample.poolGeneration)) return MMS_E_STALE;
                model->edit.bonePoolGeneration = sample.poolGeneration;
                batch.physicsMode = mode;
                if (block.elementBytes != 1 || block.snapshotCount != sample.boneCount ||
                    block.before.size() != sample.boneCount || block.after.size() != sample.boneCount)
                    return MMS_E_STALE;
                for (const auto& span : block.changed) {
                    if (span.offset >= sample.boneCount || span.bytes > sample.boneCount - span.offset)
                        return MMS_E_STALE;
                    for (size_t i = span.offset; i < span.offset + span.bytes; ++i) {
                        MmsBoneEditFlagV1 row{uint32_t(i),block.after[i]};
                        if (row.after > 1) return MMS_E_ARGUMENT;
                        if (!view.CapturedBonePose(sample.modelSlot,row.index,row.before) ||
                            row.before.edited != block.before[i]) return MMS_E_STALE;
                        model->flags.push_back(row);
                    }
                }
            }
        }
        rows.reserve(models.size());
        for (auto& [slot,model] : models) {
            auto& edit = model.edit;
            edit.boneEditCount = uint32_t(model.bones.size());
            edit.morphEditCount = uint32_t(model.morphs.size());
            edit.flagEditCount = uint32_t(model.flags.size());
            if (edit.flagEditCount) edit.flags = model.flags.data();
            if (edit.boneEditCount) edit.bones = model.bones.data();
            if (edit.morphEditCount) edit.morphs = model.morphs.data();
            rows.push_back(edit);
        }
        batch.modelCount = uint32_t(rows.size());
        batch.models = rows.data();
        return MMS_OK;
    }
};
}
