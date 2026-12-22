// Commands and observations cross the probe DLL. Native records are only
// used by this fixture to independently verify what the plugin saw or changed.
struct LocalPoseSample {
    MmsLocalPoseViewV1 view{};
    std::vector<MmsLocalBonePoseV1> rows;
    std::vector<MmsId> ids;
};

void CheckLocalPoseAccess(const Probe& probe,CurveAccess access,const MmsTimelineSelectionV1& selection){
    MmsLocalPoseViewV1 view{H<MmsLocalPoseViewV1>(),{{1,2},3}};
    const auto saved=view;
    const auto rc=probe.localBones(&view,nullptr,0,0,nullptr);
    Require(rc==(access==CurveAccess::Settings?MMS_E_UNSUPPORTED:MMS_E_STALE)&&
            !std::memcmp(&view,&saved,sizeof(view)),"pose discovery checks independent read access before object lookup");
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),view.object};
    const auto original=keys;
    Require(probe.boneKeys(&keys,nullptr,0)==rc&&!std::memcmp(&keys,&original,sizeof(keys)),
            "registered keys follow the same read permission and reject an unknown model");
    MmsMorphKeySetV1 morphKeys{H<MmsMorphKeySetV1>(),view.object};
    CheckMorphReadFailure(probe,morphKeys,1,rc);
    MmsPoseTrackViewV1 tracks{H<MmsPoseTrackViewV1>(),view.object};
    const auto untouched=tracks;
    MmsPoseTrackStateV1 row{123,231,{}};
    Require(probe.trackStates(&tracks,&row,1)==rc&&!std::memcmp(&tracks,&untouched,sizeof(tracks))&&
            row.cursor==123&&row.active==231,"track access checks permissions before lookup");
    std::puts("Timeline DLL track permission PASS");
    const MmsMorphKeyDeltaV1 morphDelta{};
    const MmsMorphKeyModelEditV1 morphModel{morphKeys,1,0,&morphDelta};
    const MmsMorphKeyBatchV1 morphBatch{H<MmsMorphKeyBatchV1>(),0,1,0,&morphModel};
    const auto morphCalls=probe.State().invokes;
    Require(probe.morphKeyBatch(&morphBatch,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
            probe.State().invokes==morphCalls+unsigned(access!=CurveAccess::Settings),
            "expression key commands need pose.keys.edit and ui.command");
    // Use a channel that the restricted profile may otherwise submit. The
    // nested keys require independent authorization before model discovery.
    const MmsMorphWeightEditV1 mixedWeight{0,0,1};
    const MmsBoneEditFlagV1 mixedFlag{0,1};
    MmsPoseModelEditV1 mixed{};
    mixed.morphPoolGeneration=7;
    mixed.morphKeys=&morphModel;
    if(access==CurveAccess::NoInput){
        mixed.bonePoolGeneration=9;
        mixed.flags=&mixedFlag;
        mixed.flagEditCount=1;
    }else{
        mixed.morphs=&mixedWeight;
        mixed.morphEditCount=1;
    }
    MmsPoseBatchV1 mixedRequest{H<MmsPoseBatchV1>(),selection.projectEpoch,selection.sceneRevision,0,0,1,&mixed};
    mixedRequest.morphKeyCount=1;
    const auto mixedCalls=probe.State().invokes;
    Require(probe.poseBatch(&mixedRequest,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
            probe.State().invokes==mixedCalls+unsigned(access!=CurveAccess::Settings),
            "the pose command cannot grant expression key permission through another channel");
    std::puts("Timeline DLL mixed morph permission PASS");
    MmsLocalMorphViewV1 morphs{H<MmsLocalMorphViewV1>(),view.object};
    const auto originalMorphs=morphs;
    Require(probe.localMorphs(&morphs,nullptr,0)==rc&&!std::memcmp(&morphs,&originalMorphs,sizeof(morphs)),
            "local morphs follow the same read permission and reject an unknown model");
    if(access!=CurveAccess::Settings){
        MmsLocalBoneEditV1 row{};
        const auto calls=probe.State().invokes;
        Require(probe.localPoseApply(&view,&row,1,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+1,"a direct pose command needs both pose.edit and ui.command");
        const MmsMorphWeightEditV1 weight{0,0,1};
        // The empty object is a control. An authorized channel reaches argument
        // validation even in the camera-only permission fixture.
        MmsPoseModelEditV1 model{{},0,7,0,0,1,0,nullptr,&weight};
        const MmsPoseBatchV1 request{H<MmsPoseBatchV1>(),selection.projectEpoch,selection.sceneRevision,0,0,1,&model};
        const auto permission=[&](bool authorized,const char* reason){
            const auto before=probe.State().invokes;
            Require(probe.poseBatch(&request,DraftPlan::Submit)==(authorized?MMS_E_ARGUMENT:MMS_E_UNSUPPORTED)&&
                    probe.State().invokes==before+1,reason);
        };
        permission(access==CurveAccess::Handles,"a weight command requires pose.batch.edit and ui.command");
        const MmsBoneEditFlagV1 flag{0,1};
        model.bonePoolGeneration=9;
        model.flags=&flag;
        model.flagEditCount=1;
        permission(false,"a mixed command needs both pose capabilities and ui.command");
        model.morphs=nullptr;
        model.morphEditCount=0;
        model.morphPoolGeneration=0;
        permission(access==CurveAccess::NoInput,"a flag command requires pose.flags.edit and ui.command");
        const MmsBoneKeyDeltaV1 delta{};
        const MmsBoneKeyModelEditV1 change{keys,1,0,&delta};
        const MmsBoneKeyBatchV1 keyBatch{H<MmsBoneKeyBatchV1>(),0,1,0,&change};
        const auto prior=probe.State().invokes;
        Require(probe.boneKeyBatch(&keyBatch,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==prior+1,"a key command requires pose.keys.edit and ui.command");
    }
    std::puts("Timeline DLL local pose permission PASS");
    std::puts("Timeline DLL registered morph permission PASS");
    std::puts("Timeline DLL morph key permission PASS");
}

LocalPoseSample CheckLocalPoseRead(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& source){
    LocalPoseSample sample{};
    auto& view=sample.view;
    view.h=H<MmsLocalPoseViewV1>();
    view.object=source.object;
    view.modelSlot=UINT32_MAX;
    const auto* raw=app.ModelSlot(source.modelSlot);
    const auto* model=mdl::Mdl(raw);
    const auto status=probe.localBones(&view,nullptr,0,0,nullptr);
    if(status)std::printf("Local pose metadata rc=%d\n",status);
    Require(!status&&model&&view.modelSlot==source.modelSlot&&view.boneCount==model->boneCount&&
            !std::memcmp(&source.object,&view.object,sizeof(view.object))&&view.projectEpoch==source.projectEpoch&&
            view.frame==app.CurrentFrame()&&view.sceneRevision==app.SceneRevision()&&
            view.physicsMode==app.PlaybackPhysicsMode()&&!view.reserved&&
            view.flags==(model->boneCount&&model->bonePhysicsState?MMS_POSE_HAS_EDITS:0u),
            "local pose metadata resolves this exact model and authoring frame");
    MmsLocalPoseViewV1 context{H<MmsLocalPoseViewV1>()};
    context.modelSlot=UINT32_MAX;
    Require(!probe.localBones(&context,nullptr,0,0,nullptr)&&context.modelSlot==UINT32_MAX&&
            !context.object.id.lo&&!context.object.id.hi&&!context.object.generation&&
            context.frame==view.frame&&context.physicsMode==view.physicsMode&&
            context.projectEpoch==view.projectEpoch&&context.sceneRevision==view.sceneRevision&&
            !context.flags&&!context.boneCount&&!context.reserved,
            "context-only reads return the same frame and physics mode without choosing a model");
    CheckTrackRead(app,probe,source);
    if(!view.boneCount)return sample;
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),source.object};
    keys.modelSlot=UINT32_MAX;
    Require(!probe.boneKeys(&keys,nullptr,0)&&keys.modelSlot==view.modelSlot&&
            !std::memcmp(&keys.object,&view.object,sizeof(view.object))&&keys.frame==view.frame&&
            keys.projectEpoch==view.projectEpoch&&keys.sceneRevision==view.sceneRevision&&
            keys.poolGeneration&&keys.poolGeneration==mdl::BoneKeyPoolIdentity(model->boneKeys)&&
            keys.boneCount==view.boneCount&&keys.capacity==mdl::BoneKeyCapacity(*model)&&
            keys.keyCount>=keys.boneCount&&keys.slotCount>=keys.keyCount&&keys.slotCount<=keys.capacity,
            "registered keys resolve the same model and sample as the pose even for inactive slots");
    sample.rows.resize(view.boneCount);
    sample.ids.resize(view.boneCount);
    auto full=view;
    Require(!probe.localBones(&full,sample.rows.data(),view.boneCount,0,sample.ids.data())&&
            !std::memcmp(&full,&view,sizeof(view)),"one DLL call returns a coherent local pose and bone identities");
    for(uint32_t i=0;i<view.boneCount;++i){
        const auto& row=sample.rows[i];
        const auto& native=model->boneTable[i];
        uint32_t resolved=UINT32_MAX;
        Require(plugins::FindSceneElementIndex(raw,MMS_CHANNEL_BONES,sample.ids[i],resolved)&&resolved==i,
                "the live scene resolves the returned stable bone identity");
        const auto edited=model->bonePhysicsState?model->bonePhysicsState[i]:0;
        const bool backup=view.physicsMode==3&&native.hasRigidBody&&!edited;
        Require(!std::memcmp(row.translation,native.trans,sizeof(row.translation))&&
                !std::memcmp(row.rotation,native.rotQuat,sizeof(row.rotation))&&
                !std::memcmp(row.backupTranslation,native.ikBackup,sizeof(row.backupTranslation))&&
                !std::memcmp(row.backupRotation,native.ikBackup+3,sizeof(row.backupRotation))&&
                row.flags==(backup?MMS_POSE_READOUT_PHYSICS:0u)&&row.edited==edited&&
                row.physicsDisabled==native.physicsDisabled&&row.hasRigidBody==native.hasRigidBody&&!row.reserved,
                "the local pose, raw backup and readout source match the native editor");
    }
    const auto last=view.boneCount-1;
    MmsLocalBonePoseV1 tail{};
    Require(!probe.localBones(&full,&tail,1,last,nullptr)&&!std::memcmp(&full,&view,sizeof(view))&&
            !std::memcmp(&tail,&sample.rows[last],sizeof(tail)),"a range can omit bone IDs and include the last bone");
    return sample;
}

void CheckRetiredPose(const Probe& probe,const LocalPoseSample& prior){
    auto header=prior.view;
    auto id=prior.ids.at(1);
    auto pose=prior.rows.at(1);
    Require(probe.localBones(&header,&pose,1,1,&id)==MMS_E_STALE&&
            !std::memcmp(&header,&prior.view,sizeof(header))&&!std::memcmp(&id,&prior.ids[1],sizeof(id))&&
            !std::memcmp(&pose,&prior.rows[1],sizeof(pose)),"project replacement retires the pose header, rows and IDs together");
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),prior.view.object};
    keys.modelSlot=prior.view.modelSlot;
    const auto original=keys;
    Require(probe.boneKeys(&keys,nullptr,0)==MMS_E_STALE&&!std::memcmp(&keys,&original,sizeof(keys)),
            "project replacement also retires access to the old registered keys");
    MmsLocalMorphViewV1 morphs{H<MmsLocalMorphViewV1>(),prior.view.object};
    morphs.modelSlot=prior.view.modelSlot;
    const auto oldMorphs=morphs;
    Require(probe.localMorphs(&morphs,nullptr,0)==MMS_E_STALE&&!std::memcmp(&morphs,&oldMorphs,sizeof(morphs)),
            "project replacement retires the model used for local morph reads");
}

