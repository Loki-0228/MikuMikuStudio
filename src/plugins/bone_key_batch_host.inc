// Included by the scene history provider. The ABI carries no editable native
// buffers. Convert both sides of each delta before obtaining a history gate.
namespace {
MmsResult MakeBoneKeyPayload(const MmsBoneKeyDeltaV1& delta, const mdl::ModelRecord& model,
                             uint32_t capacity, BoneKeyPayloadEdit& edit) {
    const auto& before = delta.before;
    const auto& after = delta.after;
    edit.insert = before.slot == UINT32_MAX;
    edit.remove = after.slot == UINT32_MAX;
    const auto& present = edit.insert ? after : before;
    edit.slot = present.slot;
    edit.bone = present.boneIndex;
    if (edit.slot >= capacity || edit.bone >= model.boneCount) return MMS_E_ARGUMENT;
    if (edit.insert || edit.remove) {
        MmsRegisteredBoneKeyV1 absent{};
        absent.slot = UINT32_MAX;
        const auto& missing = edit.insert ? before : after;
        if (edit.slot < model.boneCount || std::memcmp(&absent,&missing,sizeof(absent))) return MMS_E_ARGUMENT;
    } else if (after.slot != edit.slot || after.boneIndex != edit.bone) return MMS_E_ARGUMENT;

    const auto convert = [](const MmsRegisteredBoneKeyV1& row, mdl::BoneKey& key) {
        key.frame = row.frame;
        key.previous = row.previous;
        key.next = row.next;
        key.allocated = row.selected;
        key.physicsDisabled = row.physicsDisabled;
        std::memcpy(key.position,row.translation,sizeof(key.position));
        std::memcpy(key.rotation,row.rotation,sizeof(key.rotation));
        std::memcpy(key.interpolation,row.interpolation,sizeof(key.interpolation));
    };
    if (before.reserved[0] || before.reserved[1] || after.reserved[0] || after.reserved[1])
        return MMS_E_ARGUMENT;
    if (!edit.insert) {
        convert(before,edit.before);
        // Private bytes are absent from the sample. Preserve them across
        // replacement and let the planner retain the true image for undo.
        std::memcpy(edit.before.reserved,model.boneKeys[edit.slot].reserved,sizeof(edit.before.reserved));
    }
    if (!edit.remove) {
        convert(after,edit.after);
        std::memcpy(edit.after.reserved,edit.before.reserved,sizeof(edit.after.reserved));
    }
    return MMS_OK;
}

MmsResult PlanBoneKeyModels(MMDApp& app, const MmsBoneKeyBatchV1& batch, SceneChange& group) {
    auto& scope = *group.ordinary;
    scope.samples.reserve(batch.modelCount);
    std::vector<BoneKeyPayloadEdit> edits;
    for (uint32_t n = 0; n < batch.modelCount; ++n) {
        const auto& input = batch.models[n];
        const auto& h = input.expected;
        if (h.modelSlot >= kModelSlotCount || (n && h.modelSlot <= batch.models[n-1].expected.modelSlot) ||
            input.reserved || !input.count || !input.changes) return MMS_E_ARGUMENT;
        if (h.frame != scope.frame || h.sceneRevision != scope.revision ||
            !BoneOwnerCurrent(app,h.modelSlot,h.object)) return MMS_E_STALE;
        MmsBoneKeySetV1 live{{sizeof(live),1,0},h.object,h.projectEpoch,0,0,h.modelSlot};
        if (auto r = ReadRegisteredBoneKeys(app,live,nullptr,0)) return r;
        if (std::memcmp(&live,&h,sizeof(h))) return MMS_E_STALE;
        if (!h.boneCount || input.count > h.capacity) return MMS_E_ARGUMENT;
        const auto& model = *mdl::Mdl(app.ModelSlot(h.modelSlot));
        if (auto r = CheckBoneStorage(app,h.modelSlot,model)) return r;
        edits.clear();
        edits.reserve(input.count);
        for (uint32_t i = 0; i < input.count; ++i) {
            BoneKeyPayloadEdit edit{};
            if (auto r = MakeBoneKeyPayload(input.changes[i],model,h.capacity,edit)) return r;
            if (i && edit.slot <= edits.back().slot) return MMS_E_ARGUMENT;
            edits.push_back(edit);
        }
        std::shared_ptr<HistoryChange> child;
        uint32_t maximum = 0;
        if (auto r = PlanBoneKeyPayload(app,h.modelSlot,edits,child,maximum)) return r;
        scope.samples.push_back(h);
        if (child) {
            scope.maximumAfter = (std::max)(scope.maximumAfter,maximum);
            group.children.push_back(std::move(child));
        }
    }
    return MMS_OK;
}
}
static MmsResult PlanMorphKeyModel(MMDApp& app, const MmsMorphKeyModelEditV1& input, SceneChange& group,
                                   const MmsPoseModelEditV1* pose = nullptr) {
    auto& scope = *group.ordinary;
    const auto& h = input.expected;
    if (h.modelSlot >= kModelSlotCount || input.reserved || !input.count || !input.changes)
        return MMS_E_ARGUMENT;
    if (h.frame != scope.frame || h.sceneRevision != scope.revision ||
        !BoneOwnerCurrent(app,h.modelSlot,h.object)) return MMS_E_STALE;
    MmsMorphKeySetV1 live{{sizeof(live),1,0},h.object,h.projectEpoch,0,0,h.modelSlot};
    if (auto r = ReadRegisteredMorphKeys(app,live,nullptr,0)) return r;
    if (std::memcmp(&live,&h,sizeof(h))) return MMS_E_STALE;
    std::shared_ptr<HistoryChange> child;
    uint32_t maximum = 0;
    if (auto r = PlanMorphKeyPayload(app,scope.history,input,child,maximum,pose)) return r;
    scope.morphSamples.push_back(h);
    if (child) {
        scope.maximumAfter = (std::max)(scope.maximumAfter,maximum);
        group.children.push_back(std::move(child));
    }
    return MMS_OK;
}

