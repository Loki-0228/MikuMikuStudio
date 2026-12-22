struct MorphScene : BoneScene {
    mdl::MorphRecord morphs[2][3]{};
    mdl::PmdVertexMorphEntry vertices[2]{};
    MorphScene() {
        unsigned n = 0;
        for (auto* model : {first.record.get(), second.record.get()}) {
            model->morphs = morphs[n++]; model->morphCount = 3; model->morphKeys = mdl::MorphKeyPoolCreate(4);
            for (unsigned i = 0; i < 3; ++i) {
                model->morphs[i].type = 1; model->morphs[i].panel = mdl::MorphPanel::mouth;
                model->morphs[i].name[0] = char('A' + i); model->morphs[i].value = float(i) / 4;
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            morphs[i][0].offsetCount = 1; morphs[i][0].vertexEntries = &vertices[i];
        }
        view = std::make_shared<LegacySceneMemoryView>();
        Refresh(true);
    }
    ~MorphScene() {
        history.Reset();
        for (auto* model : {first.record.get(), second.record.get()}) {
            mdl::MorphKeyPoolDestroy(model->morphKeys); model->morphs = nullptr; model->morphCount = 0;
        }
    }
    mdl::MorphRecord& Projected(unsigned model, unsigned index) {
        return static_cast<mdl::MorphRecord*>(ModelAt(model).morph_data)[index];
    }
    void EditMorphs() { Projected(1, 0).value = 1.5f; Projected(2, 1).value = -.25f; }
};
void LocalMorphSnapshot() {
    struct Reader : legacy_test::ModelMarks {
        unsigned fault = 0;
        static MmsResult MMS_CALL ReadWeights(void* context, MmsLocalMorphViewV1* view,
                                              float* weights, uint32_t count) {
            auto& reader = *static_cast<Reader*>(static_cast<legacy_test::ModelMarks*>(context));
            if (auto r = ReadLocalMorphs(context, view, nullptr, 0)) return r;
            if (count != view->morphCount || !weights) return MMS_E_ARGUMENT;
            view->poolGeneration = 900 + view->modelSlot;
            for (uint32_t i = 0; i < count; ++i) {
                if (reader.fault == 1 && view->modelSlot == 2 && !i) continue;
                weights[i] = float(view->modelSlot) + .125f * i;
            }
            switch (reader.fault) {
            case 2: ++view->modelSlot; break;
            case 3: ++view->object.generation; break;
            case 4: ++view->projectEpoch; break;
            case 5: ++view->sceneRevision; break;
            case 6: ++view->frame; break;
            case 7: ++view->morphCount; break;
            case 8: view->poolGeneration = 0; break;
            case 9: view->reserved = 1; break;
            case 10: return MMS_E_NOT_READY;
            }
            return MMS_OK;
        }
    };
    MorphScene f;
    Reader reader{{f.app->state, f.app->SceneRevision(), SceneObjectIdentity}};
    LegacyMemoryCapacities caps;
    caps.camera = mdl::KeyPoolCapacity(f.app->CameraKeys());
    caps.models[1] = caps.models[2] = {4,4,0};
    caps.models[1].morphIdentity = 901;
    caps.models[2].morphIdentity = 902;
    caps = reader.Bind(caps);
    caps.readLocalMorphs = Reader::ReadWeights;
    const auto capture = [&] {
        return std::make_unique<LegacySceneMemory>(f.app->state, caps, f.app->SceneGeneration(),
                                                    f.app->SceneRevision(), true, &f.app->SceneLight());
    };
    f.view->Refresh(capture());
    Check(f.Projected(1,0).value == 1.f && f.Projected(2,1).value == 2.125f &&
          f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f,
          "the isolated weights must come only from the service");
    f.EditMorphs();
    f.ModelAt(2).bone_current_data[0].keyframe_position.x = 3.f;
    f.Capture();
    unsigned poses = 0, morphs = 0;
    for (const auto& block : f.edits->Blocks()) {
        MmsLocalMorphViewV1 morph{};
        MmsBoneKeySetV1 pose{};
        if (f.view->MorphBlockOwner(block, morph)) {
            Check((morph.modelSlot == 1 || morph.modelSlot == 2) && morph.morphCount == 3 &&
                  morph.poolGeneration == 900 + morph.modelSlot &&
                  block.sourceIdentity != reinterpret_cast<uintptr_t>(f.morphs[morph.modelSlot - 1]) &&
                  !f.view->BonePoseBlockOwner(block, pose), "morph identity must belong to the captured allocation");
            ++morphs;
        } else if (f.view->BonePoseBlockOwner(block, pose)) {
            Check(pose.modelSlot == 2 && pose.boneCount == 2 && pose.keyCount == 2 && pose.capacity == 4 &&
                  pose.projectEpoch == 1 && pose.poolGeneration == 3, "pose block must identify its full key sample");
            ++poses;
        }
    }
    Check(poses == 1 && morphs == 2, "all changed blocks have typed owners");
    for (reader.fault = 1; reader.fault <= 11; ++reader.fault) {
        if (reader.fault == 11) caps.readLocalMorphs = nullptr;
        bool refused = false;
        try { (void)capture(); } catch (const std::runtime_error&) { refused = true; }
        Check(refused && f.view->IsCurrent(*f.edits), "missing or stale local morph rows must not replace the view");
    }
    std::cout << "PASS isolated local morph weights, sample headers and typed owners\n";
}
void RegisteredMorphCommand() {
    MorphScene f;
    auto& m = *f.first.record;
    auto& peer = *f.second.record;
    m.morphKeys[1].next = 3;
    m.morphKeys[3] = {12,1,0,.75f,0x81,{7,8,9}};
    f.app->CurrentFrame() = 6;
    uint32_t cursor[3]{0,1,2};
    unsigned char active[3]{};
    m.morphKeyCursors = cursor;
    m.morphTrackActive = active;
    std::array<MmsRegisteredMorphKeyV1,4> rows{};
    MmsMorphKeySetV1 h{{sizeof(h),1,0},SceneObjectIdentity(&m),1,0,0,UINT32_MAX};
    Check(!ReadRegisteredMorphKeys(*f.app,h,rows.data(),4) && rows[2].slot == 3,"sample registered expression");
    MmsMorphKeyDeltaV1 delta{rows[2],rows[2]};
    MmsMorphKeyModelEditV1 input{h,1,0,&delta};
    std::shared_ptr<HistoryChange> change;
    std::unique_ptr<PreparedHistoryChange> next;
    unsigned maximum = 0;
    const auto plan = [&] { return PlanMorphKeyPayload(*f.app,f.history,input,change,maximum); };
    Check(!plan() && !change,"an identical raw mark is a no-op");
    delta.after.selected = 1;
    Check(!plan() && change && !change->RequiresPhysicsReset() && !change->Prepare(true,next),
          "a selection-only edit needs no physics or sampling");
    next->Publish();
    Check(m.morphKeys[3].allocated == 1 && cursor[1] == 1 && !active[1] && m.morphs[1].value == .25f &&
          !change->Prepare(false,next),"selection preserves the cursor and local edits");
    next->Publish();
    Check(m.morphKeys[3].allocated == 0x81,"restore original raw mark");
    delta = {rows[1],rows[1]};
    delta.after.next = 0;
    Check(plan() == MMS_E_ARGUMENT && !change,"reject unlink without an explicit slot removal");
    delta = {rows[2],rows[2]};
    delta.after.frame = 21;
    auto* oldPool = peer.morphKeys;
    peer.morphKeys = m.morphKeys;
    const auto alias = plan();
    peer.morphKeys = oldPool;
    Check(alias == MMS_E_UNSUPPORTED && !change,"reject aliased expression pools");
    Check(!plan() && change && maximum == 21 && change->RequiresPhysicsReset() && !change->Prepare(true,next),
          "prepare retime against a raw selected slot");
    peer.morphTrackActive = active;
    Check(!next->IsCurrent(),"an aliased cursor flag invalidates pending publication");
    peer.morphTrackActive = nullptr;
    cursor[1] = 2;
    Check(!next->IsCurrent(),"changing a pending cursor invalidates publication");
    cursor[1] = 1;
    m.morphKeys[3].allocated = 0;
    Check(!next->IsCurrent(),"do not commit over a newer selection");
    m.morphKeys[3].allocated = 0x81;
    Check(next->IsCurrent(),"restored inputs can publish");
    next->Publish();
    Check(m.morphKeys[3].frame == 21 && m.morphKeys[3].reserved[2] == 9 &&
          m.morphs[1].value == .25f && cursor[1] == 3 && active[1],"retime keeps private bytes and unregistered weight");
    f.app->CurrentFrame() = -2;
    m.morphKeys[3].allocated = 0;
    Check(!change->Prepare(false,next),"undo expression retime at a negative playhead");
    next->Publish();
    Check(m.morphKeys[3].frame == 12 && !m.morphKeys[3].allocated && m.morphs[1].value == .25f &&
          cursor[1] == 1 && active[1],"negative replay keeps a later selection and resolves the native root");
    m.morphKeyCursors = nullptr;
    m.morphTrackActive = nullptr;
}
void RegisteredMorphSource() {
    MorphScene f;
    auto& model = *f.first.record;
    const auto object = SceneObjectIdentity(&model);
    const auto generation = mdl::MorphKeyPoolIdentity(model.morphKeys);
    MmsMorphKeySetV1 sample{{sizeof(sample),1,0},object,1,0,0,UINT32_MAX};
    std::array<MmsRegisteredMorphKeyV1, 4> rows{};
    const auto read = [&] { return ReadRegisteredMorphKeys(*f.app,sample,rows.data(),uint32_t(rows.size())); };
    model.morphKeys[0].next = 3;
    model.morphKeys[3] = {12,0,0,-.375f,0x81};
    Check(read() == MMS_OK && sample.modelSlot == 1 && sample.capacity == 4 && sample.keyCount == 4 &&
          sample.poolGeneration == generation && rows[1].slot == 3 && rows[1].previous == 0 &&
          rows[1].weight == -.375f && rows[1].selected == 0x81, "read the stored base chain and raw selection");
    const auto frozen = rows;
    std::unique_ptr<mdl::MorphKeyPoolGrowth> growth;
    Check(mdl::MorphKeyPoolGrowth::Prepare(model,17,growth) && growth->Grows() && growth->Publish() &&
          growth->Accept(),"publish a larger expression pool for exact reads");
    growth.reset();
    auto* keys = model.morphKeys;
    keys[16] = keys[3];
    keys[0].next = 16;
    keys[3].value = std::numeric_limits<float>::quiet_NaN();
    failAfter = 0;
    const auto result = read();
    failAfter = -1;
    Check(result == MMS_OK && sample.poolGeneration == generation && sample.slotCount == 17 &&
          sample.capacity >= 17 && sample.keyCount == 4 && rows[1].slot == 16 && frozen[1].slot == 3,
          "growth and a poisoned free slot do not change the frozen read");
    const auto accepted = rows;
    const auto invalid = [&](const char* reason) {
        Check(read() == MMS_E_CONFLICT && !std::memcmp(rows.data(),accepted.data(),sizeof(rows)),reason);
    };
    keys[16].next = 1;
    invalid("reject a jump to a second root");
    keys[16].next = sample.capacity;
    invalid("reject a link past the backing pool");
    keys[16].next = 0;
    keys[16].previous = 2;
    invalid("reject an inconsistent predecessor");
    keys[16].previous = 0;
    keys[16].frame = 0;
    invalid("reject non-increasing frame numbers");
    keys[16].frame = 12;
    keys[16].value = std::numeric_limits<float>::quiet_NaN();
    invalid("reject non-finite weights only along reachable chains");
    model.morphCount = 0;
    Check(read() == MMS_OK && !sample.morphCount && !sample.keyCount && !sample.slotCount &&
          !sample.capacity && !sample.poolGeneration && !std::memcmp(rows.data(),accepted.data(),sizeof(rows)),
          "empty tracks expose no backing storage");
    model.morphCount = 3;
    std::cout << "PASS registered morph source, growth, empty tracks and five malformed chains\n";
}
void MorphHistory() {
    RegisteredMorphSource();
    RegisteredMorphCommand();
    LocalMorphSnapshot();
    MorphScene f; f.EditAll(); f.EditMorphs(); auto transaction = f.PrepareAll();
    Check(f.Unchanged() && f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f, "mixed morph preparation mutated native scene");
    f.view.reset(); f.edits.reset();
    failAfter = 0; const auto committed = f.history.CommitNative(std::move(transaction)); failAfter = -1;
    Check(committed == MMS_OK && f.history.UndoCount() == 1 && f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
        "morph/camera/bone atomic publish allocated or clamped weight");
    f.app->CurrentFrame() = 10; f.morphs[0][2].value = .9f;
    for (bool redo : {false, true, false, true}) {
        Check(f.history.History(redo) == MMS_OK && f.morphs[0][0].value == (redo ? 1.5f : 0) &&
              f.morphs[1][1].value == (redo ? -.25f : .25f) && f.morphs[0][2].value == .9f &&
              f.app->CurrentFrame() == 10 && f.app->CameraPositionX() == (redo ? 19.f : 1.f), "mixed morph replay changed unrelated weight/playhead");
    }
}
struct PoseSource final : SceneEditSourceProof {
    bool writable = true;
    MmsHandle token = 7;
    MmsResult Query(MmsSceneEditSourceV1& info) const noexcept override {
        info = {{sizeof(info),1,0},token,MMS_SCENE_EDIT_SOURCE_HOST_COMMAND,
                MMS_SCENE_EDIT_SOURCE_READABLE | (writable ? MMS_SCENE_EDIT_SOURCE_WRITABLE : 0u)};
        return MMS_OK;
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
};
MmsResult PrepareProjectedPose(MorphScene& f, SharedHistory& history, const std::shared_ptr<PoseSource>& proof,
                               std::unique_ptr<SharedHistory::NativeTransaction>& transaction) {
    LegacyPoseProjection projection;
    if (auto result = projection.Decode(*f.view,*f.edits)) return result;
    projection.batch.source = proof->token;
    return PreparePoseBatch(*f.app,history,projection.batch,proof,transaction);
}
void OrdinaryEditFlagStorage(MorphScene& f, SharedHistory& history) {
    Check(history.Reset() == MMS_OK, "reset ordinary flag storage history");
    f.Refresh(true);
    f.ModelAt(1).bone_edited[1] = 1;
    f.Projected(1,0).value = .5f;
    f.Capture();
    auto source = std::make_shared<PoseSource>();
    std::unique_ptr<SharedHistory::NativeTransaction> tx;
    auto& target = *f.first.record;
    auto& other = *f.second.record;
    const auto reject = [&](void* storage) {
        target.bonePhysicsState = static_cast<unsigned char*>(storage);
        Check(target.bonePhysicsState[1] == f.first.dirty[1], "aliased byte matches the captured edit flag");
        const auto result = PrepareProjectedPose(f,history,source,tx);
        target.bonePhysicsState = f.first.dirty;
        Check(result == MMS_E_STALE && !tx && !history.UndoCount() && f.morphs[0][0].value == 1.5f,
              "a flag alias must reject the entire mixed batch before publication");
    };
    reject(&target.morphs[0].value);
    reject(&target.boneKeys[3]);
    reject(&target.morphKeys[3]);
    const auto count = other.boneCount;
    other.boneCount = 0;
    reject(&other.morphs[2].value);
    reject(&other.morphKeys[3]);
    other.boneCount = count;

    // Adjacent borrowed roots have no registered capacity. The default
    // capacity for legacy readers would spuriously include the flag array.
    struct Borrowed {
        mdl::BoneKey bones[2]{};
        mdl::MorphKey morphs[3]{};
        unsigned char flags[2]{};
    } borrowed;
    auto* bones = other.boneKeys;
    auto* morphs = other.morphKeys;
    other.boneKeys = borrowed.bones;
    other.morphKeys = borrowed.morphs;
    target.bonePhysicsState = borrowed.flags;
    const auto result = PrepareProjectedPose(f,history,source,tx);
    target.bonePhysicsState = f.first.dirty;
    other.boneKeys = bones;
    other.morphKeys = morphs;
    Check(!result && tx, "disjoint borrowed root arrays must not block a valid pose batch");
    std::cout << "PASS explicit flag storage, morph-only model, key pool tails and borrowed roots\n";
}
void OrdinaryEditFlagSource(MorphScene& f, SharedHistory& history) {
    Check(history.Reset() == MMS_OK, "reset ordinary flag history");
    const auto originalMode = f.app->PlaybackPhysicsMode();
    const auto originalFrame = f.app->CurrentFrame();
    f.app->PlaybackPhysicsMode() = 3;
    f.app->CurrentFrame() = 5;
    auto& pose = f.first.bones[1];
    const auto oldPose = pose;
    const auto oldFlag = f.first.dirty[1];
    pose.hasRigidBody = 1;
    pose.ikBackup[0] = 13;
    f.first.dirty[1] = 0x41;
    f.Refresh(true);
    f.ModelAt(1).bone_edited[1] = 0;
    f.Capture();
    auto source = std::make_shared<PoseSource>();
    std::weak_ptr<PoseSource> retired = source;
    std::unique_ptr<SharedHistory::NativeTransaction> tx;
    const auto prepare = [&] {
        Check(!PrepareProjectedPose(f,history,source,tx) && tx, "prepare a standalone raw edit flag without a key");
    };
    for (int kind = 0; kind != 5; ++kind) {
        prepare();
        if (kind == 0) source->writable = false;
        if (kind == 1) pose.ikBackup[0] = 14;
        if (kind == 2) f.app->PlaybackPhysicsMode() = 2;
        if (kind == 3) f.first.dirty[1] = 1;
        if (kind == 4) f.second.record->boneSelection = f.first.dirty;
        Check(history.CommitNative(std::move(tx)) == MMS_E_STALE && !history.UndoCount() &&
              f.first.dirty[1] == (kind == 3 ? 1 : 0x41), "gate rejects stale source, backup, mode, mark or overlap");
        source->writable = true;
        pose.ikBackup[0] = 13;
        f.app->PlaybackPhysicsMode() = 3;
        f.first.dirty[1] = 0x41;
        f.second.record->boneSelection = f.second.selected;
    }
    prepare();
    Check(!history.CommitNative(std::move(tx)) && !f.first.dirty[1] &&
          pose.ikBackup[0] == 13 && pose.trans[0] == oldPose.trans[0], "only the edit mark changes");
    source.reset();
    Check(retired.expired() && !history.History(false) && f.first.dirty[1] == 0x41,
          "release the source and undo to the original non-boolean byte");
    pose.trans[1] += 1.f;
    Check(history.History(true) != MMS_OK && f.first.dirty[1] == 0x41 && history.RedoCount() == 1,
          "redo must not clear an intervening local edit");
    pose.trans[1] = oldPose.trans[1];
    Check(!history.History(true) && !f.first.dirty[1], "redo the marker after restoring the source");
    Check(!history.Reset(), "clear flag fixture");
    pose = oldPose;
    f.first.dirty[1] = oldFlag;
    f.app->CurrentFrame() = originalFrame;
    f.app->PlaybackPhysicsMode() = originalMode;
    std::cout << "PASS explicit bone flag gate, non-boolean undo and intervening pose rejection\n";
}
void OrdinaryBoneKeySource(MorphScene& f, SharedHistory& history) {
    Check(history.Reset() == MMS_OK, "reset ordinary key history");
    auto& key = f.first.record->boneKeys[1];
    key = {};
    key.rotation[3] = 1;
    key.reserved[0] = 91;
    f.Refresh(true);
    f.ModelAt(1).bone_keyframe_pool[1].selected = 1;
    f.Capture();
    LegacyBoneKeyProjection projection;
    Check(projection.Decode(*f.view,*f.edits) == MMS_OK && projection.batch.modelCount == 1 &&
          projection.batch.models[0].count == 1 && !projection.batch.models[0].changes[0].before.reserved[0],
          "capture only the public key data");
    auto source = std::make_shared<PoseSource>();
    std::weak_ptr<PoseSource> retired = source;
    projection.batch.source = source->token;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    const auto prepare = [&] {
        const auto r = PrepareBoneKeyBatch(*f.app,history,projection.batch,source,transaction);
        if (r) std::cerr << "ordinary key gate " << r << '\n';
        Check(r == MMS_OK && transaction, "prepare a key selection transaction");
    };
    for (int kind = 0; kind < 3; ++kind) {
        prepare();
        if (!kind) source->writable = false;
        if (kind == 1) ++source->token;
        if (kind == 2) ++f.app->CurrentFrame();
        Check(history.CommitNative(std::move(transaction)) == MMS_E_STALE && !key.allocated &&
              key.reserved[0] == 91 && !history.UndoCount() && !history.RedoCount(),
              "revoked source or changed frame cannot publish key edits");
        source->writable = true;
        source->token = projection.batch.source;
        if (kind == 2) --f.app->CurrentFrame();
    }
    prepare();
    Check(history.CommitNative(std::move(transaction)) == MMS_OK && key.allocated &&
          key.reserved[0] == 91 && !history.LastPublicationRequiresPhysicsReset(), "publish only key selection");
    source.reset();
    Check(retired.expired() && history.History(false) == MMS_OK && !key.allocated &&
          history.History(true) == MMS_OK && key.allocated && key.reserved[0] == 91,
          "key history cannot require the command source or export private data");
    std::cout << "PASS ordinary bone key source revocation, private bytes and independent replay\n";
}
void OrdinaryMixedMorphSource(MorphScene& f, SharedHistory& history) {
    Check(!history.Reset(),"reset mixed expression history");
    const auto frame = f.app->CurrentFrame();
    f.app->CurrentFrame() = 0;
    auto& model = *f.first.record;
    auto& key = model.morphKeys[1];
    auto& local = model.morphs[1].value;
    const auto oldKey = key;
    const auto oldLocal = local;
    key = {0,0,0,.25f,0,{11,22,33}};
    local = key.value;
    f.Refresh(true);
    f.ModelAt(1).morph_keyframe[1].value = .75f;
    f.Projected(1,1).value = -1.25f;
    f.Capture();
    auto source = std::make_shared<PoseSource>();
    std::weak_ptr<PoseSource> retired = source;
    std::unique_ptr<SharedHistory::NativeTransaction> tx;
    const auto prepare = [&] {
        Check(!PrepareProjectedPose(f,history,source,tx) && tx,"prepare mixed weights and keys");
    };
    for (unsigned fault = 0; fault < 5; ++fault) {
        prepare();
        if (fault == 0) source->writable = false;
        if (fault == 1) ++source->token;
        if (fault == 2) ++f.app->CurrentFrame();
        if (fault == 3) local = .5f;
        if (fault == 4) key.value = -.5f;
        Check(history.CommitNative(std::move(tx)) == MMS_E_STALE && !history.UndoCount() && !history.RedoCount() &&
              key.value == (fault == 4 ? -.5f : .25f) && local == (fault == 3 ? .5f : .25f),
              "a stale mixed candidate must leave both explicit and registered values alone");
        source->writable = true;
        if (fault == 1) --source->token;
        f.app->CurrentFrame() = 0;
        key.value = local = .25f;
    }
    prepare();
    failAfter = 0;
    const auto published = history.CommitNative(std::move(tx));
    failAfter = -1;
    Check(!published && history.UndoCount() == 1 && local == -1.25f && key.value == .75f &&
          key.reserved[2] == 33,"owned mixed command publishes without allocation or resampling");
    source.reset();
    Check(retired.expired() && !history.History(false) && key.value == .25f && local == .25f &&
          !history.History(true) && key.value == .75f && local == -1.25f && !history.History(false),
          "replay an explicit weight that started at the original evaluated value");
    auto proof = std::make_shared<PoseSource>();
    LegacyPoseProjection projection;
    Check(!projection.Decode(*f.view,*f.edits) && projection.batch.morphKeyCount == 1 &&
          projection.batch.modelCount == 1 && projection.batch.models[0].morphKeys,
          "own the nested expression key sample");
    projection.batch.source = proof->token;
    projection.models.at(1).morphs.at(0).after = .25f;
    Check(!PreparePoseBatch(*f.app,history,projection.batch,proof,tx) && tx &&
          !history.CommitNative(std::move(tx)) && local == .25f && key.value == .75f &&
          !history.History(false) && key.value == .25f && local == .25f,
          "an explicitly unchanged local target still owns the value during key resampling");
    Check(!history.Reset(),"release mixed key history");
    key = oldKey;
    local = oldLocal;
    f.app->CurrentFrame() = frame;
    std::cout << "PASS mixed morph source, five stale candidates, explicit local precedence and allocation-free publication\n";
}
void OrdinaryPoseKeySource(MorphScene& f, SharedHistory& history) {
    auto* keys = f.first.record->boneKeys;
    auto& pose = f.first.bones[1];
    const auto attach = [&](unsigned slot) {
        keys[1].next = slot;
        keys[slot].previous = 1;
        keys[slot].frame = 9;
        keys[slot].position[0] = 5;
        keys[slot].rotation[3] = 1;
    };
    const auto capture = [&](int frame, bool linked) {
        Check(history.Reset() == MMS_OK, "reset ordinary pose history");
        f.app->CurrentFrame() = frame;
        for (unsigned i = 0; i < 4; ++i) keys[i] = {};
        keys[0].rotation[3] = keys[1].rotation[3] = 1;
        keys[1].position[0] = 3;
        if (linked) attach(2);
        pose.trans[0] = 2;
        pose.trans[1] = 0;
        f.Refresh(true);
        f.ModelAt(1).bone_current_data[1].keyframe_position.x = 7;
        f.Capture();
    };
    auto proof = std::make_shared<PoseSource>();
    const auto reject = [&](MmsResult result, const char* message) {
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(PrepareProjectedPose(f,history,proof,transaction) == result && !transaction && pose.trans[0] == 2 &&
              !history.UndoCount() && !history.RedoCount(), message);
    };
    const auto prepare = [&] {
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(PrepareProjectedPose(f,history,proof,transaction) == MMS_OK && transaction,
              "prepare a pose edit against an existing key");
        return transaction;
    };

    capture(9, true);
    keys[2].position[0] = 11;
    reject(MMS_E_STALE, "a changed key in the same pool and slot invalidates the captured pose edit");
    Check(keys[2].position[0] == 11, "rejecting a stale pose preserves the intervening key edit");
    capture(9, true);
    keys[2] = {};
    attach(3);
    reject(MMS_E_STALE, "an identical key at the same frame in another slot is a different target");
    capture(9, false);
    reject(MMS_E_UNSUPPORTED, "an unregistered frame cannot receive an ordinary pose edit");
    attach(2);
    reject(MMS_E_STALE, "a key added after capture cannot become the pose edit target");
    for (bool replace : {false,true}) {
        capture(9,true);
        auto transaction = prepare();
        if (replace) ++proof->token;
        else proof->writable = false;
        Check(history.CommitNative(std::move(transaction)) == MMS_E_STALE && pose.trans[0] == 2 &&
              keys[2].position[0] == 5 && !history.UndoCount() && !history.RedoCount(),
              "a revoked or replaced source cannot publish its prepared pose");
        proof->writable = true;
    }
    for (bool physics : {false, true}) {
        capture(9, true);
        auto transaction = prepare();
        auto& value = physics ? keys[2].physicsDisabled : keys[2].interpolation[0];
        value = 1;
        Check(history.CommitNative(std::move(transaction)) == MMS_E_STALE && value == 1 &&
              pose.trans[0] == 2 && keys[2].position[0] == 5 && !history.UndoCount() && !history.RedoCount(),
              "recheck target interpolation and physics after preparing an ordinary pose edit");
    }
    {
        capture(9, true);
        auto transaction = prepare();
        const auto* token = f.first.record.get();
        const auto before = SceneObjectIdentity(token);
        PrepareObjectPresence(token, before.id, false)->Publish();
        PrepareObjectPresence(token, before.id, true)->Publish();
        const auto after = SceneObjectIdentity(token);
        Check(before.generation != after.generation && before.id.lo == after.id.lo && before.id.hi == after.id.hi,
              "restoring an object must renew its generation without changing its ID");
        Check(history.CommitNative(std::move(transaction)) == MMS_E_STALE &&
              pose.trans[0] == 2 && keys[2].position[0] == 5 && !history.UndoCount() && !history.RedoCount(),
              "an object restored between prepare and commit must invalidate the pose edit");
    }
    for (int frame : {0, 9}) {
        capture(frame, true);
        auto& key = keys[frame ? 2 : 1];
        const float before = key.position[0];
        key.allocated = 1;
        keys[0].position[0] = 13;
        auto transaction = prepare();
        Check(history.CommitNative(std::move(transaction)) == MMS_OK && history.UndoCount() == 1 &&
              pose.trans[0] == 7 && key.position[0] == 7 && key.allocated == 1 && keys[0].position[0] == 13,
              "the root and a linked key each accept independent selection and other-track edits");
        pose.trans[1] = 17;
        key.position[1] = 19;
        key.allocated = 0;
        for (bool redo : {false, true}) {
            Check(history.History(redo) == MMS_OK && pose.trans[0] == (redo ? 7 : 2) &&
                  key.position[0] == (redo ? 7 : before) && pose.trans[1] == 17 && key.position[1] == 19 &&
                  !key.allocated && keys[0].position[0] == 13, "pose replay changes only the authored axis");
        }
    }
    std::cout << "PASS ordinary pose key identity, stale publication and independent replay\n";
}
void MorphRejection() {
    {
        MorphScene f;
        f.EditMorphs();
        auto transaction = f.PrepareAll();
        const auto* token = f.first.record.get();
        const auto id = SceneObjectIdentity(token).id;
        PrepareObjectPresence(token, id, false)->Publish();
        PrepareObjectPresence(token, id, true)->Publish();
        Check(f.history.CommitNative(std::move(transaction)) == MMS_E_STALE &&
              f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f &&
              !f.history.UndoCount() && !f.history.RedoCount(),
              "restoring a model after preparation must invalidate its captured morph generation");
    }
    {
        MorphScene f;
        f.Projected(1,0).value = 1.f;
        auto transaction = f.PrepareAll();
        f.second.record->morphs = f.morphs[0] + 1;
        f.second.record->morphCount = 2;
        Check(f.history.CommitNative(std::move(transaction)) == MMS_E_STALE &&
              f.morphs[0][0].value == 0 && !f.history.UndoCount(),
              "an overlapping morph array acquired by another model invalidates the prepared edit");
        f.second.record->morphs = f.morphs[1];
        f.second.record->morphCount = 3;
    }
    for (int kind = 0; kind < 7; ++kind) {
        MorphScene f; f.EditAll(); f.EditMorphs();
        if (kind == 0) f.Projected(1, 0).type = 2;
        if (kind == 1) f.Projected(1, 0).value = std::numeric_limits<float>::infinity();
        if (kind == 2) f.Projected(1, 0).vertexEntries = reinterpret_cast<mdl::PmdVertexMorphEntry*>(uintptr_t(1));
        if (kind == 3) f.morphs[0][2].name[0] = 'Z';
        if (kind == 4) f.morphs[0][0].value = .7f;
        auto* originalPool = f.first.record->morphKeys;
        if (kind == 5) f.first.record->morphKeys = mdl::MorphKeyPoolCreate(4);
        if (kind == 6) f.first.record->morphs = f.morphs[1];
        std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) != MMS_OK && !change && f.Unchanged() && f.morphs[1][1].value == .25f,
            "invalid morph allowed partial bone/camera publication");
        if (kind == 5) { mdl::MorphKeyPoolDestroy(f.first.record->morphKeys); f.first.record->morphKeys = originalPool; }
        if (kind == 6) f.first.record->morphs = f.morphs[0];
    }
    {
        MorphScene f; f.EditMorphs(); auto transaction = f.PrepareAll();
        f.morphs[0][1].type = 8;
        Check(f.history.CommitNative(std::move(transaction)) != MMS_OK && f.morphs[0][0].value == 0 &&
              f.morphs[1][1].value == .25f && !f.history.UndoCount(), "morph metadata changed after prepare");
    }
    {
        MorphScene f; f.EditMorphs(); auto transaction = f.PrepareAll();
        Check(f.history.CommitNative(std::move(transaction)) == MMS_OK && !f.history.LastPublicationRequiresPhysicsReset(), "weight-only edit forced physics reset");
        auto* pool = f.first.record->morphKeys; f.first.record->morphKeys = mdl::MorphKeyPoolCreate(4);
        Check(f.history.History(false) != MMS_OK && f.history.UndoCount() == 1 && f.morphs[0][0].value == 1.5f,
            "replay accepted a replaced morph key identity");
        mdl::MorphKeyPoolDestroy(f.first.record->morphKeys); f.first.record->morphKeys = pool;
        Check(f.history.History(false) == MMS_OK, "rejected morph replay damaged history");
    }
    {
        MorphScene f; f.EditMorphs(); std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) == MMS_OK && change, "morph budget plan");
        Check(f.history.Configure(SharedHistory::RecordingMode::AllOperations, 20, 1) == MMS_OK, "morph budget configure");
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(f.history.PrepareNative("morph budget", change, transaction) != MMS_OK && !transaction &&
              !f.history.UndoCount() && f.morphs[0][0].value == 0, "morph budget rejection wrote native values");
    }
    {
        MorphScene f;
        f.binding.reset();
        f.app->CameraMode() = 0;
        f.app->MainWindow() = CreateWindowExA(0, "STATIC", "ordinary morph history test", WS_OVERLAPPED,
            0, 0, 360, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(f.app->MainWindow() != nullptr, "ordinary morph test window created");
        struct WindowGuard {
            MMDApp& app;
            ~WindowGuard() { if (app.MainWindow()) { DestroyWindow(app.MainWindow()); app.MainWindow() = nullptr; } }
        } windowGuard{*f.app};
        struct Runtime { ~Runtime() { plugins::Shutdown(); } } runtime;
        Check(NativeHistory(f.app.get()) == nullptr, "ordinary morph starts without leaked runtime");
        plugins::Initialize(f.app.get());
        auto* history = NativeHistory(f.app.get());
        Check(history != nullptr && BoundNativePoseHistory(f.app.get()) == nullptr,
            "ordinary morph edit runs with unbound NativeHistory");
        f.Refresh(true);
        f.EditMorphs(); f.Capture();
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        auto source = std::make_shared<PoseSource>();
        std::weak_ptr<PoseSource> retired = source;
        Check(PrepareProjectedPose(f,*history,source,transaction) == MMS_OK && transaction,
            "ordinary legacy morph edit plans in common history");
        Check(history->CommitNative(std::move(transaction)) == MMS_OK &&
              f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
            "ordinary legacy morph edit commits weight deltas");
        source.reset();
        Check(retired.expired(), "published history must release the command source");
        Check(history->History(false) == MMS_OK && f.morphs[0][0].value == 0.f && f.morphs[1][1].value == .25f,
            "ordinary legacy morph undo restores weights");
        Check(history->History(true) == MMS_OK && f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
            "ordinary legacy morph redo reapplies weights");
        OrdinaryEditFlagStorage(f, *history);
        OrdinaryEditFlagSource(f, *history);
        OrdinaryBoneKeySource(f, *history);
        OrdinaryMixedMorphSource(f, *history);
        OrdinaryPoseKeySource(f, *history);
    }
    unsigned failures = 0;
    for (int budget = 0; budget < 180; ++budget) {
        MorphScene f; f.EditAll(); f.EditMorphs(); f.Capture();
        std::shared_ptr<HistoryChange> change; std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        failAfter = budget;
        auto result = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (result == MMS_OK) result = f.history.PrepareNative("morph", change, transaction);
        failAfter = -1;
        Check(f.Unchanged() && f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f, "allocation failure partially wrote scene");
        if (result != MMS_OK) { ++failures; continue; }
        Check(failures > 5 && transaction && f.history.CommitNative(std::move(transaction)) == MMS_OK, "allocation sweep did not recover");
        return;
    }
    throw std::runtime_error("morph preparation allocation sweep did not reach success");
}