void CheckRegisteredBoneKeys(mdl::ModelRecord& model,const Probe& probe,const MmsLocalPoseViewV1& pose){
    stage="registered-bone-keys";
    // The four-bone fixture is idle. Restore the real pool before any editor operation.
    struct RestorePool {
        mdl::ModelRecord& model;
        mdl::BoneKey* original;
        ~RestorePool(){
            if(model.boneKeys!=original)mdl::BoneKeyPoolDestroy(model.boneKeys);
            model.boneKeys=original;
        }
    } restore{model,model.boneKeys};
    constexpr uint32_t capacity=11;
    auto* pool=model.boneKeys=mdl::BoneKeyPoolCreate(capacity);
    pool[0].next=7;
    pool[7].frame=8;pool[7].next=5;
    pool[5].frame=19;pool[5].previous=7;
    pool[4].frame=123; // Unreachable data in a hole must not be copied.
    pool[7].position[1]=-7.125f;pool[7].rotation[3]=-.75f;
    pool[7].allocated=0xb4;pool[7].physicsDisabled=0x62;pool[7].reserved[1]=0xff;
    for(unsigned i=0;i<16;++i)pool[7].interpolation[i]=uint8_t(241-i*13);

    MmsBoneKeySetV1 header{H<MmsBoneKeySetV1>(),pose.object};
    header.modelSlot=UINT32_MAX;
    Require(!probe.boneKeys(&header,nullptr,0)&&header.modelSlot==pose.modelSlot&&header.frame==pose.frame&&
            header.sceneRevision==pose.sceneRevision&&header.projectEpoch==pose.projectEpoch&&
            header.poolGeneration==mdl::BoneKeyPoolIdentity(pool)&&header.boneCount==4&&
            header.keyCount==6&&header.slotCount==8&&header.capacity==capacity,
            "sparse key count, slot extent and pool capacity are distinct");
    std::array<MmsRegisteredBoneKeyV1,7> rows;
    std::memset(rows.data(),0xa5,sizeof(rows));
    const auto sentinel=rows.back();
    auto sample=header;
    Require(!probe.boneKeys(&sample,rows.data(),7)&&!std::memcmp(&sample,&header,sizeof(header))&&
            !std::memcmp(&rows.back(),&sentinel,sizeof(sentinel)),"copy only reachable rows and preserve the tail");
    constexpr uint32_t slots[]={0,7,5,1,2,3};
    for(unsigned i=0;i<header.keyCount;++i){
        const auto& row=rows[i];
        const auto& key=pool[slots[i]];
        Require(row.boneIndex==(i<3?0:i-2)&&row.slot==slots[i]&&row.frame==key.frame&&
                row.previous==key.previous&&row.next==key.next&&row.selected==key.allocated&&
                row.physicsDisabled==key.physicsDisabled&&!row.reserved[0]&&!row.reserved[1]&&
                !std::memcmp(row.translation,key.position,sizeof(key.position))&&
                !std::memcmp(row.rotation,key.rotation,sizeof(key.rotation))&&
                !std::memcmp(row.interpolation,key.interpolation,sizeof(key.interpolation)),
                "key chains preserve slot zero, frame order, raw channels and selection bytes");
    }
    const auto reject=[&](MmsBoneKeySetV1 view,uint32_t size,MmsResult expected){
        view.keyCount=0xfeed;
        const auto untouched=view;
        const auto before=rows;
        Require(probe.boneKeys(&view,rows.data(),size)==expected&&!std::memcmp(&view,&untouched,sizeof(view))&&
                !std::memcmp(rows.data(),before.data(),sizeof(rows)),"reject without publishing metadata or partial keys");
    };
    reject(header,5,MMS_E_MEMORY);
    reject(header,0,MMS_E_ARGUMENT);
    auto bad=header;
    bad.h.size-=4;
    reject(bad,6,MMS_E_ARGUMENT);
    bad=header;
    bad.modelSlot=pose.modelSlot?0:1;
    reject(bad,6,MMS_E_STALE);
    Require(probe.boneKeys(&sample,nullptr,6)==MMS_E_ARGUMENT&&
            probe.boneKeys(&sample,reinterpret_cast<MmsRegisteredBoneKeyV1*>(&sample),1)==MMS_E_ARGUMENT&&
            !std::memcmp(&sample,&header,sizeof(header)),"reject missing and overlapping key storage");
    for(uint32_t next:{1u,7u,capacity}){
        pool[3].next=next;
        reject(header,6,MMS_E_CONFLICT);
    }
    pool[3].next=0;
    pool[5].frame=8;
    reject(header,6,MMS_E_CONFLICT);
    pool[5].frame=19;
    const auto saved=rows;
    pool[7].position[1]=11.5f;
    pool[3].next=10;
    pool[10].previous=3;pool[10].frame=1;
    reject(header,header.keyCount,MMS_E_MEMORY);
    auto updated=rows;
    Require(!probe.boneKeys(&sample,updated.data(),7)&&sample.keyCount==7&&sample.slotCount==11&&
            updated[1].translation[1]==11.5f&&updated[6].slot==10&&updated[6].boneIndex==3&&
            !std::memcmp(rows.data(),saved.data(),sizeof(rows)),"a new read samples fresh links and leaves old copies intact");
    updated[1].translation[1]=33;
    Require(pool[7].position[1]==11.5f,"editing a returned row cannot mutate stored keys");
    {
        std::unique_ptr<mdl::BoneKeyPoolGrowth> growth;
        Require(mdl::BoneKeyPoolGrowth::Prepare(model,capacity+1,growth)&&growth->Publish()&&
                !probe.boneKeys(&sample,updated.data(),7)&&sample.poolGeneration==header.poolGeneration&&
                sample.capacity>capacity&&updated[1].translation[1]==11.5f&&growth->Rollback(),
                "growth preserves the identity and payload of registered keys");
    }
    constexpr unsigned calls=4096;
    const auto begin=std::chrono::steady_clock::now();
    for(unsigned i=0;i<calls;++i)
        if(probe.boneKeys(&sample,updated.data(),7))Require(false,"repeated registered key reads");
    const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    Require(sample.capacity==capacity&&sample.keyCount==7&&updated[6].slot==10,"read after pool growth rollback");
    std::printf("Timeline DLL registered bone keys: %u calls %.1f ns/call\n",calls,ns/calls);
    mdl::BoneKey borrowed[4]{};
    model.boneKeys=borrowed;
    const auto rc=probe.boneKeys(&sample,nullptr,0);
    model.boneKeys=pool;
    Require(rc==MMS_E_NOT_READY,"an unregistered borrowed pool cannot publish keys");
    std::puts("Timeline DLL registered bone keys PASS");
}