static MmsResult PlanMorphKeyModels(MMDApp& app, const MmsMorphKeyBatchV1& batch, SceneChange& group) {
    group.ordinary->morphSamples.reserve(batch.modelCount);
    for (uint32_t n = 0; n < batch.modelCount; ++n) {
        const auto& input = batch.models[n];
        if (n && input.expected.modelSlot <= batch.models[n-1].expected.modelSlot) return MMS_E_ARGUMENT;
        if (auto r = PlanMorphKeyModel(app,input,group)) return r;
    }
    return MMS_OK;
}

static MmsResult PlanDisplayKeyModels(MMDApp& app, const MmsDisplayKeyBatchV1& batch, SceneChange& group) {
    auto& scope = *group.ordinary;
    scope.displaySamples.reserve(batch.modelCount);
    for (uint32_t n = 0; n < batch.modelCount; ++n) {
        const auto& input = batch.models[n];
        const auto& h = input.expected;
        if (h.modelSlot >= kModelSlotCount || (n && h.modelSlot <= batch.models[n-1].expected.modelSlot) ||
            h.reserved || input.reserved || !input.count || !input.changes) return MMS_E_ARGUMENT;
        if (h.frame != scope.frame || h.sceneRevision != scope.revision ||
            !BoneOwnerCurrent(app,h.modelSlot,h.object)) return MMS_E_STALE;
        MmsDisplayKeySetV1 live{{sizeof(live),1,0},h.object,h.projectEpoch,0,0,h.modelSlot};
        if (auto r = ReadRegisteredDisplayKeys(app,live,nullptr,0,nullptr,0,nullptr,0)) return r;
        if (std::memcmp(&live,&h,sizeof(h))) return MMS_E_STALE;
        if (input.count > uint64_t(h.keyCount)*(uint64_t(h.ikCount)+h.parentCount+1)) return MMS_E_ARGUMENT;
        std::shared_ptr<HistoryChange> child;
        if (auto r = PlanDisplayKeyPayload(app,input,child)) return r;
        scope.displaySamples.push_back(h);
        if (child) group.children.push_back(std::move(child));
    }
    return MMS_OK;
}

