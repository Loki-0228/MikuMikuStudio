// The host drives its native commands in its own isolated test process.
// Only the ordinary DLL queries the selection and local pose services.
void CheckBoneEdits(MMDApp& app,const fs::path& directory,bool trackReader){
    stage="bone-edit-flags";
    const auto main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);
    Settle(app);
    const Probe probe;
    const auto input=directory/L"edits.pmm";
    const auto saved=directory/L"pose-copy.pmm";
    const auto open=[&](const fs::path& file){
        Require(fs::is_regular_file(file)&&LoadSceneFile(file.c_str()),"open isolated PMM with unregistered pose");
        Settle(app);
        Require(!app.CameraMode()&&app.SelectedModelSlot()==0&&app.ModelSlot(0)&&
                mdl::Mdl(app.ModelSlot(0))->boneCount==4,"load the PMM model rather than an empty scene");
        auto* history=plugins::NativeHistory(&app);
        Require(history&&history->SetMode(plugins::SharedHistory::RecordingMode::AllOperations)==MMS_OK,
                "include pose edits as well as registrations in the comparison journal");
    };
    ModelMembers selection;
    const auto observe=[&](const char* group,const char* name){
        const auto view=ReadMembers(probe,selection);
        const auto* model=mdl::Mdl(app.ModelSlot(0));
        Require(model&&model->boneTable&&model->boneKeys&&model->bonePhysicsState&&model->boneSelection,
                "compare against the nonempty native bone arrays");
        MmsBoneEditsV1 edits{H<MmsBoneEditsV1>(),view.object};
        edits.modelSlot=UINT32_MAX;
        Require(!probe.boneEdits(&edits,nullptr,0)&&edits.modelSlot==0&&edits.available==1&&
                edits.projectEpoch==view.projectEpoch&&edits.sceneRevision==app.SceneRevision()&&
                edits.frame==app.CurrentFrame()&&edits.boneCount==4,"resolve edit flags by model identity");
        const auto header=edits;
        std::array<uint8_t,5> flags{7,7,7,7,7};
        const auto untouched=flags;
        edits.boneCount=0;
        Require(probe.boneEdits(&edits,flags.data(),3)==MMS_E_MEMORY&&flags==untouched&&
                !std::memcmp(&header,&edits,sizeof(edits)),"short edit read only returns the count");
        auto* history=plugins::NativeHistory(&app);
        Require(history!=nullptr,"read edit bytes against the ordinary journal");
        const auto undo=history->UndoCount(),redo=history->RedoCount();
        const auto seen=app.MessageSeen();
        app.MessageSeen()=0;
        const auto result=probe.boneEdits(&edits,flags.data(),4);
        const auto pose=CheckLocalPoseRead(app,probe,view);
        MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),view.object};
        Require(!probe.boneKeys(&keys,nullptr,0)&&keys.boneCount==4&&keys.keyCount>=keys.boneCount,
                "size the registered root and linked key set");
        std::vector<MmsRegisteredBoneKeyV1> registered(keys.keyCount);
        Require(!probe.boneKeys(&keys,registered.data(),keys.keyCount)&&keys.keyCount==registered.size()&&
                keys.sceneRevision==edits.sceneRevision&&keys.projectEpoch==edits.projectEpoch&&
                keys.frame==edits.frame&&registered[1].boneIndex==1&&registered[1].slot==1,
                "read all registered keys through the independent DLL");
        MmsLocalMorphViewV1 morph{H<MmsLocalMorphViewV1>(),view.object};
        morph.modelSlot=keys.modelSlot;
        std::array<float,6> weights{};
        Require(!probe.localMorphs(&morph,weights.data(),uint32_t(weights.size()))&&
                morph.morphCount==weights.size()&&morph.poolGeneration&&morph.frame==keys.frame&&
                morph.projectEpoch==keys.projectEpoch&&morph.sceneRevision==keys.sceneRevision,
                "read the six unregistered expression weights at the bone sample");
        CheckMorphFixture(probe,morph,*model,group,name);
        CompareTrackSample(app,probe,view,group,name);
        const auto evaluate=app.MessageSeen();
        app.MessageSeen()=seen;
        Require(!result&&!evaluate&&flags.back()==7&&!std::memcmp(&header,&edits,sizeof(edits))&&
                !std::memcmp(flags.data(),model->bonePhysicsState,4)&&undo==history->UndoCount()&&
                redo==history->RedoCount(),"read the exact flags without authoring, history or evaluation");
        MmsModelMarksV1 marks{H<MmsModelMarksV1>(),view.object};
        uint8_t selected[4]{};
        Require(!probe.modelMarks(&marks,selected,4)&&!std::memcmp(selected,model->boneSelection,4),
                "selection and unregistered edits use separate arrays");
        std::printf("POSE_KEY_COUNT %s %s %u\n",group,name,keys.keyCount);
        for (const auto& key:registered) {
            std::printf("POSE_KEY %s %s %u %u %u %u %u %u %u ",group,name,key.boneIndex,key.slot,key.frame,
                        key.previous,key.next,unsigned(key.selected),unsigned(key.physicsDisabled));
            for (auto b:key.interpolation) std::printf("%02x",unsigned(b));
            for (auto v:key.translation) std::printf(" %.9g",double(v));
            for (auto v:key.rotation) std::printf(" %.9g",double(v));
            std::putchar('\n');
        }
        std::printf("LOCAL_MORPHS %s %s",group,name);
        for(float weight:weights)std::printf(" %.9g",double(weight));
        std::putchar('\n');
        std::printf("LOCAL_POSE %s %s", group,name);
        for (const auto& row:pose.rows)
            for (float component:row.translation) std::printf(" %.9g",double(component));
        std::putchar('\n');
        std::printf("POSE_PHYSICS %s %s %d",group,name,pose.view.physicsMode);
        for (const auto& row:pose.rows) {
            std::printf(" %u",unsigned(row.physicsDisabled));
            for (float component:row.rotation) std::printf(" %.9g",double(component));
        }
        std::putchar('\n');
        std::printf("BONE_EDIT %s %s %d %d %u %u %u %u %u %u %u %u %.9g %.9g %llu %llu\n",
                    group,name,edits.frame,marks.focusedBone,unsigned(selected[0]),unsigned(selected[1]),
                    unsigned(selected[2]),unsigned(selected[3]),unsigned(flags[0]),unsigned(flags[1]),
                    unsigned(flags[2]),unsigned(flags[3]),double(pose.rows[1].translation[0]),
                    double(registered[1].translation[0]),(unsigned long long)undo,(unsigned long long)redo);
        return edits;
    };
    const auto step=[&](const char* group,const char* name,unsigned command){
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
        Settle(app);
        return observe(group,name);
    };
    const auto reopen=[&](const fs::path& file,const MmsBoneEditsV1& old){
        const auto before=ReadMembers(probe,selection);
        const auto retired=CheckLocalPoseRead(app,probe,before);
        auto tracks=CheckTrackRead(app,probe,before);
        const auto copy=tracks;
        const auto keys=ReadRegisteredMorphs(probe,retired.view.object);
        const auto savedRows=keys.rows;
        open(file);
        CheckRetiredPose(probe,retired);
        Require(probe.trackStates(&tracks.view,tracks.rows.data(),uint32_t(tracks.rows.size()))==MMS_E_STALE&&
                !std::memcmp(&tracks.view,&copy.view,sizeof(copy.view))&&
                !std::memcmp(tracks.rows.data(),copy.rows.data(),copy.rows.size()*sizeof(copy.rows.front())),
                "a retired model cannot refresh retained track samples");
        CheckMorphReadFailure(probe,keys.header,keys.header.keyCount,MMS_E_STALE);
        Require(!std::memcmp(keys.rows.data(),savedRows.data(),keys.rows.size()*sizeof(keys.rows.front())),
                "reopening a project retires the query but preserves copied morph keys");
        auto prior=old;
        uint8_t bytes[4]{7,8,9,10};
        Require(probe.boneEdits(&prior,bytes,4)==MMS_E_STALE&&!std::memcmp(&prior,&old,sizeof(old))&&
                bytes[0]==7&&bytes[1]==8&&bytes[2]==9&&bytes[3]==10,"a replaced project cannot reuse an edit source");
    };
    open(input);
    auto current=observe("steps","open");
    if(trackReader){
        Require(!probe.localPoseWorker(),"read-only DLL rejects worker access");
        CheckPlaybackResample(app,probe,ReadMembers(probe,selection));
        std::puts("Timeline DLL read-only track states PASS");
        return;
    }
    {
        constexpr unsigned calls=4096;
        uint8_t bytes[4]{};
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<calls;++i)
            Require(!probe.boneEdits(&current,bytes,4)&&!bytes[0]&&bytes[1]==1&&!bytes[2]&&!bytes[3],
                    "repeated reads keep the unregistered pose on just the selected bone");
        const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
        std::printf("Timeline DLL bone edit read: %u calls %.1f ns/call\n",calls,ns/calls);
        auto view=MmsLocalPoseViewV1{H<MmsLocalPoseViewV1>(),current.object};
        view.modelSlot=current.modelSlot;
        MmsLocalPoseViewV1 context{H<MmsLocalPoseViewV1>()};
        context.modelSlot=UINT32_MAX;
        const auto contextStart=std::chrono::steady_clock::now();
        for(unsigned i=0;i<calls;++i)
            Require(!probe.localBones(&context,nullptr,0,0,nullptr)&&context.physicsMode==app.PlaybackPhysicsMode(),
                    "pose context remains readable without a model lookup");
        const auto contextNs=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-contextStart).count();
        std::printf("Timeline DLL physics context: %u calls %.1f ns/call\n",calls,contextNs/calls);
        MmsLocalBonePoseV1 rows[4]{};
        MmsId ids[4]{};
        for(bool withIds : {false,true}){
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<calls;++i)
                Require(!probe.localBones(&view,rows,4,0,withIds?ids:nullptr)&&rows[1].translation[0]==7.5f&&
                        rows[1].edited,"warm local pose reads preserve authoring data");
            const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
            std::printf("Timeline DLL local pose read: ids=%d %u calls %.1f ns/call\n",int(withIds),calls,elapsed/calls);
        }
    }
    observe("steps","repeat");
    step("steps","register-base",500);
    step("steps","x-reset",537);
    step("steps","undo-x",400);
    step("steps","redo-x",401);
    step("steps","register",500);
    step("steps","undo-register",400);
    step("steps","redo-register",401);
    step("steps","next",419);
    step("steps","back",418);
    step("steps","reset-repeat",537);
    step("steps","discard",419);
    const auto first=step("steps","return",418);

    reopen(input,first);
    observe("saveSteps","open");
    observe("saveSteps","repeat");
    step("saveSteps","register-base",500);
    step("saveSteps","x-reset",537);
    Require(SaveSceneCopy(&app,saved.c_str()),"save an actual PMM copy with an unregistered edit");
    Settle(app);
    observe("saveSteps","saved");
    step("saveSteps","next",419);
    const auto second=step("saveSteps","back",418);

    reopen(saved,second);
    observe("reopenSteps","open");
    observe("reopenSteps","repeat");
    step("reopenSteps","next-reopen",419);
    step("reopenSteps","back-reopen",418);
    step("reopenSteps","x-reset",537);
    step("reopenSteps","register",500);
    step("reopenSteps","undo-register",400);
    step("reopenSteps","redo-register",401);
    observe("reopenSteps","settled");
    step("reopenSteps","check-next",419);
    step("reopenSteps","check-back",418);
    auto* history=plugins::NativeHistory(&app);
    const auto depthBeforeMark=history->UndoCount();
    step("reopenSteps","reset-repeat",537);
    const auto expectPose=[&](float x,uint8_t edited) {
        const auto* model=mdl::Mdl(app.ModelSlot(0));
        Require(model->bonePhysicsState[1]==edited&&model->boneTable[1].trans[0]==x&&
                model->boneKeys[1].position[0]==0,"numeric history only changes the current pose and edit flag");
    };
    expectPose(0,1);
    Require(history->UndoCount()==depthBeforeMark+1,"an explicit reset authors the clean frame even at zero");
    const auto command=[&](unsigned id) {
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);
        Settle(app);
    };
    const auto revision=app.SceneRevision();
    command(537);
    expectPose(0,1);
    Require(history->UndoCount()==depthBeforeMark+1&&app.SceneRevision()==revision,
            "a second reset at zero with the mark already set is a no-op");
    command(400);expectPose(0,0);
    command(401);expectPose(0,1);
    command(400);expectPose(0,0);
    Require(history->UndoCount()==depthBeforeMark,"undo the mark-only reset before numeric editing");
    std::puts("Timeline DLL zero reset marker history PASS");
    const auto before=history->UndoCount();
    plugins::BoneNumericEdit numeric;
    Require(!numeric.Begin(app,*history),"begin a numeric pose with the same fixture");
    auto values=numeric.Values();
    values[0]=1.25f;
    Require(!numeric.Apply(values)&&history->UndoCount()==before+1,"one undo entry for numeric displacement");
    Settle(app);
    observe("numeric","apply");
    expectPose(1.25f,1);
    step("numeric","undo",400);
    expectPose(0,0);
    step("numeric","redo",401);
    expectPose(1.25f,1);
    step("numeric","next",419);
    step("numeric","back",418);
    expectPose(0,0);
    const auto batchFile=directory/L"pose-batch.pmm";
    const auto owner=ReadMembers(probe,selection);
    CheckLocalPoseCommands(app,probe,owner,batchFile);
    stage="reopen-pose-batch";
    open(batchFile);
    const auto restored=ReadMembers(probe,selection);
    const auto pose=CheckLocalPoseRead(app,probe,restored);
    MmsLocalMorphViewV1 weights{H<MmsLocalMorphViewV1>(),restored.object};
    weights.modelSlot=restored.modelSlot;
    std::array<float,6> reopenedWeights{};
    Require(!probe.localMorphs(&weights,reopenedWeights.data(),uint32_t(reopenedWeights.size()))&&weights.morphCount==reopenedWeights.size()&&
            weights.projectEpoch==pose.view.projectEpoch&&weights.sceneRevision==pose.view.sceneRevision,
            "reread the new project's pose and expressions with renewed object identities");
    MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),restored.object};
    keys.modelSlot=restored.modelSlot;
    std::array<MmsRegisteredBoneKeyV1,7> rows{};
    Require(!probe.boneKeys(&keys,rows.data(),uint32_t(rows.size()))&&keys.keyCount==rows.size()&&
            keys.projectEpoch==weights.projectEpoch&&keys.sceneRevision==weights.sceneRevision&&
            rows[1].boneIndex==1&&rows[1].slot==1&&rows[1].frame==0&&rows[1].next==4,
            "recover the edited root and preserve its linked track");
    const float rotation[]{.125f,-.25f,.5f,-1.25f};
    std::printf("BATCH_REOPEN x=%g/%g qw=%g/%g expressions=%g/%g\n",pose.rows[1].translation[0],
                rows[1].translation[0],pose.rows[1].rotation[3],rows[1].rotation[3],reopenedWeights[1],reopenedWeights[2]);
    Require(rows[1].translation[0]==3.625f&&!std::memcmp(rows[1].rotation,rotation,sizeof(rotation)),
            "preserve the authored key and non-unit rotation through PMM");
    Require(pose.rows[1].translation[0]==3.625f&&!std::memcmp(pose.rows[1].rotation,rotation,sizeof(rotation)),
            "preserve the separately stored local channels through PMM");
    Require(reopenedWeights[1]==-.375f&&reopenedWeights[2]==1.625f,"preserve unclamped local expressions through PMM");
    const auto registered=ReadRegisteredMorphs(probe,restored.object);
    Require(registered.header.poolGeneration==weights.poolGeneration&&registered.rows.size()==9&&
            registered.rows[2].slot==7&&registered.rows[2].weight==.625f&&
            registered.rows[4].morphIndex==1&&registered.rows[4].weight==0&&
            registered.rows[5].morphIndex==2&&registered.rows[5].weight==0,
            "persist local expression edits independently from registered morph weights");
    MmsLocalMorphViewV1 stale{H<MmsLocalMorphViewV1>(),owner.object};
    stale.modelSlot=owner.modelSlot;
    Require(probe.localMorphs(&stale,nullptr,0)==MMS_E_STALE,"old model identity is unusable after reopen");
    std::puts("Timeline DLL pose batch reopen PASS");
    stage="reopen-registered-morph";
    auto expected=registered.rows;
    expected[2].weight=.375f;
    expected[2].selected^=1;
    const MmsMorphKeyDeltaV1 change{registered.rows[2],expected[2]};
    const MmsMorphKeyModelEditV1 edit{registered.header,1,0,&change};
    const MmsMorphKeyBatchV1 request{H<MmsMorphKeyBatchV1>(),0,1,0,&edit};
    Require(!SubmitMorphKeys(probe,request),"author an expression key through a DLL command before saving");
    const auto morphFile=directory/L"registered-morph.pmm";
    Require(SaveSceneCopy(&app,morphFile.c_str()),"save the expression edit separately from the comparison PMM");
    Settle(app);
    open(morphFile);
    const auto fresh=ReadMembers(probe,selection);
    const auto reopened=ReadRegisteredMorphs(probe,fresh.object);
    Require(reopened.header.projectEpoch!=registered.header.projectEpoch&&
            SubmitMorphKeys(probe,request)==MMS_E_STALE&&app.SceneRevision()==reopened.header.sceneRevision,
            "reopening a project retires the original expression command");
    VerifyMorphKeys(probe,reopened.header,expected,app.SceneRevision());
    std::puts("Timeline DLL morph key reopen PASS");

    stage="reopen-mixed-morph";
    // Preserve all original comparison files and use a new project identity
    // for the independent root and unregistered weight round trip.
    const auto localWeights=[&](const MmsMorphKeySetV1& header){
        MmsLocalMorphViewV1 local{H<MmsLocalMorphViewV1>(),header.object};
        local.modelSlot=header.modelSlot;
        std::array<float,6> values{};
        Require(!probe.localMorphs(&local,values.data(),uint32_t(values.size()))&&
                local.morphCount==values.size()&&local.frame==header.frame&&
                local.poolGeneration==header.poolGeneration&&local.projectEpoch==header.projectEpoch&&
                local.sceneRevision==app.SceneRevision(),"read local expressions through the current project identity");
        return values;
    };
    auto localTarget=localWeights(reopened.header);
    const MmsMorphWeightEditV1 local{1,localTarget[1],1.25f};
    localTarget[1]=local.after;
    expected[4].weight=-.625f;
    const MmsMorphKeyDeltaV1 root{reopened.rows[4],expected[4]};
    const MmsMorphKeyModelEditV1 nested{reopened.header,1,0,&root};
    const MmsPoseModelEditV1 combined{fresh.object,0,reopened.header.poolGeneration,fresh.modelSlot,
                                      0,1,0,nullptr,&local,nullptr,&nested};
    const MmsPoseBatchV1 mixed{H<MmsPoseBatchV1>(),reopened.header.projectEpoch,reopened.header.sceneRevision,
                               0,reopened.header.frame,1,&combined,0,0,1};
    Require(!probe.poseBatch(&mixed,DraftPlan::Submit)&&localWeights(reopened.header)==localTarget,
            "an explicitly supplied weight overrides the changed root at the playhead");
    VerifyMorphKeys(probe,reopened.header,expected,app.SceneRevision());
    const auto mixedFile=directory/L"mixed-morph.pmm";
    Require(SaveSceneCopy(&app,mixedFile.c_str()),"save mixed expression channels in a separate PMM");
    Settle(app);
    open(mixedFile);
    const auto finalOwner=ReadMembers(probe,selection);
    const auto restoredKeys=ReadRegisteredMorphs(probe,finalOwner.object);
    Require(restoredKeys.header.projectEpoch!=mixed.projectEpoch&&
            probe.poseBatch(&mixed,DraftPlan::Submit)==MMS_E_STALE&&
            app.SceneRevision()==restoredKeys.header.sceneRevision&&localWeights(restoredKeys.header)==localTarget,
            "restore local weights without accepting commands from the previous project");
    VerifyMorphKeys(probe,restoredKeys.header,expected,app.SceneRevision());
    std::puts("Timeline DLL mixed morph reopen PASS");
    CheckPlaybackResample(app,probe,finalOwner);
    std::puts("Timeline DLL bone edits PASS");
}