void CheckKeyedPoseBatch(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                         plugins::SharedHistory& history,const fs::path& batchFile){
    stage="keyed-pose-batch";
    const auto sample=CheckLocalPoseRead(app,probe,owner);
    const auto& view=sample.view;
    const auto* model=mdl::Mdl(app.ModelSlot(view.modelSlot));
    Require(!app.CameraMode()&&!view.frame&&model&&model->morphCount>=3&&model->morphKeys&&
            model->boneSelection&&model->bonePhysicsState&&model->selectedBone==1&&sample.rows.size()==4,
            "mixed pose commands use the ordinary frame-zero model in the PMM fixture");
    MmsLocalMorphViewV1 weights{H<MmsLocalMorphViewV1>(),view.object};
    weights.modelSlot=UINT32_MAX;
    Require(!probe.localMorphs(&weights,nullptr,0)&&weights.modelSlot==view.modelSlot&&
            weights.projectEpoch==view.projectEpoch&&weights.sceneRevision==view.sceneRevision&&
            weights.frame==view.frame&&weights.morphCount==model->morphCount&&!weights.reserved&&
            weights.poolGeneration&&weights.poolGeneration==mdl::MorphKeyPoolIdentity(model->morphKeys),
            "resolve current weights by object generation, separately from registered morph keys");
    std::vector<float> values(weights.morphCount+1,19.25f);
    const auto invalidRead=[&](MmsLocalMorphViewV1 header,uint32_t capacity,MmsResult expected){
        const auto saved=header;
        const auto before=values;
        Require(probe.localMorphs(&header,values.data(),capacity)==expected&&
                !std::memcmp(&header,&saved,sizeof(saved))&&values==before,
                "local morph rejection publishes neither the header nor a prefix of weights");
    };
    invalidRead(weights,weights.morphCount-1,MMS_E_MEMORY);
    auto badHeader=weights;
    badHeader.reserved=1;
    invalidRead(badHeader,weights.morphCount,MMS_E_ARGUMENT);
    badHeader=weights;
    ++badHeader.object.generation;
    invalidRead(badHeader,weights.morphCount,MMS_E_STALE);
    auto readWeights=weights;
    Require(probe.localMorphs(&readWeights,reinterpret_cast<float*>(&readWeights),1)==MMS_E_ARGUMENT&&
            !probe.localMorphs(&readWeights,values.data(),weights.morphCount)&&
            !std::memcmp(&readWeights,&weights,sizeof(weights))&&values.back()==19.25f,
            "read a full model into caller storage and reject overlapping output");
    const auto initial=values;
    const std::vector<mdl::MorphKey> roots(model->morphKeys,model->morphKeys+weights.morphCount);
    const auto registeredMorphs=ReadRegisteredMorphs(probe,view.object);
    auto mixedRoots=roots;
    auto mixedKeys=registeredMorphs.rows;
    const std::vector<unsigned char> selection(model->boneSelection,model->boneSelection+view.boneCount);
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),view.object};
    keys.modelSlot=view.modelSlot;
    Require(!probe.boneKeys(&keys,nullptr,0)&&keys.keyCount&&keys.poolGeneration,"resolve the real key pool");
    std::vector<MmsRegisteredBoneKeyV1> rows(keys.keyCount);
    Require(!probe.boneKeys(&keys,rows.data(),keys.keyCount),"copy all reachable keys before the command");
    const auto found=std::find_if(rows.begin(),rows.end(),[](const auto& key){return key.boneIndex==1&&!key.frame;});
    Require(found!=rows.end()&&found->selected&&found->next,"use the selected root with an existing successor");
    const auto index=std::size_t(found-rows.begin());
    const auto beforeKeys=rows;
    const auto& local=sample.rows[1];
    MmsKeyedBoneEditV1 bone{*found,MMS_POSE_TRANSLATION_X|MMS_POSE_ROTATION};
    std::copy_n(local.translation,3,bone.beforeTranslation);
    std::copy_n(local.rotation,4,bone.beforeRotation);
    std::copy_n(local.translation,3,bone.translation);
    bone.translation[0]=3.625f;
    const float rotation[]{.125f,-.25f,.5f,-1.25f};
    std::copy_n(rotation,4,bone.rotation);
    auto afterKeys=rows;
    afterKeys[index].translation[0]=bone.translation[0];
    std::copy_n(rotation,4,afterKeys[index].rotation);
    MmsMorphWeightEditV1 morphs[]{{1,initial[1],-.375f},{2,initial[2],1.625f}};
    MmsPoseModelEditV1 edit{view.object,keys.poolGeneration,weights.poolGeneration,view.modelSlot,1,2,0,&bone,morphs};
    MmsPoseBatchV1 batch{H<MmsPoseBatchV1>(),view.projectEpoch,view.sceneRevision,0,view.frame,1,&edit};
    const auto verify=[&](bool applied){
        const auto current=CheckLocalPoseRead(app,probe,owner);
        const auto& expected=applied?afterKeys:beforeKeys;
        Require(current.view.frame==view.frame&&model->selectedBone==1&&
                !std::memcmp(model->boneSelection,selection.data(),selection.size())&&
                !probe.boneKeys(&keys,rows.data(),uint32_t(rows.size()))&&keys.keyCount==expected.size()&&
                !std::memcmp(rows.data(),expected.data(),rows.size()*sizeof(rows.front())),
                "preserve key selection, all links, curve bytes, physics and unrelated tracks");
        for(uint32_t i=0;i<view.boneCount;++i){
            const auto& row=current.rows[i];
            const bool changed=applied&&i==1;
            const bool marked=applied&&edit.flagEditCount&&(i==1||i==2);
            Require(!std::memcmp(row.translation,changed?bone.translation:sample.rows[i].translation,sizeof(row.translation))&&
                    !std::memcmp(row.rotation,changed?rotation:sample.rows[i].rotation,sizeof(row.rotation))&&
                    row.edited==(marked?1:sample.rows[i].edited),
                    "the keyed pose changes only explicitly requested edit flags");
        }
        const bool mixed=applied&&edit.morphKeys;
        const auto& targetRoots=mixed?mixedRoots:roots;
        const auto& targetKeys=mixed?mixedKeys:registeredMorphs.rows;
        Require(!probe.localMorphs(&readWeights,values.data(),weights.morphCount)&&values.back()==19.25f&&
                readWeights.sceneRevision==current.view.sceneRevision&&keys.sceneRevision==readWeights.sceneRevision&&
                !std::memcmp(targetRoots.data(),model->morphKeys,roots.size()*sizeof(roots.front())),
                "all participating channels share a revision and only requested roots change");
        const auto now=ReadRegisteredMorphs(probe,current.view.object);
        Require(now.header.sceneRevision==readWeights.sceneRevision&&
                now.header.poolGeneration==readWeights.poolGeneration&&now.rows.size()==targetKeys.size()&&
                !std::memcmp(now.rows.data(),targetKeys.data(),now.rows.size()*sizeof(now.rows.front())),
                "recover every registered expression row exactly through mixed commands and replay");
        for(uint32_t i=0;i<weights.morphCount;++i){
            const float wanted=applied&&(i==1||i==2)?morphs[i-1].after:initial[i];
            Require(values[i]==wanted&&model->morphs[i].value==wanted,"preserve exact unclamped morph weights");
        }
    };
    const auto submit=[&](MmsResult expected){
        const auto calls=probe.State().invokes;
        const auto result=probe.poseBatch(&batch,DraftPlan::Submit);
        if(result!=expected)std::printf("Keyed pose batch rc=%d expected=%d\n",result,expected);
        Require(result==expected&&probe.State().invokes==calls+1,"one DLL command owns the complete batch");
    };
    const auto depth=history.UndoCount();
    const auto unchanged=[&](MmsResult expected){
        const auto revision=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        const auto redo=history.RedoCount();
        submit(expected);
        verify(false);
        Require(history.UndoCount()==depth&&history.RedoCount()==redo&&app.SceneRevision()==revision&&
                app.state.sceneModified==dirty,"a rejected or unchanged batch preserves scene, history and redo");
    };
    verify(false);
    Require(probe.poseBatch(&batch,DraftPlan::Off)==MMS_E_BUSY,"a pose batch needs the direct command owner");
    batch.source=1;unchanged(MMS_E_UNSUPPORTED);batch.source=0;
    ++batch.projectEpoch;unchanged(MMS_E_STALE);--batch.projectEpoch;
    ++batch.sceneRevision;unchanged(MMS_E_STALE);--batch.sceneRevision;
    ++batch.frame;unchanged(MMS_E_STALE);--batch.frame;
    ++edit.bonePoolGeneration;unchanged(MMS_E_STALE);--edit.bonePoolGeneration;
    ++edit.morphPoolGeneration;unchanged(MMS_E_STALE);--edit.morphPoolGeneration;
    bone.key.interpolation[0]^=1;unchanged(MMS_E_STALE);bone.key.interpolation[0]^=1;
    morphs[1].before+=1.f;unchanged(MMS_E_STALE);morphs[1].before=initial[2];
    morphs[1].index=1;unchanged(MMS_E_ARGUMENT);morphs[1].index=2;
    morphs[1].after=std::numeric_limits<float>::infinity();unchanged(MMS_E_ARGUMENT);morphs[1].after=1.625f;
    submit(MMS_OK);
    verify(true);
    Require(history.UndoCount()==depth+1&&!history.RedoCount(),"one step for local pose, key and both weights");
    Require(SaveSceneCopy(&app,batchFile.c_str()),"save pose batch before traversing the shared history");
    verify(true);
    const auto replay=[&](bool redo){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(redo?401:400,BN_CLICKED),0);
        Settle(app);
        Require(history.UndoCount()==depth+unsigned(redo)&&history.RedoCount()==unsigned(!redo),
                "the ordinary undo and redo commands traverse exactly one mixed entry");
        verify(redo);
    };
    replay(false);
    batch.sceneRevision=app.SceneRevision();
    const auto authored=bone;
    std::copy_n(bone.beforeTranslation,3,bone.translation);
    std::copy_n(bone.beforeRotation,4,bone.rotation);
    for(auto& row:morphs)row.after=row.before;
    unchanged(MMS_OK);
    bone=authored;
    morphs[0].after=-.375f;
    morphs[1].after=1.625f;
    replay(true);
    replay(false);
    std::puts("Timeline DLL keyed pose batch PASS: source, mixed atomicity, raw rotation, weights, undo and redo");

    // One flag shares the keyed bone. The other belongs to an untouched
    // track. Invalid flags must also reject the valid key and weights.
    stage="mixed-pose-flags";
    const auto base=CheckLocalPoseRead(app,probe,owner);
    Require(!base.rows[1].edited&&!base.rows[2].edited,"start with two unmarked bones");
    MmsBoneEditFlagV1 flags[]{{1,1,{},base.rows[1]},{2,1,{},base.rows[2]}};
    batch.sceneRevision=base.view.sceneRevision;
    batch.physicsMode=base.view.physicsMode;
    edit.flags=flags;
    edit.flagEditCount=2;
    batch.physicsMode^=1;unchanged(MMS_E_STALE);batch.physicsMode=base.view.physicsMode;
    flags[1].before.edited=1;unchanged(MMS_E_STALE);flags[1].before=base.rows[2];
    flags[1].before.backupRotation[1]+=1.f;unchanged(MMS_E_STALE);flags[1].before=base.rows[2];
    flags[1].after=2;unchanged(MMS_E_ARGUMENT);flags[1].after=1;
    flags[1].reserved[2]=1;unchanged(MMS_E_ARGUMENT);flags[1].reserved[2]=0;
    flags[1].index=view.boneCount;unchanged(MMS_E_ARGUMENT);flags[1].index=2;
    std::swap(flags[0],flags[1]);unchanged(MMS_E_ARGUMENT);std::swap(flags[0],flags[1]);
    edit.flags=nullptr;unchanged(MMS_E_ARGUMENT);edit.flags=flags;
    submit(MMS_OK);
    verify(true);
    Require(history.UndoCount()==depth+1&&!history.RedoCount(),"one step owns key, pose, flags and weights");
    replay(false);
    replay(true);
    replay(false);

    stage="mixed-pose-morph-keys";
    const auto chain=ReadRegisteredMorphs(probe,view.object);
    Require(chain.rows.size()==9&&chain.rows[4].slot==1&&chain.rows[4].morphIndex==1&&
            !chain.rows[4].frame&&chain.rows[4].weight==initial[1]&&chain.rows[2].slot==7&&
            chain.rows[2].morphIndex==0&&chain.rows[2].frame==12,
            "edit an evaluated root and a future key independently of two current weights");
    mixedKeys[4].weight=.75f;
    mixedRoots[1].value=mixedKeys[4].weight;
    mixedKeys[2].weight=.375f;
    mixedKeys[2].selected^=1;
    MmsMorphKeyDeltaV1 deltas[]{{chain.rows[4],mixedKeys[4]},{chain.rows[2],mixedKeys[2]}};
    MmsMorphKeyModelEditV1 nested{chain.header,2,0,deltas};
    edit.morphKeys=&nested;
    batch.sceneRevision=chain.header.sceneRevision;
    batch.morphKeyCount=2;
    Require(history.RedoCount()==1,"negative mixed checks start with an actual redo");
    --batch.h.size;unchanged(MMS_E_ARGUMENT);++batch.h.size;
    batch.morphKeyCount=UINT64_MAX;unchanged(MMS_E_MEMORY);batch.morphKeyCount=2;
    --batch.morphKeyCount;unchanged(MMS_E_ARGUMENT);++batch.morphKeyCount;
    edit.morphKeys=nullptr;unchanged(MMS_E_ARGUMENT);edit.morphKeys=&nested;
    nested.changes=nullptr;unchanged(MMS_E_ARGUMENT);nested.changes=deltas;
    nested.reserved=1;unchanged(MMS_E_ARGUMENT);nested.reserved=0;
    --nested.expected.h.size;unchanged(MMS_E_ARGUMENT);nested.expected=chain.header;
    ++nested.expected.frame;unchanged(MMS_E_STALE);nested.expected=chain.header;
    --nested.expected.slotCount;unchanged(MMS_E_STALE);nested.expected=chain.header;
    ++nested.expected.poolGeneration;unchanged(MMS_E_STALE);nested.expected=chain.header;
    ++nested.expected.sceneRevision;unchanged(MMS_E_STALE);nested.expected=chain.header;
    ++nested.expected.projectEpoch;unchanged(MMS_E_STALE);nested.expected=chain.header;
    deltas[1].before.selected^=1;unchanged(MMS_E_STALE);deltas[1].before=chain.rows[2];
    deltas[1].after.previous=0;unchanged(MMS_E_ARGUMENT);deltas[1].after=mixedKeys[2];
    std::swap(deltas[0],deltas[1]);unchanged(MMS_E_ARGUMENT);std::swap(deltas[0],deltas[1]);
    morphs[1].before+=1;unchanged(MMS_E_STALE);morphs[1].before=initial[2];
    flags[1].after=2;unchanged(MMS_E_ARGUMENT);flags[1].after=1;
    submit(MMS_OK);
    verify(true);
    Require(history.UndoCount()==depth+1&&!history.RedoCount()&&app.SceneRevision()!=batch.sceneRevision,
            "bone pose, flags, current weights and registered expressions share one publication");
    replay(false);
    // Even if the caller refreshes the outer sample, undo invalidates the
    // nested header independently. An invalid retry must leave redo intact.
    batch.sceneRevision=app.SceneRevision();
    unchanged(MMS_E_STALE);
    replay(true);
    replay(false);
    std::puts("Timeline DLL mixed morph pose PASS");
}

