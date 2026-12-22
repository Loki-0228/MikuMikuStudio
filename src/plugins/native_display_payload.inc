// Included in native_display_keys.cpp to share the display history candidate.
namespace {
bool EmptyParentIdentity(const MmsObjectRef& object, const MmsId& bone) noexcept {
    return !object.id.lo && !object.id.hi && !object.generation && !bone.lo && !bone.hi;
}

MmsResult CheckDisplayParent(MMDApp& app, const MmsDisplayParentV1& pair,
                             const MmsObjectRef& object, const MmsId& bone) noexcept {
    if (pair.modelIndex == -1 || pair.modelIndex == -2)
        return EmptyParentIdentity(object,bone) ? MMS_OK : MMS_E_ARGUMENT;
    if (pair.modelIndex < 0 || pair.modelIndex >= int(kModelSlotCount) || pair.boneIndex < 0 ||
        (!object.id.lo && !object.id.hi) || !object.generation || (!bone.lo && !bone.hi)) return MMS_E_ARGUMENT;
    const auto* raw = app.ModelSlot(unsigned(pair.modelIndex));
    MmsObjectRef live{};
    uint32_t index = 0;
    if (!raw || !FindSceneObjectIdentity(raw,live) || live.generation != object.generation ||
        live.id.lo != object.id.lo || live.id.hi != object.id.hi ||
        !FindSceneElementIndex(raw,MMS_CHANNEL_BONES,bone,index) || index != unsigned(pair.boneIndex))
        return MMS_E_STALE;
    const auto& parent = *mdl::Mdl(raw);
    return parent.boneTable && index < parent.boneCount ? MMS_OK : MMS_E_STALE;
}

MmsResult EditDisplayColumn(MMDApp& app, const MmsDisplayKeyDeltaV1& delta, Patch& patch) noexcept {
    const auto& row = delta.expected;
    const auto& original = patch.before;
    const auto& value = original.value;
    if (delta.reserved || row.reserved) return MMS_E_ARGUMENT;
    const auto flags = (original.ik.empty() ? 0u : MMS_DISPLAY_KEY_HAS_IK) |
                       (original.parents.empty() ? 0u : MMS_DISPLAY_KEY_HAS_PARENTS);
    if (row.frame != value.frame || row.previous != value.previous || row.next != value.next ||
        row.visible != value.visible || row.selected != value.allocated || row.flags != flags)
        return MMS_E_STALE;

    if (delta.field == MMS_DISPLAY_EDIT_PARENT) {
        if (delta.before || delta.after || delta.index >= original.parents.size()) return MMS_E_ARGUMENT;
        const auto& before = original.parents[delta.index];
        if (delta.beforeParent.modelIndex != before.modelIndex || delta.beforeParent.boneIndex != before.boneIndex)
            return MMS_E_STALE;
        if (auto r = CheckDisplayParent(app,delta.beforeParent,delta.beforeObject,delta.beforeBone)) return r;
        if (auto r = CheckDisplayParent(app,delta.afterParent,delta.afterObject,delta.afterBone)) return r;
        const auto& target = delta.afterParent;
        if (target.modelIndex < 0 && (target.modelIndex != before.modelIndex || target.boneIndex != before.boneIndex) &&
            target.boneIndex != 0 && target.boneIndex != -1) return MMS_E_ARGUMENT;
        patch.after.parents[delta.index] = {target.modelIndex,target.boneIndex};
        return MMS_OK;
    }

    if (delta.beforeParent.modelIndex || delta.beforeParent.boneIndex ||
        delta.afterParent.modelIndex || delta.afterParent.boneIndex ||
        !EmptyParentIdentity(delta.beforeObject,delta.beforeBone) || !EmptyParentIdentity(delta.afterObject,delta.afterBone) ||
        (delta.after > 1 && delta.after != delta.before)) return MMS_E_ARGUMENT;
    if (delta.field == MMS_DISPLAY_EDIT_VISIBLE) {
        if (delta.index) return MMS_E_ARGUMENT;
        if (value.visible != delta.before) return MMS_E_STALE;
        patch.after.value.visible = delta.after;
    } else if (delta.field == MMS_DISPLAY_EDIT_IK) {
        if (delta.index >= original.ik.size()) return MMS_E_ARGUMENT;
        if (original.ik[delta.index] != delta.before) return MMS_E_STALE;
        patch.after.ik[delta.index] = delta.after;
    } else return MMS_E_ARGUMENT;
    return MMS_OK;
}

// The caller has traversed the original chain. Only allocate full before/after
// images for the slots actually touched, in the same order for reads and writes.
MmsResult BuildDisplayPatches(MMDApp& app, const mdl::ModelRecord& model, const MmsDisplayKeyModelEditV1& input,
                              const std::vector<bool>& reachable, std::vector<Patch>& patches) {
    const auto order = [](const auto& d) { return std::tie(d.expected.slot,d.field,d.index); };
    patches.reserve((std::min)(std::size_t(input.count),reachable.size()));
    for (uint32_t i = 0; i < input.count; ++i) {
        const auto& delta = input.changes[i];
        const auto index = delta.expected.slot;
        if ((i && order(input.changes[i-1]) >= order(delta)) ||
            index >= reachable.size() || !reachable[index]) return MMS_E_ARGUMENT;
        if (patches.empty() || patches.back().slot != index) {
            Patch patch;
            patch.slot = index;
            patch.before = Payload::Capture(model.displayKeys[index],model.ikChainCount,model.boneOrderCount);
            patch.after = patch.before;
            patches.push_back(std::move(patch));
        }
        if (auto r = EditDisplayColumn(app,delta,patches.back())) return r;
    }
    patches.erase(std::remove_if(patches.begin(),patches.end(),[&](const Patch& p) {
        return p.after.Equals(model.displayKeys[p.slot],true);
    }),patches.end());
    return MMS_OK;
}
}

