// Run requests through an ordinary DLL command. Only the fixture checks
// the host journal and playhead. Rows and model identities come from the SDK.
using MorphKeys=std::vector<MmsRegisteredMorphKeyV1>;

MmsResult SubmitMorphKeys(const Probe& probe,const MmsMorphKeyBatchV1& batch){
    const auto calls=probe.State().invokes;
    const auto result=probe.morphKeyBatch(&batch,DraftPlan::Submit);
    Require(probe.State().invokes==calls+1,"one ordinary DLL command submits the whole expression batch");
    return result;
}

void VerifyMorphKeys(const Probe& probe,const MmsMorphKeySetV1& header,const MorphKeys& expected,
                     uint64_t revision){
    const auto actual=ReadRegisteredMorphs(probe,header.object);
    Require(actual.header.modelSlot==header.modelSlot&&actual.header.projectEpoch==header.projectEpoch&&
            actual.header.poolGeneration==header.poolGeneration&&actual.header.sceneRevision==revision&&
            actual.header.frame==header.frame&&actual.header.morphCount==header.morphCount&&
            actual.header.capacity==header.capacity&&actual.rows.size()==expected.size()&&
            !std::memcmp(actual.rows.data(),expected.data(),expected.size()*sizeof(expected.front())),
            "read back the exact expression slots, links, frames, weights and selection bytes");
}

void CheckPmdBaseMorph(MMDApp& app,const Probe& probe,plugins::SharedHistory& history){
    MmsModelSelectionV1 owner{H<MmsModelSelectionV1>()};
    Require(!probe.membersRead(&owner,nullptr,0),"discover the PMD model through the member service");
    const auto original=ReadRegisteredMorphs(probe,owner.object);
    const auto& base=original.rows.front();
    Require(!base.morphIndex&&!base.slot&&!base.frame&&original.header.morphCount>=2,
            "the PMD base root is readable with the ordinary expression track");
    MmsMorphKeyDeltaV1 delta{base,base};
    delta.after.weight+=.125f;
    const MmsMorphKeyModelEditV1 model{original.header,1,0,&delta};
    const MmsMorphKeyBatchV1 batch{H<MmsMorphKeyBatchV1>(),0,1,0,&model};
    const auto undo=history.UndoCount(),redo=history.RedoCount();
    Require(SubmitMorphKeys(probe,batch)==MMS_E_UNSUPPORTED&&history.UndoCount()==undo&&
            history.RedoCount()==redo&&app.SceneRevision()==original.header.sceneRevision,
            "a PMD base edit is refused without touching either history stack");
    VerifyMorphKeys(probe,original.header,original.rows,app.SceneRevision());
    std::puts("Timeline DLL PMD base morph guard PASS");
}