using RegisteredKeys=std::vector<MmsRegisteredBoneKeyV1>;
RegisteredKeys ReadBatchKeys(const Probe& probe,MmsBoneKeySetV1& header){
    Require(!probe.boneKeys(&header,nullptr,0)&&header.keyCount,"query a nonempty registered key sample");
    const auto expected=header;
    RegisteredKeys keys(header.keyCount);
    Require(!probe.boneKeys(&header,keys.data(),header.keyCount)&&!std::memcmp(&header,&expected,sizeof(header)),
            "read every reachable key at the sampled revision");
    return keys;
}
void VerifyBatchKeys(const Probe& probe,MmsBoneKeySetV1 source,const RegisteredKeys& expected,uint64_t revision){
    const auto generation=source.poolGeneration;
    const auto actual=ReadBatchKeys(probe,source);
    Require(source.poolGeneration==generation&&source.sceneRevision==revision&&actual.size()==expected.size()&&
            !std::memcmp(actual.data(),expected.data(),actual.size()*sizeof(actual.front())),
            "recover exact payload, owner, slot order, links, selection and physics through the DLL");
}
MmsResult SubmitBoneKeyBatch(const Probe& probe,const MmsBoneKeyBatchV1& batch){
    const auto calls=probe.State().invokes;
    const auto result=probe.boneKeyBatch(&batch,DraftPlan::Submit);
    Require(probe.State().invokes==calls+1,"one command callback submits the complete key batch");
    return result;
}
void CheckBoneKeyCommands(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                          plugins::SharedHistory& history){
    stage="bone-key-batch";
    MmsBoneKeySetV1 header{H<MmsBoneKeySetV1>(),owner.object};
    header.modelSlot=owner.modelSlot;
    const auto original=ReadBatchKeys(probe,header);
    Require(!app.CameraMode()&&!header.frame&&!header.modelSlot&&original.size()==7&&
            original[1].boneIndex==1&&original[1].slot==1&&original[1].next==4&&
            original[2].slot==4&&original[2].frame==9&&original[3].slot==5&&original[3].frame==12&&
            original[4].slot==6&&original[4].frame==16&&!original[4].next,
            "use the four linked keys on bone one of the PMM fixture");
    const auto& model=*mdl::Mdl(app.ModelSlot(header.modelSlot));
    const auto cursor=model.searchCursor;
    const auto maximum=model.maxFrame;
    const auto last=app.state.lastRegisteredFrame;
    const auto depth=history.UndoCount();
    auto edited=original;
    edited[2].translation[1]-=3.125f;
    const float rotation[]{.5f,-.5f,.5f,-.5f};
    std::copy_n(rotation,4,edited[2].rotation);
    edited[2].interpolation[3]^=1;
    edited[2].selected^=1;
    edited[3].physicsDisabled^=1;
    MmsBoneKeyDeltaV1 changes[]{{original[2],edited[2]},{original[3],edited[3]}};
    MmsBoneKeyModelEditV1 edit{header,2,0,changes};
    MmsBoneKeyBatchV1 batch{H<MmsBoneKeyBatchV1>(),0,1,0,&edit};
    const auto verify=[&](const RegisteredKeys& expected,unsigned added){
        VerifyBatchKeys(probe,header,expected,app.SceneRevision());
        Require(history.UndoCount()==depth+added&&app.SelectedModelSlot()==header.modelSlot&&
                app.CurrentFrame()==header.frame,"one step per command, preserving the current model and frame");
        if(!added)Require(model.searchCursor==cursor&&model.maxFrame==maximum&&app.state.lastRegisteredFrame==last,
                          "restore the PMM pool cursor and frame extents after undo");
    };
    const auto unchanged=[&](){
        const auto revision=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        const auto redo=history.RedoCount();
        const auto result=SubmitBoneKeyBatch(probe,batch);
        verify(original,0);
        Require(history.RedoCount()==redo&&app.SceneRevision()==revision&&app.state.sceneModified==dirty,
                "a rejected or unchanged delta leaves keys, dirty state, revision and redo intact");
        return result;
    };
    Require(probe.boneKeyBatch(&batch,DraftPlan::Off)==MMS_E_BUSY,"reject a write outside its command");
    batch.source=1;
    Require(unchanged()==MMS_E_UNSUPPORTED,"the DLL cannot borrow host command authority");
    batch.source=0;
    batch.reserved=1;
    Require(unchanged()==MMS_E_ARGUMENT,"reserved request fields must be zero");
    batch.reserved=0;
    edit.expected.h.size-=4;
    Require(unchanged()==MMS_E_ARGUMENT,"reject a truncated model sample");
    for(auto* field:{&edit.expected.object.generation,&edit.expected.projectEpoch,&edit.expected.sceneRevision,
                     &edit.expected.poolGeneration}){
        edit.expected=header;
        ++*field;
        Require(unchanged()==MMS_E_STALE,"reject another object, project, revision or key pool");
    }
    edit.expected=header;
    ++edit.expected.frame;
    Require(unchanged()==MMS_E_STALE,"reject another sample frame");
    edit.expected=header;
    std::swap(changes[0],changes[1]);
    Require(unchanged()==MMS_E_ARGUMENT,"require increasing changed slots");
    std::swap(changes[0],changes[1]);
    const auto second=changes[1];
    changes[1]=changes[0];
    Require(unchanged()==MMS_E_ARGUMENT,"reject duplicate slots");
    changes[1]=second;
    changes[1].before.boneIndex=changes[1].after.boneIndex=2;
    Require(unchanged()==MMS_E_STALE,"the same slot and key bytes cannot name another bone");
    changes[1]=second;
    changes[1].before.interpolation[8]^=1;
    Require(unchanged()==MMS_E_STALE,"reject an outdated payload after a valid earlier row");
    changes[1]=second;
    changes[1].after.translation[0]=std::numeric_limits<float>::infinity();
    Require(unchanged()==MMS_E_ARGUMENT,"reject nonfinite translation atomically");
    changes[1]=second;
    changes[1].after.reserved[0]=1;
    Require(unchanged()!=MMS_OK,"reserved row bytes cannot be authored");
    changes[1]=second;
    changes[1].after.previous=1;
    Require(unchanged()!=MMS_OK,"reject a final chain without reciprocal links");
    changes[1]=second;
    const auto publish=[&](const RegisteredKeys& expected,unsigned added){
        const auto revision=app.SceneRevision();
        const auto result=SubmitBoneKeyBatch(probe,batch);
        if(result)std::printf("Bone key batch rc=%d stage=%s\n",result,stage);
        Require(!result&&!history.RedoCount()&&app.SceneRevision()!=revision,"publish a changed key batch once");
        verify(expected,added);
    };
    const auto replay=[&](bool redo,const RegisteredKeys& expected,unsigned added){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(redo?401:400,BN_CLICKED),0);
        Settle(app);
        verify(expected,added);
    };
    publish(edited,1);
    replay(false,original,0);
    Require(unchanged()==MMS_E_STALE,"undo does not reactivate the pre-command revision");
    edit.expected.sceneRevision=app.SceneRevision();
    for(auto& change:changes)change.after=change.before;
    Require(!unchanged()&&history.RedoCount()==1,"a matching no-op preserves the redo entry");
    replay(true,edited,1);
    replay(false,original,0);

    stage="bone-key-batch-reorder";
    auto reordered=original;
    std::swap(reordered[2],reordered[3]);
    reordered[1].next=5;
    reordered[2].previous=1;reordered[2].next=4;
    reordered[3].previous=5;reordered[3].frame=14;reordered[3].next=6;
    reordered[4].previous=4;
    MmsBoneKeyDeltaV1 move[]{{original[1],reordered[1]},{original[2],reordered[3]},
                             {original[3],reordered[2]},{original[4],reordered[4]}};
    edit={header,4,0,move};
    edit.expected.sceneRevision=app.SceneRevision();
    publish(reordered,1);
    replay(false,original,0);
    replay(true,reordered,1);
    replay(false,original,0);

    stage="bone-key-batch-delete-insert";
    auto removed=original;
    removed.erase(removed.begin()+3);
    removed[2].next=6;
    removed[3].previous=4;
    MmsRegisteredBoneKeyV1 missing{};
    missing.slot=UINT32_MAX;
    MmsBoneKeyDeltaV1 erase[]{{original[2],removed[2]},{original[3],missing},{original[4],removed[3]}};
    edit={header,3,0,erase};
    edit.expected.sceneRevision=app.SceneRevision();
    erase[1].after.frame=1;
    Require(unchanged()!=MMS_OK,"an absent row must have no payload");
    erase[1].after=missing;
    publish(removed,1);
    replay(false,original,0);
    replay(true,removed,1);
    Require(!probe.boneKeys(&edit.expected,nullptr,0)&&edit.expected.keyCount==removed.size(),
            "refresh the sample after freeing the middle slot");
    for(auto& delta:erase)std::swap(delta.before,delta.after);
    publish(original,2);
    replay(false,removed,1);
    replay(true,original,2);
    replay(false,removed,1);
    replay(false,original,0);
    std::puts("Timeline DLL registered bone key batch PASS");
}