MmsResult PreviewDisplayKeyPayload(MMDApp& app, const MmsDisplayKeyModelEditV1& input,
                                   MmsDisplayKeyPreviewV1& out, uint8_t* ik, uint32_t ikCapacity,
                                   MmsDisplayParentStateV1* parents, uint32_t parentCapacity) noexcept {
    const auto& h = input.expected;
    if (h.modelSlot >= kModelSlotCount || h.reserved || input.reserved ||
        bool(input.count) != bool(input.changes) || (ikCapacity && !ik) || (parentCapacity && !parents))
        return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        MmsDisplayKeySetV1 live{{sizeof(live),1,0},h.object,h.projectEpoch,0,0,h.modelSlot};
        if (auto r = ReadRegisteredDisplayKeys(app,live,nullptr,0,nullptr,0,nullptr,0)) return r;
        if (std::memcmp(&live,&h,sizeof(h))) return MMS_E_STALE;
        if (!live.keyCount) return MMS_E_NOT_READY;
        if (input.count > uint64_t(h.keyCount)*(uint64_t(h.ikCount)+h.parentCount+1)) return MMS_E_ARGUMENT;
        if (ikCapacity < h.ikCount || parentCapacity < h.parentCount) return MMS_E_MEMORY;
        const auto& model = *mdl::Mdl(app.ModelSlot(h.modelSlot));
        if ((h.ikCount && !model.ikChains) || (h.parentCount && !model.boneOrderTable)) return MMS_E_NOT_READY;

        // The read above validated every link without yielding. A private
        // prediction does not need a history node, leases or writable storage.
        std::vector<Patch> patches;
        if (input.count) {
            std::vector<bool> reachable(h.slotCount);
            for (uint32_t slot=0, n=0; n<h.keyCount; ++n) {
                reachable[slot] = true;
                slot = model.displayKeys[slot].next;
            }
            if (auto r = BuildDisplayPatches(app,model,input,reachable,patches)) return r;
        }
        DisplayDeletion::FrameState state;
        MmsDisplayKeyPreviewV1 sample{{sizeof(sample),1,0}};
        // Payload publication at a negative playhead edits the registration
        // only. Evaluate the root for validity but keep every live column.
        if (auto r = DisplayDeletion::SampleTrack(app,model,patches,true,(std::max)(0,h.frame),
                h.frame>=0 && !patches.empty(),h.frame<0 || patches.empty(),state,&sample.activeSlot,h.keyCount)) return r;
        if (h.frame < 0) sample.activeSlot = UINT32_MAX;
        if (!patches.empty()) sample.flags = MMS_DISPLAY_PREVIEW_CHANGED;
        sample.visible = state.visible;
        bool different = state.visible != model.loadComplete;
        for (unsigned n=0; n<h.ikCount; ++n) {
            different |= state.ik[n] != model.ikChains[n].enabled;
            ik[n] = state.ik[n];
        }
        const auto* current = static_cast<const mdl::BoneOrderEntry*>(model.boneOrderTable);
        for (unsigned n=0; n<h.parentCount; ++n) {
            const auto& target = state.selectors[n];
            const auto& before = current[n];
            different |= target.linkedModel != before.linkedModel || target.linkedBone != before.linkedBone ||
                         target.windowStart != before.windowStart || target.windowEnd != before.windowEnd;
            parents[n] = {{target.linkedModel,target.linkedBone},target.windowStart,target.windowEnd};
        }
        if (different) sample.flags |= MMS_DISPLAY_PREVIEW_LIVE_CHANGED;
        out = sample;
        return MMS_OK;
    });
}