template<class Batch>
static MmsResult PrepareRegisteredKeyBatch(MMDApp& app, SharedHistory& history, const Batch& batch,
                              const std::shared_ptr<SceneEditSourceProof>& proof,
                              std::unique_ptr<SharedHistory::NativeTransaction>& transaction) {
    transaction.reset();
    if (NativeHistory(&app) != &history || BoundNativePoseHistory(&app) || app.sceneRecoveryPending)
        return MMS_E_NOT_READY;
    if (bool(batch.source) != bool(proof)) return MMS_E_UNSUPPORTED;
    if (batch.reserved || !batch.modelCount || batch.modelCount > kModelSlotCount || !batch.models)
        return MMS_E_ARGUMENT;
    if (!Ready(app,false)) return MMS_E_BUSY;
    if (auto r = history.CheckNativeEdit()) return r;
    if (app.CameraMode()) return MMS_E_UNSUPPORTED;
    auto group = std::make_shared<SceneChange>();
    group->proof = proof;
    group->sourceId = batch.source;
    if (auto r = group->CheckSource()) return r;
    const auto maximum = app.state.lastRegisteredFrame;
    group->ordinary.emplace(SceneChange::OrdinaryScope{app,history,app.SceneGeneration(),app.SceneRevision(),
                                                       app.CurrentFrame(),maximum,maximum,{},{},{}});
    constexpr bool bone = std::is_same_v<Batch,MmsBoneKeyBatchV1>;
    constexpr bool display = std::is_same_v<Batch,MmsDisplayKeyBatchV1>;
    if constexpr (bone) {
        if (auto r = PlanBoneKeyModels(app,batch,*group)) return r;
    } else if constexpr (display) {
        if (auto r = PlanDisplayKeyModels(app,batch,*group)) return r;
    } else if (auto r = PlanMorphKeyModels(app,batch,*group)) return r;
    if (group->children.empty()) return MMS_OK;
    std::shared_ptr<HistoryChange> change = std::move(group);
    NativeHistoryAction label = kLegacyBoneHistoryLabel;
    if (!proof) {
        label = {bone ? "Plugin bone keys" : display ? "Plugin display keys" : "Plugin morph keys",
                 HistoryKind::PluginMotion};
        if (auto r = GuardPluginPoseChange(app,history,change)) return r;
    }
    return history.PrepareNative(label,std::move(change),transaction,SharedHistory::NativeIntent::ExplicitCommit);
}

MmsResult PrepareBoneKeyBatch(MMDApp& app, SharedHistory& history, const MmsBoneKeyBatchV1& batch,
                              const std::shared_ptr<SceneEditSourceProof>& proof,
                              std::unique_ptr<SharedHistory::NativeTransaction>& transaction) {
    return PrepareRegisteredKeyBatch(app,history,batch,proof,transaction);
}
MmsResult PrepareMorphKeyBatch(MMDApp& app, SharedHistory& history, const MmsMorphKeyBatchV1& batch,
                              const std::shared_ptr<SceneEditSourceProof>& proof,
                              std::unique_ptr<SharedHistory::NativeTransaction>& transaction) {
    return PrepareRegisteredKeyBatch(app,history,batch,proof,transaction);
}

template<class Batch>
static MmsResult ApplyRegisteredKeysFromPlugin(MMDApp& app, const Batch& batch,
                                  const std::shared_ptr<SceneEditSourceProof>& proof) {
    auto* history = NativeHistory(&app);
    if (!history) return MMS_E_NOT_READY;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    if (auto r = PrepareRegisteredKeyBatch(app,*history,batch,proof,transaction)) return r;
    if (!transaction) return MMS_OK;
    if (auto r = history->CommitNative(std::move(transaction))) return r;
    PublishBoundHistoryEffects(app,*history,history->LastPublicationEffects(),
                               history->LastPublicationRequiresPhysicsReset());
    return MMS_OK;
}

MmsResult ApplyBoneKeysFromPlugin(MMDApp& app, const MmsBoneKeyBatchV1& batch,
                                  const std::shared_ptr<SceneEditSourceProof>& proof) {
    return ApplyRegisteredKeysFromPlugin(app,batch,proof);
}
MmsResult ApplyDisplayKeysFromPlugin(MMDApp& app, const MmsDisplayKeyBatchV1& batch,
                                  const std::shared_ptr<SceneEditSourceProof>& proof) {
    return ApplyRegisteredKeysFromPlugin(app,batch,proof);
}
MmsResult ApplyMorphKeysFromPlugin(MMDApp& app, const MmsMorphKeyBatchV1& batch,
                                   const std::shared_ptr<SceneEditSourceProof>& proof) {
    return ApplyRegisteredKeysFromPlugin(app,batch,proof);
}