void CheckTwoModelDisplayCommands(MMDApp&,const Probe&,const MmsBoneKeySetV1 (&)[2]);
void CheckTwoModelBoneKeys(MMDApp& app){
    stage="two-model-bone-keys";
    const Probe probe;
    const auto main=app.MainWindow();
    const auto combo=GetDlgItem(main,panel::kMainComboModel);
    Require(combo&&!app.CameraMode()&&!app.SelectedModelSlot()&&app.ModelSlot(1),"two model instances available");
    // Discover both object references through the DLL and return to model zero
    // before sampling either key set.
    MmsBoneKeySetV1 headers[2]{};
    for(unsigned slot:{1u,0u}){
        const int index=mdl::Mdl(app.ModelSlot(slot))->comboSelIndex;
        Require(SendMessageW(combo,CB_SETCURSEL,index,0)==index,"select the fixture model");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(panel::kMainComboModel,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
        Settle(app);
        MmsModelSelectionV1 owner{H<MmsModelSelectionV1>()};
        Require(!probe.membersRead(&owner,nullptr,0)&&owner.modelSlot==slot,"resolve the active model identity");
        headers[slot]={H<MmsBoneKeySetV1>(),owner.object,0,0,0,slot};
    }
    CheckTwoModelMorphReads(probe,headers);
    RegisteredKeys before[2],after[2];
    MmsBoneKeyDeltaV1 changes[2]{};
    MmsBoneKeyModelEditV1 models[2]{};
    for(unsigned slot=0;slot<2;++slot){
        before[slot]=ReadBatchKeys(probe,headers[slot]);
        after[slot]=before[slot];
        auto& root=after[slot].front();
        Require(!root.slot&&!root.frame&&!root.boneIndex&&root.selected<=1,"find the same root on both instances");
        root.selected^=1;
        changes[slot]={before[slot].front(),root};
        models[slot]={headers[slot],1,0,&changes[slot]};
    }
    const MmsBoneKeyBatchV1 batch{H<MmsBoneKeyBatchV1>(),0,2,0,models};
    auto& history=*plugins::NativeHistory(&app);
    const auto depth=history.UndoCount(),redo=history.RedoCount();
    const auto revision=app.SceneRevision();
    const auto verify=[&](bool applied){
        for(unsigned slot=0;slot<2;++slot)
            VerifyBatchKeys(probe,headers[slot],applied?after[slot]:before[slot],app.SceneRevision());
        Require(!app.CameraMode()&&!app.SelectedModelSlot()&&history.UndoCount()==depth+unsigned(applied),
                "two models share one key command without switching the active instance");
    };
    std::swap(models[0],models[1]);
    Require(SubmitBoneKeyBatch(probe,batch)==MMS_E_ARGUMENT,"require model slot order");
    std::swap(models[0],models[1]);
    models[1].expected.object=headers[0].object;
    Require(SubmitBoneKeyBatch(probe,batch)==MMS_E_STALE&&history.RedoCount()==redo&&app.SceneRevision()==revision,
            "a mismatched second object rejects both writes");
    verify(false);
    models[1].expected=headers[1];
    Require(!SubmitBoneKeyBatch(probe,batch)&&!history.RedoCount()&&!history.LastPublicationRequiresPhysicsReset(),
            "a selection-only command records once without a physics reset");
    verify(true);
    for(unsigned command:{400u,401u,400u}){
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
        Settle(app);
        verify(command==401);
        Require(history.RedoCount()==unsigned(command==400),"both selections traverse one undo and redo step");
    }
    std::puts("Timeline DLL two-model bone keys PASS");
    CheckTwoModelMorphCommands(app,probe,headers);
    CheckTwoModelDisplayCommands(app,probe,headers);
}

void CheckUnkeyedBoneEditFlags(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                              plugins::SharedHistory& history){
    stage="unkeyed-pose-flags";
    const auto command=[&](unsigned id){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);
        Settle(app);
    };
    const auto original=CheckLocalPoseRead(app,probe,owner);
    command(419);
    const auto sample=CheckLocalPoseRead(app,probe,owner);
    const auto& view=sample.view;
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),view.object};
    keys.modelSlot=view.modelSlot;
    const auto rows=ReadBatchKeys(probe,keys);
    Require(view.frame==1&&keys.frame==view.frame&&view.flags==MMS_POSE_HAS_EDITS&&
            sample.rows.size()==4&&!sample.rows[2].edited&&
            std::none_of(rows.begin(),rows.end(),[](const auto& key){return key.frame==1;}),
            "edit a flag between keyframes without a current registered row");
    MmsBoneEditFlagV1 flag{2,1,{},sample.rows[2]};
    MmsPoseModelEditV1 edit{view.object,keys.poolGeneration,0,view.modelSlot,0,0,1,nullptr,nullptr,&flag};
    MmsPoseBatchV1 batch{H<MmsPoseBatchV1>(),view.projectEpoch,view.sceneRevision,0,view.frame,1,&edit,
                         view.physicsMode,0};
    const auto depth=history.UndoCount();
    const auto verify=[&](uint8_t edited,unsigned added){
        const auto current=CheckLocalPoseRead(app,probe,owner);
        auto expected=sample.rows;
        expected[2].edited=edited;
        if(edited)expected[2].flags=0;
        Require(current.view.frame==view.frame&&current.rows.size()==expected.size()&&
                !std::memcmp(current.rows.data(),expected.data(),expected.size()*sizeof(expected.front()))&&
                history.UndoCount()==depth+added,"a flag-only command preserves pose channels and backups");
        MmsBoneEditsV1 marks{H<MmsBoneEditsV1>(),view.object};
        marks.modelSlot=view.modelSlot;
        std::array<uint8_t,4> bytes{};
        Require(!probe.boneEdits(&marks,bytes.data(),4)&&marks.available&&marks.boneCount==4&&
                marks.sceneRevision==current.view.sceneRevision&&marks.frame==view.frame,
                "read the same edit flags from the selection service");
        for(unsigned i=0;i<4;++i)Require(bytes[i]==expected[i].edited,"selection and pose report identical flags");
        VerifyBatchKeys(probe,keys,rows,current.view.sceneRevision);
        return current;
    };
    const auto submit=[&](MmsResult expected){
        const auto before=probe.State().invokes;
        const auto result=probe.poseBatch(&batch,DraftPlan::Submit);
        if(result!=expected)std::printf("Unkeyed pose flags rc=%d expected=%d\n",result,expected);
        Require(result==expected&&probe.State().invokes==before+1,"submit one explicit flag command through the DLL");
    };
    ++edit.object.generation;submit(MMS_E_STALE);--edit.object.generation;
    ++edit.bonePoolGeneration;submit(MMS_E_STALE);--edit.bonePoolGeneration;
    batch.reserved=1;submit(MMS_E_ARGUMENT);batch.reserved=0;
    verify(0,0);
    submit(MMS_OK);
    verify(1,1);
    command(400);
    const auto undone=verify(0,0);
    Require(history.RedoCount()==1,"the initial flag write has one redo");
    batch.sceneRevision=undone.view.sceneRevision;
    flag.before=undone.rows[2];
    flag.after=0;
    submit(MMS_OK);
    verify(0,0);
    Require(history.RedoCount()==1&&app.SceneRevision()==batch.sceneRevision,
            "an unchanged edit flag preserves revision and redo");
    command(401);
    const auto marked=verify(1,1);
    batch.sceneRevision=marked.view.sceneRevision;
    flag.before=marked.rows[2];
    submit(MMS_OK);
    verify(0,2);
    command(400);verify(1,1);
    command(401);verify(0,2);
    command(400);verify(1,1);
    command(400);verify(0,0);
    command(418);
    const auto restored=CheckLocalPoseRead(app,probe,owner);
    Require(restored.view.frame==original.view.frame&&original.rows.size()==restored.rows.size()&&
            !std::memcmp(original.rows.data(),restored.rows.data(),original.rows.size()*sizeof(original.rows.front())),
            "return to the unchanged PMM pose after flag history");
    std::puts("Timeline DLL explicit bone edit flags PASS");
}