void CheckTwoModelMorphCommands(MMDApp& app,const Probe& probe,const MmsBoneKeySetV1 (&owners)[2]){
    stage="two-model-morph-keys";
    RegisteredMorphSample original[2];
    MorphKeys edited[2];
    MmsMorphKeyDeltaV1 changes[2]{};
    MmsMorphKeyModelEditV1 models[2]{};
    for(unsigned i=0;i<2;++i){
        original[i]=ReadRegisteredMorphs(probe,owners[i].object);
        edited[i]=original[i].rows;
        auto& root=edited[i].front();
        Require(original[i].header.modelSlot==i&&!root.morphIndex&&!root.slot&&!root.frame&&root.selected<=1,
                "resolve each copy's first expression root through its own identity");
        root.selected^=1;
        changes[i]={original[i].rows.front(),root};
        models[i]={original[i].header,1,0,&changes[i]};
    }
    const MmsMorphKeyBatchV1 batch{H<MmsMorphKeyBatchV1>(),0,2,0,models};
    auto& history=*plugins::NativeHistory(&app);
    const auto depth=history.UndoCount(),redo=history.RedoCount();
    const auto revision=app.SceneRevision();
    const auto verify=[&](bool applied){
        for(unsigned i=0;i<2;++i)
            VerifyMorphKeys(probe,original[i].header,applied?edited[i]:original[i].rows,app.SceneRevision());
        Require(!app.CameraMode()&&!app.SelectedModelSlot()&&history.UndoCount()==depth+unsigned(applied),
                "two expression edits preserve the active model and share one journal entry");
    };
    std::swap(models[0],models[1]);
    Require(SubmitMorphKeys(probe,batch)==MMS_E_ARGUMENT,"require increasing model slots for expressions");
    std::swap(models[0],models[1]);
    models[1].expected.object=owners[0].object;
    Require(SubmitMorphKeys(probe,batch)==MMS_E_STALE,"the inactive copy must match its own identity");
    models[1].expected=original[1].header;
    changes[1].before.weight+=.25f;
    Require(SubmitMorphKeys(probe,batch)==MMS_E_STALE&&app.SceneRevision()==revision&&history.RedoCount()==redo,
            "a stale second expression payload prevents the first model's write");
    verify(false);
    changes[1].before=original[1].rows.front();
    Require(!SubmitMorphKeys(probe,batch)&&!history.RedoCount()&&!history.LastPublicationRequiresPhysicsReset(),
            "a selection-only expression command should not reset physics");
    verify(true);
    for(unsigned command:{400u,401u,400u}){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
        Settle(app);
        verify(command==401);
        Require(history.RedoCount()==unsigned(command==400),"replay both expression selections together");
    }
    std::puts("Timeline DLL two-model morph key batch PASS");

    stage="two-model-mixed-morph";
    std::vector<float> weights[2],targets[2];
    MmsMorphWeightEditV1 local[2]{};
    MmsPoseModelEditV1 edits[2]{};
    const auto readWeights=[&](unsigned i){
        const auto& header=original[i].header;
        MmsLocalMorphViewV1 pose{H<MmsLocalMorphViewV1>(),owners[i].object};
        pose.modelSlot=i;
        std::vector<float> values(header.morphCount);
        Require(!probe.localMorphs(&pose,values.data(),header.morphCount)&&pose.modelSlot==i&&
                pose.poolGeneration==header.poolGeneration&&pose.morphCount==header.morphCount&&
                pose.sceneRevision==app.SceneRevision()&&pose.projectEpoch==header.projectEpoch&&
                pose.frame==header.frame,"read the current weights for the exact model and pool");
        return values;
    };
    for(unsigned i=0;i<2;++i){
        original[i]=ReadRegisteredMorphs(probe,owners[i].object);
        const auto& header=original[i].header;
        weights[i]=readWeights(i);
        targets[i]=weights[i];
        targets[i][0]=i?1.375f:-.25f;
        local[i]={0,weights[i][0],targets[i][0]};
        edited[i]=original[i].rows;
        edited[i].front().weight=i?-.375f:.625f;
        edited[i].front().selected^=1;
        changes[i]={original[i].rows.front(),edited[i].front()};
        models[i]={header,1,0,&changes[i]};
        edits[i]={header.object,0,header.poolGeneration,i,0,1,0,nullptr,&local[i]};
        edits[i].morphKeys=&models[i];
    }
    const auto& first=original[0].header;
    MmsPoseBatchV1 combined{H<MmsPoseBatchV1>(),first.projectEpoch,first.sceneRevision,0,first.frame,2,edits};
    combined.morphKeyCount=2;
    const auto checkBoth=[&](bool applied){
        verify(applied);
        for(unsigned i=0;i<2;++i){
            const auto actual=readWeights(i);
            const auto& expected=applied?targets[i]:weights[i];
            Require(!std::memcmp(actual.data(),expected.data(),expected.size()*sizeof(float)),
                    "explicit local weights take precedence over root sampling on both instances");
        }
        Require(history.RedoCount()==unsigned(!applied),"both model entries traverse one redo");
    };
    const auto send=[&](MmsResult expected,bool applied){
        const auto calls=probe.State().invokes;
        const auto before=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        const auto result=probe.poseBatch(&combined,DraftPlan::Submit);
        if(result!=expected)std::printf("Two-model mixed morph rc=%d expected=%d\n",result,expected);
        Require(result==expected&&probe.State().invokes==calls+1&&
                (applied?app.SceneRevision()!=before:(app.SceneRevision()==before&&app.state.sceneModified==dirty)),
                "one mixed command updates both models or leaves the scene untouched");
        checkBoth(applied);
    };
    models[1].expected.object=owners[0].object;
    send(MMS_E_STALE,false);
    models[1].expected=original[1].header;
    changes[1].before.weight+=.125f;
    send(MMS_E_STALE,false);
    changes[1].before=original[1].rows.front();
    local[1].before+=.25f;
    send(MMS_E_STALE,false);
    local[1].before=weights[1][0];
    send(MMS_OK,true);
    for(unsigned command:{400u,401u,400u}){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
        Settle(app);
        checkBoth(command==401);
    }
    for(unsigned i=0;i<2;++i){
        models[i].expected=ReadRegisteredMorphs(probe,owners[i].object).header;
        changes[i].after=changes[i].before;
        local[i].after=local[i].before;
    }
    combined.sceneRevision=models[0].expected.sceneRevision;
    send(MMS_OK,false);
    std::puts("Timeline DLL two-model mixed morph PASS");
}

