#pragma once
#include "legacy_scene_memory.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>

namespace mikumikustudio::plugins {
// A callback may modify a child array without touching its owning key.
// Resolve all three block types against the same immutable display sample.
struct LegacyDisplayKeyProjection {
    using Block = LegacySceneMemoryEdits::Block;
    using Delta = MmsDisplayKeyDeltaV1;
    struct Model {
        MmsDisplayKeySetV1 header{};
        std::vector<Delta> changes;
    };
    std::map<uint32_t,Model> models;
    std::vector<MmsDisplayKeyModelEditV1> rows;
    MmsDisplayKeyBatchV1 batch{{sizeof(batch),1,0}};

    static MmsResult DecodeBlock(const LegacySceneMemoryView& view, const Block& block,
                                 Model& model, uint32_t slot, size_t& remaining) {
        const bool visible = slot == UINT32_MAX;
        const bool parent = *block.storageType == typeid(mdl::BoneReference);
        const auto& h = model.header;
        const auto stride = block.elementBytes;
        const auto bytes = block.sourceCapacityBytes;
        if (!stride || !bytes || block.before.size() != bytes || block.after.size() != bytes ||
            block.changed.empty()) return MMS_E_STALE;
        MmsRegisteredDisplayKeyV1 row{};
        if (!visible && !view.CapturedDisplayKey(h.modelSlot,slot,row)) return MMS_E_STALE;
        size_t next = 0;
        for (const auto& span : block.changed) {
            if (!span.bytes || span.offset >= bytes || span.bytes > bytes-span.offset) return MMS_E_STALE;
            if (visible && (span.bytes != 1 || span.offset % stride != offsetof(mdl::DisplayKey,visible)))
                return MMS_E_UNSUPPORTED;
            // One change can cross a column boundary. A pair with disjoint
            // byte runs still produces a single edit with both signed indices.
            const size_t end = 1 + (span.offset+span.bytes-1)/stride;
            for (size_t n = (std::max)(next,span.offset/stride); n < end; ++n) {
                if (!remaining) return MMS_E_MEMORY;
                --remaining;
                if (visible && !view.CapturedDisplayKey(h.modelSlot,uint32_t(n),row)) return MMS_E_UNSUPPORTED;
                auto& edit = model.changes.emplace_back();
                edit.expected = row;
                edit.index = visible ? 0u : uint32_t(n);
                if (!parent) {
                    const auto offset = visible ? span.offset : n;
                    edit.field = visible ? MMS_DISPLAY_EDIT_VISIBLE : MMS_DISPLAY_EDIT_IK;
                    edit.before = block.before[offset];
                    edit.after = block.after[offset];
                    if (visible && row.visible != edit.before) return MMS_E_STALE;
                    if (edit.after > 1) return MMS_E_ARGUMENT;
                } else {
                    edit.field = MMS_DISPLAY_EDIT_PARENT;
                    const auto pair = [&](const auto& image) {
                        mdl::BoneReference p{};
                        std::memcpy(&p,image.data()+n*stride,sizeof(p));
                        return MmsDisplayParentV1{p.modelIndex,p.boneIndex};
                    };
                    edit.beforeParent = pair(block.before);
                    edit.afterParent = pair(block.after);
                    if (!view.CapturedDisplayParent(h,edit.beforeParent,edit.beforeObject,edit.beforeBone) ||
                        !view.CapturedDisplayParent(h,edit.afterParent,edit.afterObject,edit.afterBone)) return MMS_E_STALE;
                }
            }
            next = end;
        }
        return MMS_OK;
    }

    MmsResult Decode(const LegacySceneMemoryView& view, const LegacySceneMemoryEdits& edits) {
        batch = {{sizeof(batch),1,0}};
        rows.clear();
        models.clear();
        if (!view.OwnsEdits(edits)) return MMS_E_STALE;
        if (edits.ContainsPreviewKeys()) return MMS_E_BUSY;
        if (!edits.Meshes().empty()) return MMS_E_UNSUPPORTED;
        size_t remaining = (64u * 1024u * 1024u) / sizeof(Delta);
        for (const auto& block : edits.Blocks()) {
            MmsDisplayKeySetV1 h{};
            uint32_t slot = UINT32_MAX;
            if (!block.changedPointers.empty() || !view.DisplayKeyBlockOwner(block,h,slot))
                return MMS_E_UNSUPPORTED;
            if (h.sceneRevision != edits.SceneRevision() || h.frame != edits.SceneFrame()) return MMS_E_STALE;
            auto& model = models[h.modelSlot];
            if (model.header.poolGeneration && std::memcmp(&model.header,&h,sizeof(h))) return MMS_E_STALE;
            model.header = h;
            if (auto r = DecodeBlock(view,block,model,slot,remaining)) return r;
        }
        rows.reserve(models.size());
        for (auto& [slot,model] : models) {
            auto& changes = model.changes;
            const auto order = [](const Delta& d){ return std::tie(d.expected.slot,d.field,d.index); };
            std::sort(changes.begin(),changes.end(),[&](const Delta& a,const Delta& b){ return order(a)<order(b); });
            rows.push_back({model.header,uint32_t(changes.size()),0,changes.data()});
        }
        batch.modelCount = uint32_t(rows.size());
        batch.models = rows.data();
        return MMS_OK;
    }
};
}