void CheckLocalPoseCommands(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,const fs::path& batchFile){
    stage="local-pose";
    Require(!probe.localPoseWorker(),"the owner-thread pose service rejects worker reads and writes");
    auto* history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"local commands use the ordinary journal");
    const auto mode=history->Mode();
    Require(!history->SetMode(plugins::SharedHistory::RecordingMode::ExplicitOnly),
            "explicit commands still record under the reduced history policy");
    CheckKeyedPoseBatch(app,probe,owner,*history,batchFile);
    CheckBoneKeyCommands(app,probe,owner,*history);
    CheckMorphKeyCommands(app,probe,owner,*history);
    CheckUnkeyedBoneEditFlags(app,probe,owner,*history);
    stage="local-pose";
    const auto start=CheckLocalPoseRead(app,probe,owner);
    Require(start.rows.size()==4&&start.view.flags==MMS_POSE_HAS_EDITS,"four-bone pose command source");
    auto* model=mdl::Mdl(app.ModelSlot(owner.modelSlot));
    CheckRegisteredBoneKeys(*model,probe,start.view);
    stage="local-pose";
    const auto selected=model->selectedBone;
    Require(selected==1&&!model->boneSelection[2],"second mutation target is outside the editor selection");
    std::vector<std::pair<uint32_t,mdl::BoneKey>> keys;
    const auto capacity=mdl::BoneKeyCapacity(*model);
    for(uint32_t i=0;i<model->boneCount;++i){
        uint32_t index=i;
        do{
            Require(index<capacity&&keys.size()<capacity,"bounded source key list");
            keys.emplace_back(index,model->boneKeys[index]);
            index=model->boneKeys[index].next;
        }while(index);
    }
    const auto checkKeys=[&]{
        Require(mdl::Mdl(app.ModelSlot(owner.modelSlot))==model&&model->selectedBone==selected&&
                !model->boneSelection[2]&&mdl::BoneKeyCapacity(*model)==capacity,"preserve the active model and selection");
        for(const auto& item:keys)
            Require(!std::memcmp(&model->boneKeys[item.first],&item.second,sizeof(item.second)),
                    "pose commands and history preserve every registered key and link");
    };
    const auto read=[&]{
        checkKeys();
        return CheckLocalPoseRead(app,probe,owner);
    };
    const auto checkRows=[&](const std::vector<MmsLocalBonePoseV1>& expected){
        const auto current=read();
        Require(current.rows.size()==expected.size()&&
                !std::memcmp(current.rows.data(),expected.data(),expected.size()*sizeof(expected.front()))&&
                !std::memcmp(current.ids.data(),start.ids.data(),start.ids.size()*sizeof(MmsId)),
                "local history preserves bone identity, unmasked channels and untouched rows");
    };
    {
        auto view=start.view;
        std::array<MmsLocalBonePoseV1,2> rows{start.rows[1],start.rows[2]};
        std::array<MmsId,2> ids{start.ids[1],start.ids[2]};
        const auto originalRows=rows;
        const auto originalIds=ids;
        const auto unchanged=[&]{
            return !std::memcmp(&view,&start.view,sizeof(view))&&!std::memcmp(&rows,&originalRows,sizeof(rows))&&
                   !std::memcmp(&ids,&originalIds,sizeof(ids));
        };
        for(const auto first:{3u,UINT32_MAX})
            Require(probe.localBones(&view,rows.data(),2,first,ids.data())==MMS_E_ARGUMENT&&unchanged(),
                    "a partial or overflowing range cannot publish headers, bone IDs or rows");
        Require(probe.localBones(&view,rows.data(),2,1,reinterpret_cast<MmsId*>(rows.data()))==MMS_E_ARGUMENT&&
                unchanged()&&probe.localBones(&view,reinterpret_cast<MmsLocalBonePoseV1*>(&view),1,0,nullptr)==
                MMS_E_ARGUMENT&&unchanged(),"pose ranges reject overlapping outputs before copying");
        const auto invalid=[&](MmsLocalPoseViewV1 header){
            const auto before=header;
            Require(probe.localBones(&header,rows.data(),2,1,ids.data())==MMS_E_ARGUMENT&&
                    !std::memcmp(&header,&before,sizeof(header))&&unchanged(),
                    "invalid headers leave the header, pose rows and IDs untouched");
        };
        auto malformed=view;
        malformed.h.size=offsetof(MmsLocalPoseViewV1,physicsMode);
        invalid(malformed);
        malformed=view;
        malformed.reserved=1;
        invalid(malformed);
        malformed={H<MmsLocalPoseViewV1>()};
        malformed.modelSlot=UINT32_MAX;
        invalid(malformed);
    }
    using Batch=std::array<MmsLocalBoneEditV1,2>;
    Batch edits{};
    edits[0]={start.ids[1],1,MMS_POSE_TRANSLATION_X,start.rows[1]};
    edits[0].translation[0]=3.125f;
    edits[0].translation[1]=55; // Ignored, as is the all-zero quaternion here.
    edits[1]={start.ids[2],2,MMS_POSE_TRANSLATION_Y|MMS_POSE_ROTATION,start.rows[2]};
    edits[1].translation[1]=-2.375f;
    const float rotation[4]{.5f,-.5f,.5f,-.5f};
    std::copy_n(rotation,4,edits[1].rotation);
    const auto apply=[&](const MmsLocalPoseViewV1& view,const Batch& rows,MmsResult wanted,uint32_t count=2){
        const auto calls=probe.State().invokes;
        const auto result=probe.localPoseApply(&view,rows.data(),count,DraftPlan::Submit);
        if(result!=wanted)std::printf("Local pose command rc=%d expected=%d\n",result,wanted);
        Require(result==wanted&&probe.State().invokes==calls+1,"one direct DLL pose command per batch");
    };
    const auto reject=[&](const MmsLocalPoseViewV1& view,const Batch& rows,MmsResult wanted,uint32_t count=2){
        const auto before=read();
        const auto undo=history->UndoCount(),redo=history->RedoCount();
        const auto revision=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        apply(view,rows,wanted,count);
        checkRows(before.rows);
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==revision&&
                app.state.sceneModified==dirty,"reject an entire command without publishing changes or history");
    };
    Require(probe.localPoseApply(&start.view,edits.data(),2,DraftPlan::Off)==MMS_E_BUSY,
            "a service table alone does not grant command context");
    auto stale=start.view;
    ++stale.frame;
    reject(stale,edits,MMS_E_STALE);
    stale=start.view;
    ++stale.projectEpoch;
    reject(stale,edits,MMS_E_STALE);
    stale=start.view;
    stale.reserved=1;
    reject(stale,edits,MMS_E_ARGUMENT);
    stale=start.view;
    stale.h.size=offsetof(MmsLocalPoseViewV1,physicsMode);
    reject(stale,edits,MMS_E_ARGUMENT);
    MmsLocalPoseViewV1 context{H<MmsLocalPoseViewV1>()};
    context.modelSlot=UINT32_MAX;
    Require(!probe.localBones(&context,nullptr,0,0,nullptr),"read a global pose context for rejection");
    reject(context,edits,MMS_E_ARGUMENT);
    auto bad=edits;
    bad[1].before.edited^=1;
    reject(start.view,bad,MMS_E_STALE);
    bad=edits;
    bad[1].bone=start.ids[3];
    reject(start.view,bad,MMS_E_STALE);
    bad=edits;
    bad[1].rotation[0]=2;
    reject(start.view,bad,MMS_E_ARGUMENT);
    bad=edits;
    bad[1]=edits[0];
    reject(start.view,bad,MMS_E_ARGUMENT);
    bad=edits;
    std::swap(bad[0],bad[1]);
    reject(start.view,bad,MMS_E_ARGUMENT);

    const auto undo=history->UndoCount();
    auto expected=start.rows;
    expected[1].translation[0]=edits[0].translation[0];
    expected[2].translation[1]=edits[1].translation[1];
    std::copy_n(rotation,4,expected[2].rotation);
    expected[1].edited=expected[2].edited=1;
    apply(start.view,edits,MMS_OK);
    checkRows(expected);
    Settle(app);
    checkRows(expected);
    Require(history->UndoCount()==undo+1&&!history->RedoCount(),"one explicit undo step for both bones");
    const auto command=[&](unsigned id){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);
        Settle(app);
    };
    command(400);
    checkRows(start.rows);
    Require(history->UndoCount()==undo&&history->RedoCount()==1,"one undo restores both poses and flags");
    const auto restored=read();
    auto same=edits;
    same[0].translation[0]=restored.rows[1].translation[0];
    apply(restored.view,same,MMS_OK,1);
    checkRows(start.rows);
    Require(history->UndoCount()==undo&&history->RedoCount()==1&&app.SceneRevision()==restored.view.sceneRevision,
            "an unchanged single-bone command preserves the redo branch");
    command(401);
    checkRows(expected);
    Require(history->UndoCount()==undo+1&&!history->RedoCount(),"one redo restores both unregistered poses");
    const auto adjust=[&](unsigned axis,float value){
        plugins::BoneNumericEdit numeric;
        Require(!numeric.Begin(app,*history),"open the native pose editor after a plugin command");
        auto values=numeric.Values();
        values[axis]=value;
        const auto before=history->UndoCount();
        Require(!numeric.Apply(values)&&history->UndoCount()==before,"an explicit-only adjustment stays out of history");
        Settle(app);
    };
    command(419);
    Require(app.CurrentFrame()==start.view.frame+1,"evaluate the next frame before history traversal");
    adjust(0,6.75f);
    const auto next=read();
    Require(next.rows[1].translation[0]==6.75f&&next.rows[1].edited,"different local X on the second frame");
    Require(plugins::CheckOrdinarySharedTraversal(app,*history,false)==MMS_E_CONFLICT,
            "the old pose cannot be undone on a different evaluated frame");
    Require(history->History(false)==MMS_E_CONFLICT&&app.CurrentFrame()==next.view.frame&&
            history->UndoCount()==undo+1&&!history->RedoCount(),
            "keep the unapplied step available on its source frame");
    checkRows(next.rows);
    // Stepping away with an edited bone creates a native frame snapshot.
    // The editor first restores it, then reaches the plugin transaction.
    command(400);
    Require(app.CurrentFrame()==start.view.frame&&history->UndoCount()==undo+1,
            "native undo restores the frame snapshot before traversing shared history");
    checkRows(expected);
    command(400);
    Require(history->UndoCount()==undo&&history->RedoCount()==1,"undo on the source frame after re-evaluation");
    checkRows(start.rows);
    command(419);
    const auto evaluated=read();
    Require(plugins::CheckOrdinarySharedTraversal(app,*history,true)==MMS_E_CONFLICT,
            "the old pose cannot be redone on a different evaluated frame");
    Require(history->History(true)==MMS_E_CONFLICT,"direct shared history cannot bypass the pose frame");
    command(401);
    Require(app.CurrentFrame()==evaluated.view.frame&&history->UndoCount()==undo&&history->RedoCount()==1,
            "keep the redo branch on a different frame");
    checkRows(evaluated.rows);
    command(418);
    command(401);
    checkRows(expected);

    adjust(1,4.25f);
    auto mixed=start.rows;
    mixed[1].translation[1]=4.25f;
    mixed[1].edited=1;
    command(400);
    checkRows(mixed);
    command(401);
    mixed=expected;
    mixed[1].translation[1]=4.25f;
    checkRows(mixed);
    command(400);
    adjust(0,7.5f);
    Require(history->RedoCount()==1,"unrecorded input keeps the old redo branch");
    command(401);
    checkRows(mixed);
    command(419);
    command(418);
    checkRows(start.rows);

    // Model a physics readout on the unselected bone in the isolated host.
    // Keep the test synchronous so no frame evaluation runs on synthetic input.
    {
        stage="local-pose-takeover";
        auto& bone=model->boneTable[2];
        struct RestorePhysics {
            MMDApp& app;
            mdl::BoneRecord& bone;
            int32_t mode;
            uint8_t body,disabled;
            float backup[7];
            ~RestorePhysics(){
                app.PlaybackPhysicsMode()=mode;
                bone.hasRigidBody=body;
                bone.physicsDisabled=disabled;
                std::memcpy(bone.ikBackup,backup,sizeof(backup));
            }
        } restore{app,bone,app.PlaybackPhysicsMode(),bone.hasRigidBody,bone.physicsDisabled,{}};
        std::memcpy(restore.backup,bone.ikBackup,sizeof(restore.backup));
        const float backup[]{7.25f,-8.5f,9.75f,-.5f,.5f,.5f,-.5f};
        std::copy_n(backup,7,bone.ikBackup);
        app.PlaybackPhysicsMode()=3;
        bone.hasRigidBody=0;
        bone.physicsDisabled=0;
        const auto request=[](const LocalPoseSample& source){
            Batch batch{};
            batch[0]={source.ids[2],2,MMS_POSE_TRANSLATION_X|MMS_POSE_TAKEOVER,source.rows[2]};
            batch[0].translation[0]=source.rows[2].translation[0];
            return batch;
        };
        const auto noBody=read();
        reject(noBody.view,request(noBody),MMS_E_CONFLICT,1);
        bone.hasRigidBody=1;
        app.PlaybackPhysicsMode()=2;
        const auto otherMode=read();
        reject(otherMode.view,request(otherMode),MMS_E_CONFLICT,1);
        app.PlaybackPhysicsMode()=3;
        reject(otherMode.view,request(otherMode),MMS_E_STALE,1);
        Require(read().rows[2].flags==MMS_POSE_READOUT_PHYSICS,"trace mode reads an unedited rigid bone backup");
        bone.physicsDisabled=1;
        const auto base=read();
        Require(base.rows[2].flags==MMS_POSE_READOUT_PHYSICS&&!base.rows[2].edited&&
                base.rows[2].translation[0]!=base.rows[2].backupTranslation[0],
                "the key physics byte does not control the panel backup");
        const auto takeover=request(base);
        auto invalid=takeover;
        invalid[0].components=MMS_POSE_TAKEOVER;
        reject(base.view,invalid,MMS_E_ARGUMENT,1);
        bone.ikBackup[0]+=1;
        reject(base.view,takeover,MMS_E_STALE,1);
        bone.ikBackup[0]=backup[0];
        bone.ikBackup[6]=.5f;
        reject(base.view,takeover,MMS_E_STALE,1);
        bone.ikBackup[6]=backup[6];
        const auto depth=history->UndoCount();
        const auto replay=[&](bool forward){
            SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(forward?401:400,BN_CLICKED),0);
            Require(history->UndoCount()==depth+unsigned(forward)&&history->RedoCount()==unsigned(!forward),
                    "the physics operation traverses one ordinary journal node");
        };
        auto claimed=base.rows;
        claimed[2].edited=1;
        claimed[2].flags=0;
        apply(base.view,takeover,MMS_OK,1);
        checkRows(claimed);
        Require(history->UndoCount()==depth+1&&!history->RedoCount(),"an explicit same-value takeover records once");
        const auto current=read();
        reject(current.view,request(current),MMS_E_CONFLICT,1);
        replay(false);
        checkRows(base.rows);
        auto plain=takeover;
        plain[0].components=MMS_POSE_TRANSLATION_X;
        const auto undone=read();
        apply(undone.view,plain,MMS_OK,1);
        checkRows(base.rows);
        Require(history->UndoCount()==depth&&history->RedoCount()==1&&app.SceneRevision()==undone.view.sceneRevision,
                "ordinary same-value input leaves the physics readout and redo intact");
        replay(true);
        checkRows(claimed);
        replay(false);
        checkRows(base.rows);

        // A failure on the last row cannot publish the preceding displacement.
        const auto fresh=read();
        Batch combined{};
        combined[0]={fresh.ids[1],1,MMS_POSE_TRANSLATION_Y,fresh.rows[1]};
        combined[0].translation[1]=fresh.rows[1].translation[1]+1.625f;
        combined[1]={fresh.ids[2],2,MMS_POSE_ROTATION|MMS_POSE_TAKEOVER,fresh.rows[2]};
        reject(fresh.view,combined,MMS_E_ARGUMENT);
        std::copy_n(fresh.rows[2].rotation,4,combined[1].rotation);
        apply(fresh.view,combined,MMS_OK);
        claimed[1].translation[1]=combined[0].translation[1];
        claimed[1].edited=1;
        claimed[1].flags=0;
        checkRows(claimed);
        replay(false);
        checkRows(base.rows);
        replay(true);
        checkRows(claimed);
        replay(false);
        checkRows(base.rows);
    }
    checkRows(start.rows);
    std::puts("Timeline DLL takeover PASS: mode, backups, same-value edit, mixed batch, undo and redo");
    stage="local-pose";

    // Use only this private host's transient limits, after all history comparisons.
    const auto entries=history->MaxEntries();
    const auto bytes=history->MaxBytes();
    Require(!history->Configure(history->Mode(),entries,1),"force a pose history reservation failure");
    reject(read().view,edits,MMS_E_MEMORY);
    Require(!history->Configure(mode,entries,bytes),"restore transient pose history limits");
    std::puts("Timeline DLL local pose PASS: batch, frame guard, native snapshot, mixed input, redo, budget");
}
