// Included by the scene history provider. Both command origins publish the
// same owned deltas. No ABI arrays or plugin callbacks survive publication.
namespace {
MmsResult PlanKeyedPoseRow(const MmsKeyedBoneEditV1& input, const mdl::ModelRecord& model, int frame,
                           unsigned char* raw, BoneChange::Delta& d) {
    const auto& key = input.key;
    constexpr unsigned channels = MMS_POSE_TRANSLATION_X | MMS_POSE_TRANSLATION_Y |
                                  MMS_POSE_TRANSLATION_Z | MMS_POSE_ROTATION;
    if (!input.components || (input.components & ~channels) || key.reserved[0] || key.reserved[1] ||
        key.boneIndex >= model.boneCount) return MMS_E_ARGUMENT;
    d.index = key.boneIndex;
    if (frame < 0) return MMS_E_UNSUPPORTED;
    if (key.frame != static_cast<uint32_t>(frame)) return MMS_E_STALE;
    const auto slot = BoneKeyAtFrame(model,d.index,frame);
    if (key.slot == UINT32_MAX) return slot == SIZE_MAX ? MMS_E_UNSUPPORTED : MMS_E_STALE;
    if (slot != key.slot) return MMS_E_STALE;
    if (bone_curve::HasAuthoredTrack(raw,d.index)) return MMS_E_UNSUPPORTED;
    d.keyIndex = key.slot;
    d.keyBefore = model.boneKeys[key.slot];
    const auto& original = d.keyBefore;
    if (original.frame != key.frame || original.previous != key.previous || original.next != key.next ||
        original.physicsDisabled != key.physicsDisabled ||
        std::memcmp(original.position,key.translation,sizeof(key.translation)) ||
        std::memcmp(original.rotation,key.rotation,sizeof(key.rotation)) ||
        std::memcmp(original.interpolation,key.interpolation,sizeof(key.interpolation))) return MMS_E_STALE;

    d.before = ReadBone(model,d.index);
    if (std::memcmp(d.before.position.data(),input.beforeTranslation,sizeof(input.beforeTranslation)) ||
        std::memcmp(d.before.rotation.data(),input.beforeRotation,sizeof(input.beforeRotation))) return MMS_E_STALE;
    d.after = d.before;
    d.keyAfter = original;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (!(input.components & (1u << axis))) continue;
        const auto value = input.translation[axis];
        if (!std::memcmp(&value,&d.before.position[axis],sizeof(float)) &&
            !std::memcmp(&value,&original.position[axis],sizeof(float))) continue;
        d.mask |= 1u << axis;
        d.after.position[axis] = d.keyAfter.position[axis] = value;
    }
    if ((input.components & MMS_POSE_ROTATION) &&
        (std::memcmp(input.rotation,d.before.rotation.data(),sizeof(input.rotation)) ||
         std::memcmp(input.rotation,original.rotation,sizeof(input.rotation)))) {
        d.mask |= MMS_POSE_ROTATION;
        std::memcpy(d.after.rotation.data(),input.rotation,sizeof(input.rotation));
        std::memcpy(d.keyAfter.rotation,input.rotation,sizeof(input.rotation));
    }
    if (!FiniteBone(d.before) || !FiniteBone(d.after)) return MMS_E_ARGUMENT;
    for (float value : original.position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
    for (float value : original.rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
    return MMS_OK;
}

MmsResult PlanPoseFlag(const MmsBoneEditFlagV1& input, const mdl::ModelRecord& model,
                       int32_t mode, BoneChange::Delta& d) {
    if (input.index >= model.boneCount || input.after > 1 || input.reserved[0] || input.reserved[1] ||
        input.reserved[2] || input.before.reserved) return MMS_E_ARGUMENT;
    MmsLocalBonePoseV1 live;
    CopyBoneSample(model.boneTable[input.index],model.bonePhysicsState[input.index],mode,live);
    if (std::memcmp(&live,&input.before,sizeof(live))) return MMS_E_STALE;
    if (live.edited == input.after) return MMS_OK;
    if (d.keyIndex == SIZE_MAX) {
        d.index = input.index;
        d.before = d.after = ReadBone(model,d.index);
    }
    d.mask |= 16;
    d.after.dirty = input.after;
    return MMS_OK;
}

MmsResult PlanPoseModels(MMDApp& app, SharedHistory& history, const MmsPoseBatchV1& batch, SceneChange& group) {
    uint64_t revision = 0;
    if (auto r = history.Revision(revision)) return r;
    std::shared_ptr<BoneChange> bones;
    std::shared_ptr<MorphChange> morphs;
    uint64_t remaining = batch.morphKeyCount;
    for (uint32_t n = 0; n < batch.modelCount; ++n) {
        const auto& edit = batch.models[n];
        const auto slot = edit.modelSlot;
        if (!BoneOwnerCurrent(app,slot,edit.object)) return MMS_E_STALE;
        auto* raw = app.ModelSlot(slot);
        const auto& model = *mdl::Mdl(raw);
        if (edit.boneEditCount || edit.flagEditCount) {
            if (!model.boneTable || !model.boneKeys || !edit.bonePoolGeneration ||
                edit.bonePoolGeneration != mdl::BoneKeyPoolIdentity(model.boneKeys)) return MMS_E_STALE;
            if (auto r = CheckBoneStorage(app,slot,model)) return r;
            if (edit.boneEditCount > model.boneCount || edit.flagEditCount > model.boneCount ||
                (edit.boneEditCount && !edit.bones) || (edit.flagEditCount && !edit.flags)) return MMS_E_ARGUMENT;
            if (edit.flagEditCount) {
                if (app.PlaybackPhysicsMode() != batch.physicsMode) return MMS_E_STALE;
                if (!model.bonePhysicsState) return MMS_E_NOT_READY;
                if (!LocalPoseStorageIsolated(app,slot)) return MMS_E_STALE;
            }
            BoneChange::Model* target = nullptr;
            // Merge both sorted arrays. A pose and its explicit mark always
            // share one before image, one target and one history participant.
            uint32_t j = 0, k = 0, previous = 0;
            while (j < edit.boneEditCount || k < edit.flagEditCount) {
                const auto bone = j < edit.boneEditCount ? edit.bones[j].key.boneIndex : UINT32_MAX;
                const auto flag = k < edit.flagEditCount ? edit.flags[k].index : UINT32_MAX;
                const auto index = (std::min)(bone,flag);
                if (index >= model.boneCount || ((j || k) && index <= previous)) return MMS_E_ARGUMENT;
                previous = index;
                BoneChange::Delta delta;
                if (bone == index) {
                    if (auto r = PlanKeyedPoseRow(edit.bones[j++],model,batch.frame,raw,delta)) return r;
                }
                if (flag == index) {
                    if (auto r = PlanPoseFlag(edit.flags[k++],model,batch.physicsMode,delta)) return r;
                }
                if (!delta.mask) continue;
                if (!bones) {
                    bones = std::make_shared<BoneChange>(app,history,revision,nullptr,nullptr,true);
                }
                if (!target) {
                    target = &bones->models.emplace_back(app,slot,edit.object.generation);
                    target->deltas.reserve((std::max)(edit.boneEditCount,edit.flagEditCount));
                }
                if (delta.mask & 16) target->flagScales.emplace_back(index,bone_scale::Pose(raw,int(index)));
                target->deltas.push_back(delta);
            }
        }
        if (edit.morphEditCount) {
            if (!model.morphs || !model.morphKeys || !edit.morphPoolGeneration ||
                edit.morphPoolGeneration != mdl::MorphKeyPoolIdentity(model.morphKeys)) return MMS_E_STALE;
            if (auto r = CheckMorphStorage(app,slot,model)) return r;
            if (!edit.morphs || edit.morphEditCount > model.morphCount) return MMS_E_ARGUMENT;
            MorphChange::Model* target = nullptr;
            for (uint32_t j = 0; j < edit.morphEditCount; ++j) {
                const auto& row = edit.morphs[j];
                if (row.index >= model.morphCount || (j && row.index <= edit.morphs[j-1].index) ||
                    !std::isfinite(row.before) || !std::isfinite(row.after)) return MMS_E_ARGUMENT;
                if (std::memcmp(&row.before,&model.morphs[row.index].value,sizeof(float))) return MMS_E_STALE;
                if (!std::memcmp(&row.before,&row.after,sizeof(float))) continue;
                if (!morphs) {
                    morphs = std::make_shared<MorphChange>(app,history,revision,nullptr,nullptr,true);
                }
                if (!target) {
                    target = &morphs->models.emplace_back(app,slot,edit.object.generation);
                    target->deltas.reserve(edit.morphEditCount);
                }
                target->deltas.push_back({row.index,row.before,row.after});
            }
        }
        if (edit.morphKeys) {
            const auto& keys = *edit.morphKeys;
            const auto& h = keys.expected;
            if (keys.count > remaining) return MMS_E_ARGUMENT;
            remaining -= keys.count;
            if (h.modelSlot != slot || std::memcmp(&h.object,&edit.object,sizeof(h.object)) ||
                h.projectEpoch != batch.projectEpoch || h.poolGeneration != edit.morphPoolGeneration)
                return MMS_E_STALE;
            if (!group.ordinary) {
                const auto maximum = app.state.lastRegisteredFrame;
                group.ordinary.emplace(SceneChange::OrdinaryScope{app,history,app.SceneGeneration(),
                    batch.sceneRevision,batch.frame,maximum,maximum,{},{},{}});
                group.ordinary->morphSamples.reserve(batch.modelCount);
            }
            if (auto r = PlanMorphKeyModel(app,keys,group,&edit)) return r;
        }
    }
    if (remaining) return MMS_E_ARGUMENT;
    if (bones) group.children.push_back(std::move(bones));
    if (morphs) group.children.push_back(std::move(morphs));
    return MMS_OK;
}
}

MmsResult PreparePoseBatch(MMDApp& app, SharedHistory& history, const MmsPoseBatchV1& batch,
                           const std::shared_ptr<SceneEditSourceProof>& proof,
                           std::unique_ptr<SharedHistory::NativeTransaction>& transaction) {
    transaction.reset();
    if (NativeHistory(&app) != &history || BoundNativePoseHistory(&app) || app.sceneRecoveryPending)
        return MMS_E_NOT_READY;
    if (bool(batch.source) != bool(proof)) return MMS_E_UNSUPPORTED;
    if (!batch.models || !batch.modelCount || batch.modelCount > kModelSlotCount) return MMS_E_ARGUMENT;
    if (!Ready(app,false)) return MMS_E_BUSY;
    if (auto r = history.CheckNativeEdit()) return r;
    if (app.CameraMode()) return MMS_E_UNSUPPORTED;
    if (app.CurrentFrame() != batch.frame || app.SceneRevision() != batch.sceneRevision) return MMS_E_STALE;
    auto group = std::make_shared<SceneChange>();
    group->proof = proof;
    group->sourceId = batch.source;
    if (auto r = group->CheckSource()) return r;
    if (auto r = PlanPoseModels(app,history,batch,*group)) return r;
    if (group->children.empty()) return MMS_OK;
    std::shared_ptr<HistoryChange> change = std::move(group);
    NativeHistoryAction label = kLegacyBoneHistoryLabel;
    if (!proof) {
        label = {"Plugin pose batch",HistoryKind::PluginMotion};
        if (auto r = GuardPluginPoseChange(app,history,change)) return r;
    }
    return history.PrepareNative(label,std::move(change),transaction,SharedHistory::NativeIntent::ExplicitCommit);
}

MmsResult ApplyPoseBatchFromPlugin(MMDApp& app, const MmsPoseBatchV1& batch,
                                    const std::shared_ptr<SceneEditSourceProof>& proof) {
    auto* history = NativeHistory(&app);
    if (!history) return MMS_E_NOT_READY;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    if (auto r = PreparePoseBatch(app,*history,batch,proof,transaction)) return r;
    if (!transaction) return MMS_OK;
    if (auto r = history->CommitNative(std::move(transaction))) return r;
    PublishBoundHistoryEffects(app,*history,history->LastPublicationEffects(),
                               history->LastPublicationRequiresPhysicsReset());
    return MMS_OK;
}