MmsResult PlanDisplayKeyPayload(MMDApp& app, const MmsDisplayKeyModelEditV1& input,
                                std::shared_ptr<HistoryChange>& out) noexcept {
    const auto slot = input.expected.modelSlot;
    if (slot >= kModelSlotCount || !input.count || !input.changes || input.reserved) return MMS_E_ARGUMENT;
    if (!app.ModelSlot(slot)) return MMS_E_STALE;
    return Boundary([&]() -> MmsResult {
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        if (!mdl::KeyPoolIdentity(model.displayKeys) || (model.ikChainCount && !model.ikChains) ||
            (model.boneOrderCount && !model.boneOrderTable)) return MMS_E_NOT_READY;
        const auto chain = Chain(model);
        if (!DisplayStorageIsolated(app,slot,CheckPayloadStorage(model))) return MMS_E_ARGUMENT;
        std::vector<bool> reachable(mdl::KeyPoolCapacity(model.displayKeys));
        for (const auto& entry : chain) reachable[entry.slot] = true;
        auto change = std::make_shared<DisplayDeletion>(app,slot,true);
        change->payloadEdit = true;
        // Channel order is part of the edit target. An in-place reorder must
        // invalidate a prepared commit even when the arrays have not moved.
        change->nameTable = model.boneTable;
        change->nameCount = model.boneCount;
        change->ikBones.reserve(model.ikChainCount);
        change->parentBones.reserve(model.boneOrderCount);
        for (unsigned i = 0; i < model.ikChainCount; ++i)
            change->ikBones.push_back(model.ikChains[i].boneIndex);
        const auto* selectors = static_cast<const mdl::BoneOrderEntry*>(model.boneOrderTable);
        for (unsigned i = 0; i < model.boneOrderCount; ++i)
            change->parentBones.push_back(selectors[i].boneIndex);
        auto& patches = change->patches;
        if (auto r = BuildDisplayPatches(app,model,input,reachable,patches)) return r;
        if (patches.empty()) { out.reset(); return MMS_OK; }
        // Retain both ends of each binding through undo and redo, including
        // parents referenced outside the interval containing the playhead.
        std::array<bool,kModelSlotCount> parents{};
        const auto add = [&](const mdl::BoneReference& pair) {
            if (pair.modelIndex < -2 || pair.modelIndex >= int(kModelSlotCount)) return MMS_E_ARGUMENT;
            if (pair.modelIndex < 0) return MMS_OK;
            const auto* raw = app.ModelSlot(unsigned(pair.modelIndex));
            if (!raw || !mdl::Mdl(raw)->boneTable) return MMS_E_NOT_READY;
            if (pair.boneIndex < 0 || unsigned(pair.boneIndex) >= mdl::Mdl(raw)->boneCount) return MMS_E_ARGUMENT;
            parents[pair.modelIndex] = true;
            return MMS_OK;
        };
        for (const auto& entry : chain) {
            const auto& key = model.displayKeys[entry.slot];
            if ((model.boneOrderCount && !key.selectorStates) || (model.ikChainCount && !key.ikStates))
                return MMS_E_NOT_READY;
            for (unsigned i = 0; i < model.boneOrderCount; ++i)
                if (auto r = add(key.selectorStates[i])) return r;
        }
        for (const auto& patch : patches)
            for (const auto& pair : patch.after.parents) if (auto r = add(pair)) return r;
        for (unsigned i = 0; i < parents.size(); ++i) if (parents[i]) {
            auto* raw = app.ModelSlot(i);
            const auto& parent = *mdl::Mdl(raw);
            change->pasteReferences.push_back({i,raw,parent.boneTable,parent.boneCount,
                RetainSceneObject(app,MMS_OBJECT_MODEL,i)});
        }
        out = std::move(change);
        return MMS_OK;
    });
}