void CheckMorphKeyCommands(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                           plugins::SharedHistory& history){
    stage="morph-key-batch";
    const auto source=ReadRegisteredMorphs(probe,owner.object);
    const auto& header=source.header;
    const auto& original=source.rows;
    Require(!app.CameraMode()&&!header.frame&&!header.modelSlot&&header.morphCount==6&&original.size()==9&&
            !original[0].slot&&original[0].next==6&&original[1].slot==6&&original[1].frame==7&&
            original[2].slot==7&&original[2].frame==12&&original[2].weight==.625f&&
            original[3].slot==8&&original[3].frame==17&&!original[3].next,
            "use the four stored expression keys on the PMX project's first track");
    const auto depth=history.UndoCount();
    auto edited=original;
    edited[1].weight=-.375f;
    edited[2].weight=1.625f;
    edited[2].selected^=1;
    MmsMorphKeyDeltaV1 changes[]{{original[1],edited[1]},{original[2],edited[2]}};
    MmsMorphKeyModelEditV1 model{header,2,0,changes};
    MmsMorphKeyBatchV1 batch{H<MmsMorphKeyBatchV1>(),0,1,0,&model};
    const auto verify=[&](const MorphKeys& expected,unsigned added){
        VerifyMorphKeys(probe,header,expected,app.SceneRevision());
        Require(history.UndoCount()==depth+added&&app.SelectedModelSlot()==header.modelSlot&&
                app.CurrentFrame()==header.frame,"one entry per expression command at a stable model and playhead");
    };
    const auto checkUnchanged=[&](MmsResult expected,const char* reason,const MorphKeys& keys,unsigned added){
        const auto revision=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        const auto redo=history.RedoCount();
        const auto result=SubmitMorphKeys(probe,batch);
        if(result!=expected)std::printf("Morph key input %s returned %d, expected %d\n",reason,result,expected);
        Require(result==expected,reason);
        verify(keys,added);
        Require(history.RedoCount()==redo&&app.SceneRevision()==revision&&app.state.sceneModified==dirty,
                "rejected and unchanged expression commands preserve dirty state, revision and redo");
    };
    const auto unchanged=[&](MmsResult expected,const char* reason){
        checkUnchanged(expected,reason,original,0);
    };
    const auto publish=[&](const MorphKeys& expected,unsigned added){
        const auto revision=app.SceneRevision();
        const auto status=SubmitMorphKeys(probe,batch);
        if(status)std::printf("Morph key batch rc=%d stage=%s\n",status,stage);
        Require(!status&&!history.RedoCount()&&app.SceneRevision()!=revision,
                "publish changed expression rows and discard the previous redo only on success");
        verify(expected,added);
    };
    const auto replay=[&](bool redo,const MorphKeys& expected,unsigned added){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(redo?401:400,BN_CLICKED),0);
        Settle(app);
        verify(expected,added);
    };
    const auto refresh=[&]{
        model.expected=ReadRegisteredMorphs(probe,owner.object).header;
    };
    Require(probe.morphKeyBatch(&batch,DraftPlan::Off)==MMS_E_BUSY,"require an invoked expression command");
    batch.source=1;
    unchanged(MMS_E_UNSUPPORTED,"reject a borrowed host command token");
    batch.source=0;
    batch.reserved=1;
    unchanged(MMS_E_ARGUMENT,"reject nonzero expression batch padding");
    batch.reserved=0;
    --model.expected.h.size;
    unchanged(MMS_E_ARGUMENT,"reject a truncated expression sample");
    for(auto* field:{&model.expected.object.generation,&model.expected.projectEpoch,
                     &model.expected.sceneRevision,&model.expected.poolGeneration}){
        model.expected=header;
        ++*field;
        unchanged(MMS_E_STALE,"reject another expression model, project, revision or pool");
    }
    model.expected=header;
    ++model.expected.frame;
    unchanged(MMS_E_STALE,"reject an expression sample from another playhead");
    model.expected=header;
    --model.expected.slotCount;
    unchanged(MMS_E_STALE,"reject an outdated occupied expression span");
    model.expected=header;
    std::swap(changes[0],changes[1]);
    unchanged(MMS_E_ARGUMENT,"require increasing expression slots");
    std::swap(changes[0],changes[1]);
    const auto second=changes[1];
    changes[1]=changes[0];
    unchanged(MMS_E_ARGUMENT,"reject duplicate expression slots");
    changes[1]=second;
    changes[1].before.weight+=.125f;
    unchanged(MMS_E_STALE,"reject a stale weight after a valid earlier row");
    changes[1]=second;
    changes[1].before.selected^=1;
    unchanged(MMS_E_STALE,"compare the original selection byte");
    changes[1]=second;
    changes[1].after.weight=std::numeric_limits<float>::infinity();
    unchanged(MMS_E_ARGUMENT,"reject nonfinite expression weights");
    changes[1]=second;
    changes[1].after.selected=0x81;
    unchanged(MMS_E_ARGUMENT,"forbid manufacturing a raw selection byte");
    changes[1]=second;
    changes[1].after.reserved[2]=1;
    unchanged(MMS_E_ARGUMENT,"reject edits to expression row padding");
    changes[1]=second;
    changes[1].after.previous=0;
    unchanged(MMS_E_ARGUMENT,"require a reciprocal predecessor even when zero is a valid root");
    changes[1]=second;
    changes[1].after.next=1;
    unchanged(MMS_E_ARGUMENT,"a stored expression chain cannot jump to a different root");
    changes[1]=second;
    changes[1].after.frame=original[1].frame;
    unchanged(MMS_E_ARGUMENT,"do not collapse two expression keys onto one frame");
    changes[1]=second;
    changes[1].after.morphIndex=1;
    unchanged(MMS_E_ARGUMENT,"a replacement must keep its track");
    changes[1]=second;
    changes[1].after.slot=original[3].slot;
    unchanged(MMS_E_ARGUMENT,"a replacement must keep its slot");
    changes[1]=second;
    publish(edited,1);
    replay(false,original,0);
    unchanged(MMS_E_STALE,"undo cannot reactivate a stale expression sample");
    refresh();
    for(auto& change:changes)change.after=change.before;
    unchanged(MMS_OK,"matching expression deltas form a no-op");
    Require(history.RedoCount()==1,"a matching no-op preserves the expression redo entry");
    replay(true,edited,1);
    replay(false,original,0);
    std::puts("Timeline DLL morph key payload PASS: exact bytes, atomic rejection, redo preservation");

    stage="morph-key-single";
    MmsRegisteredMorphKeyV1 missing{};
    missing.slot=UINT32_MAX;
    MmsMorphKeyDeltaV1 single{original[0],missing};
    model={header,1,0,&single};
    refresh();
    unchanged(MMS_E_ARGUMENT,"an expression root cannot be removed");
    single.after=original[0];
    single.after.frame=1;
    unchanged(MMS_E_ARGUMENT,"an expression root cannot move off frame zero");
    single={missing,original[2]};
    single.after.slot=header.capacity;
    unchanged(MMS_E_ARGUMENT,"an expression insertion must fit the published capacity");
    auto weighted=original;
    weighted[2].weight=.375f;
    single={original[2],weighted[2]};
    publish(weighted,1);
    replay(false,original,0);
    replay(true,weighted,1);
    replay(false,original,0);

    stage="morph-key-reorder";
    auto moved=original;
    std::swap(moved[1],moved[2]);
    moved[0].next=7;
    moved[1].previous=0;
    moved[1].next=6;
    moved[2].previous=7;
    moved[2].next=8;
    moved[2].frame=15;
    moved[3].previous=6;
    MmsMorphKeyDeltaV1 motion[]{{original[0],moved[0]},{original[1],moved[2]},
                                {original[2],moved[1]},{original[3],moved[3]}};
    model={header,4,0,motion};
    refresh();
    publish(moved,1);
    replay(false,original,0);
    replay(true,moved,1);
    replay(false,original,0);

    stage="morph-key-delete-insert";
    auto removed=original;
    removed.erase(removed.begin()+2);
    removed[1].next=8;
    removed[2].previous=6;
    MmsMorphKeyDeltaV1 erase[]{{original[1],removed[1]},{original[2],missing},{original[3],removed[2]}};
    model={header,3,0,erase};
    refresh();
    erase[1].after.frame=1;
    unchanged(MMS_E_ARGUMENT,"a removed expression row cannot carry a payload");
    erase[1].after=missing;
    publish(removed,1);
    replay(false,original,0);
    replay(true,removed,1);
    refresh();
    for(auto& delta:erase)std::swap(delta.before,delta.after);
    const auto rejectInsert=[&](const char* reason){
        checkUnchanged(MMS_E_ARGUMENT,reason,removed,1);
    };
    erase[1].before.selected=1;
    rejectInsert("an inserted expression row must have a clean absent side");
    erase[1].before=missing;
    erase[1].after.morphIndex=1;
    rejectInsert("an inserted expression row has to belong to its neighbours' track");
    erase[1].after=original[2];
    erase[2].after=erase[2].before;
    rejectInsert("an inserted expression row needs a reciprocal link from its successor");
    erase[2].after=original[3];
    publish(original,2);
    replay(false,removed,1);
    replay(true,original,2);
    replay(false,removed,1);
    replay(false,original,0);
    std::puts("Timeline DLL registered morph key batch PASS");
}
