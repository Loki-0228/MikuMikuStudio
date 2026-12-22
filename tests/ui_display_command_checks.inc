// Compare a caller-owned result with both the live editor and subsequent
// public reads. The extra row on each output detects overlong writes.
struct DisplayPreviewReply {
    MmsDisplayKeyPreviewV1 view{H<MmsDisplayKeyPreviewV1>(),UINT32_MAX,UINT32_MAX,0xa5};
    uint8_t ik[2]{0xa5,0xa5};
    MmsDisplayParentStateV1 parents[3]{{{-1,11},12,13},{{-2,21},22,23},{{-1,31},32,33}};

    bool SameState(const DisplayPreviewReply& other)const{
        return view.activeSlot==other.view.activeSlot&&view.visible==other.view.visible&&
               !std::memcmp(ik,other.ik,sizeof(ik))&&!std::memcmp(parents,other.parents,sizeof(parents));
    }
    void ExpectLive(const mdl::ModelRecord& model)const{
        Require(model.loadComplete==view.visible&&model.ikChainCount<2&&model.boneOrderCount<3,
                "display preview and live model have matching visibility and column bounds");
        if(model.ikChainCount)Require(ik[0]==model.ikChains[0].enabled,"preview preserves the live IK byte");
        const auto* order=static_cast<const mdl::BoneOrderEntry*>(model.boneOrderTable);
        for(unsigned i=0;i<model.boneOrderCount;++i)
            Require(order[i].linkedModel==parents[i].parent.modelIndex&&order[i].linkedBone==parents[i].parent.boneIndex&&
                    order[i].windowStart==parents[i].windowStart&&order[i].windowEnd==parents[i].windowEnd,
                    "preview and live parent pairs and continuous windows agree");
    }
    void Reject(const Probe& probe,const MmsDisplayKeyModelEditV1& input,MmsResult expected,
                uint8_t* bytes,uint32_t byteCount,MmsDisplayParentStateV1* pairs,uint32_t pairCount){
        const auto saved=*this;
        const auto rc=probe.previewDisplayKeys(&input,&view,bytes,byteCount,pairs,pairCount);
        if(rc!=expected)std::printf("Display preview rejected rc=%d expected=%d\n",rc,expected);
        Require(rc==expected&&SameState(saved)&&!std::memcmp(&view,&saved.view,sizeof(view)),
                "failed display preview preserves all output spans");
    }
    void Reject(const Probe& probe,const MmsDisplayKeyModelEditV1& input,MmsResult expected){
        Reject(probe,input,expected,ik,2,parents,3);
    }
};

DisplayPreviewReply PreviewDisplay(const Probe& probe,const MmsDisplayKeyModelEditV1& input){
    DisplayPreviewReply out;
    const auto& h=input.expected;
    const auto marker=out;
    Require(h.ikCount<2&&h.parentCount<3,"two-key preview fixture column bounds");
    const auto rc=probe.previewDisplayKeys(&input,&out.view,out.ik,2,out.parents,3);
    if(rc)std::printf("Display preview rc=%d count=%u IK=%u parents=%u\n",rc,input.count,h.ikCount,h.parentCount);
    const MmsDisplayKeyPreviewV1 header{H<MmsDisplayKeyPreviewV1>()};
    Require(!rc&&!std::memcmp(&out.view.h,&header.h,sizeof(header.h))&&
            !std::memcmp(out.view.reserved,header.reserved,sizeof(header.reserved))&&
            !std::memcmp(out.ik+h.ikCount,marker.ik+h.ikCount,2-h.ikCount)&&
            !std::memcmp(out.parents+h.parentCount,marker.parents+h.parentCount,
                         (3-h.parentCount)*sizeof(out.parents[0])),
            "display preview returns the exact contract and leaves spare output rows intact");
    return out;
}

// Run after the PMM comparisons. The plugin gets model identity, slot,
// signed parent indices, byte values and chain metadata from its own reads.
void CheckDisplayKeyCommands(MMDApp& app,bool readOnly){
    stage="display-key-command";
    const Probe probe;
    ModelMembers members;
    const auto owner=ReadMembers(probe,members);
    auto* history=plugins::NativeHistory(&app);
    Require(history&&!history->UndoCount()&&!history->RedoCount()&&!app.CameraMode(),
            "start display tests after reopening the comparison project");
    const auto read=[&]{
        DisplayReply sample(owner.object);
        Require(!probe.displayKeys(&sample.view,sample.rows,4,sample.ik,7,sample.parents,10)&&
                sample.view.projectEpoch==owner.projectEpoch&&sample.view.sceneRevision==app.SceneRevision()&&
                sample.view.frame==app.CurrentFrame()&&sample.view.modelSlot==owner.modelSlot&&
                sample.view.keyCount==2&&sample.view.parentCount==2&&sample.view.ikCount<=1&&
                !sample.rows[0].slot&&sample.rows[0].next==sample.rows[1].slot&&sample.rows[1].frame==60,
                "read both registered display keys and their columns through the DLL");
        return sample;
    };
    const auto verify=[&](DisplayReply expected,unsigned undo,unsigned redo){
        const auto sample=read();
        expected.view.sceneRevision=app.SceneRevision();
        Require(!std::memcmp(&sample.view,&expected.view,sizeof(sample.view))&&
                !std::memcmp(sample.rows,expected.rows,sizeof(sample.rows))&&
                !std::memcmp(sample.ik,expected.ik,sizeof(sample.ik))&&
                !std::memcmp(sample.parents,expected.parents,sizeof(sample.parents))&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "display keys, untouched columns, links, selection and shared history match");
    };
    const auto run=[&](bool withIk){
        auto before=read();
        Require(before.view.ikCount==unsigned(withIk)&&before.parents[3].modelIndex==-1,
                "the last parent column starts in inherit mode");
        auto after=before;
        MmsDisplayKeyDeltaV1 changes[3]{};
        unsigned count=0;
        if(withIk){
            auto& ik=changes[count++];
            ik.expected=before.rows[0];
            ik.field=MMS_DISPLAY_EDIT_IK;
            ik.before=before.ik[0];
            ik.after=after.ik[0]=1;
        }
        auto& visible=changes[count++];
        visible.expected=before.rows[1];
        visible.field=MMS_DISPLAY_EDIT_VISIBLE;
        visible.before=before.rows[1].visible;
        visible.after=after.rows[1].visible=uint8_t(!visible.before);
        auto& parent=changes[count++];
        parent.expected=before.rows[1];
        parent.field=MMS_DISPLAY_EDIT_PARENT;
        parent.index=1;
        parent.beforeParent=before.parents[3];
        parent.afterParent=after.parents[3]={-2,0};
        MmsDisplayKeyModelEditV1 model{before.view,count,0,changes};
        MmsDisplayKeyBatchV1 batch{H<MmsDisplayKeyBatchV1>(),0,1,0,&model};
        const auto& live=*mdl::Mdl(app.ModelSlot(owner.modelSlot));
        const auto dirtyBefore=app.state.sceneModified;
        const auto callsBefore=probe.State().invokes;
        const MmsDisplayKeyModelEditV1 empty{before.view};
        const auto baseline=PreviewDisplay(probe,empty);
        Require(before.view.frame>=0&&before.view.frame<60&&!baseline.view.activeSlot&&!baseline.view.flags,
                "empty preview reads the current root independently of the playback cursor");
        baseline.ExpectLive(live);
        DisplayPreviewReply denied;
        denied.Reject(probe,model,MMS_E_MEMORY,denied.ik,2,denied.parents,1);
        if(withIk){
            denied.Reject(probe,model,MMS_E_MEMORY,nullptr,0,denied.parents,2);
            denied.Reject(probe,model,MMS_E_ARGUMENT,reinterpret_cast<uint8_t*>(denied.parents),1,denied.parents,2);
            const auto previous=changes[0].after;
            denied.Reject(probe,model,MMS_E_ARGUMENT,&changes[0].after,1,denied.parents,2);
            Require(changes[0].after==previous,"overlap rejection preserves input deltas");
        }
        --denied.view.h.size;
        denied.Reject(probe,model,MMS_E_ARGUMENT);
        ++denied.view.h.size;
        auto obsolete=empty;
        ++obsolete.expected.projectEpoch;
        denied.Reject(probe,obsolete,MMS_E_STALE);
        obsolete=empty;
        ++obsolete.expected.poolGeneration;
        denied.Reject(probe,obsolete,MMS_E_STALE);
        // An off-frame visibility change is a real edit without a live change.
        MmsDisplayKeyModelEditV1 trial{before.view,1,0,&visible};
        const auto future=PreviewDisplay(probe,trial);
        Require(future.view.flags==MMS_DISPLAY_PREVIEW_CHANGED&&future.SameState(baseline),
                "changing a future visibility key does not change the current frame");
        MmsDisplayKeyDeltaV1 root{before.rows[0],MMS_DISPLAY_EDIT_VISIBLE};
        root.before=root.expected.visible;
        trial.changes=&root;
        constexpr unsigned samples=512;
        DisplayPreviewReply repeated;
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned n=0;n<samples;++n){
            root.after=n%2?root.before:uint8_t(!root.before);
            const auto visibleNow=baseline.view.visible==root.before?root.after:baseline.view.visible;
            const auto expectedFlags=(root.before!=root.after?MMS_DISPLAY_PREVIEW_CHANGED:0u)|
                (visibleNow!=baseline.view.visible?MMS_DISPLAY_PREVIEW_LIVE_CHANGED:0u);
            if(probe.previewDisplayKeys(&trial,&repeated.view,withIk?repeated.ik:nullptr,before.view.ikCount,
                                        repeated.parents,before.view.parentCount)||
               repeated.view.activeSlot||repeated.view.visible!=visibleNow||repeated.view.flags!=expectedFlags)
                Require(false,"successive preview samples use the baseline and the latest input");
        }
        const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
        Require(repeated.SameState(baseline)&&PreviewDisplay(probe,empty).SameState(baseline),
                "discarding a preview restores the unmodified sample");
        const auto proposed=PreviewDisplay(probe,model);
        Require(proposed.view.flags==(MMS_DISPLAY_PREVIEW_CHANGED|
                    (proposed.SameState(baseline)?0u:MMS_DISPLAY_PREVIEW_LIVE_CHANGED))&&
                (!withIk||proposed.ik[0]==1)&&!proposed.view.activeSlot&&
                app.SceneRevision()==before.view.sceneRevision&&app.state.sceneModified==dirtyBefore&&
                probe.State().invokes==callsBefore,"preview computes live changes without publication or command invocation");
        baseline.ExpectLive(live);
        verify(before,0,0);
        std::printf("Timeline DLL display preview PASS: %u fields, %u samples, %.1f ns/sample, readOnly=%u\n",
                    count,samples,ns/samples,unsigned(readOnly));
        const auto submit=[&](MmsResult expected,const char* why){
            const auto calls=probe.State().invokes;
            const auto rc=probe.displayKeyBatch(&batch,DraftPlan::Submit);
            if(rc!=expected)std::printf("Display command %s rc=%d expected=%d IK=%d\n",why,rc,expected,int(withIk));
            Require(rc==expected&&probe.State().invokes==calls+1,why);
        };
        const auto unchanged=[&](MmsResult expected,const char* why,unsigned redo=0){
            const auto revision=app.SceneRevision();
            const auto dirty=app.state.sceneModified;
            submit(expected,why);
            Require(app.SceneRevision()==revision&&app.state.sceneModified==dirty,
                    "rejected and unchanged display writes leave the project untouched");
            verify(before,0,redo);
        };
        if(readOnly){
            unchanged(MMS_E_UNSUPPORTED,"pose.read cannot edit an existing display key");
            std::puts("Timeline DLL read-only display command PASS");
            return;
        }
        Require(probe.displayKeyBatch(&batch,DraftPlan::Off)==MMS_E_BUSY,"display keys require an invoked command");
        ++model.expected.poolGeneration;
        unchanged(MMS_E_STALE,"reject a replaced display pool");
        --model.expected.poolGeneration;
        ++parent.beforeParent.boneIndex;
        denied.Reject(probe,model,MMS_E_STALE);
        unchanged(MMS_E_STALE,"reject an outdated final parent without publishing earlier fields");
        --parent.beforeParent.boneIndex;
        parent.afterParent.modelIndex=-3;
        denied.Reject(probe,model,MMS_E_ARGUMENT);
        unchanged(MMS_E_ARGUMENT,"reject unknown parent modes");
        parent.afterParent.modelIndex=-2;
        parent.index=before.view.parentCount;
        unchanged(MMS_E_ARGUMENT,"reject a column beyond the parent array");
        parent.index=1;
        visible.after=2;
        denied.Reject(probe,model,MMS_E_ARGUMENT);
        unchanged(MMS_E_ARGUMENT,"reject non-boolean display edits");
        visible.after=after.rows[1].visible;
        if(withIk){
            ++changes[0].before;
            unchanged(MMS_E_STALE,"compare the exact IK byte");
            --changes[0].before;
        }
        submit(MMS_OK,"commit all display fields as one command");
        Require(app.SceneRevision()!=before.view.sceneRevision,"display edits publish a scene revision");
        verify(after,1,0);
        proposed.ExpectLive(live);
        const auto published=PreviewDisplay(probe,{read().view});
        Require(!published.view.flags&&published.SameState(proposed),
                "a fresh read after command publication matches the final preview");
        denied.Reject(probe,model,MMS_E_STALE);
        submit(MMS_E_STALE,"a committed display command expires its sample");
        verify(after,1,0);
        const auto replay=[&](bool redo){
            SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(redo?401:400,BN_CLICKED),0);
            Settle(app);
            verify(redo?after:before,unsigned(redo),unsigned(!redo));
        };
        replay(false);
        model.expected=read().view;
        visible.after=visible.before;
        parent.afterParent=parent.beforeParent;
        if(withIk)changes[0].after=changes[0].before;
        const auto noChange=PreviewDisplay(probe,model);
        Require(!noChange.view.flags&&noChange.SameState(baseline)&&history->RedoCount()==1,
                "a no-op preview after undo preserves the redo branch");
        unchanged(MMS_OK,"no-op display edit preserves redo",1);
        replay(true);
        replay(false);
        Require(!history->Reset(),"release the isolated display command history");
        verify(before,0,0);
        std::printf("Timeline DLL display command PASS: %u fields, undo, no-op, redo, restore\n",count);
    };
    run(false);
    if(readOnly)return;
    // The archived input has zero IK chains. Test the same two reachable
    // keys with an isolated IK column, restored before the host tears down.
    const auto initial=read();
    auto& model=*mdl::Mdl(app.ModelSlot(owner.modelSlot));
    auto& root=model.displayKeys[initial.rows[0].slot];
    auto& tail=model.displayKeys[initial.rows[1].slot];
    Require(!model.ikChainCount&&model.boneCount>=3,"install a temporary IK fixture on the loaded PMM");
    mdl::IkChain chain{};
    uint16_t link=1;
    chain.boneIndex=2;chain.targetBone=0;chain.links=&link;chain.linkCount=1;
    uint8_t rootIk=0,tailIk=0x81;
    struct RestoreIk {
        mdl::ModelRecord& model;
        mdl::DisplayKey& root;
        mdl::DisplayKey& tail;
        mdl::IkChain* chains=model.ikChains;
        uint8_t* first=root.ikStates;
        uint8_t* last=tail.ikStates;
        ~RestoreIk(){
            model.ikChains=chains;model.ikChainCount=0;
            root.ikStates=first;tail.ikStates=last;
        }
    };
    {
        RestoreIk restore{model,root,tail};
        model.ikChains=&chain;model.ikChainCount=1;
        root.ikStates=&rootIk;tail.ikStates=&tailIk;
        run(true);
    }
    verify(initial,0,0);
}

void CheckTwoModelDisplayCommands(MMDApp& app,const Probe& probe,const MmsBoneKeySetV1 (&owners)[2]){
    stage="two-model-display-command";
    auto& history=*plugins::NativeHistory(&app);
    const auto depth=history.UndoCount(),redo=history.RedoCount();
    const auto revision=app.SceneRevision();
    const auto read=[&](unsigned slot){
        DisplayReply sample(owners[slot].object);
        Require(!probe.displayKeys(&sample.view,sample.rows,4,sample.ik,7,sample.parents,10)&&
                sample.view.modelSlot==slot&&sample.view.sceneRevision==app.SceneRevision()&&
                sample.view.keyCount==1&&sample.view.parentCount&&!sample.rows[0].slot&&
                (sample.rows[0].flags&MMS_DISPLAY_KEY_HAS_PARENTS),
                "read the registered root key on each model");
        return sample;
    };
    DisplayReply before[]={read(0),read(1)};
    Require(before[0].parents[0].modelIndex==-1,"model root inherits before binding");
    MmsLocalPoseViewV1 view{H<MmsLocalPoseViewV1>(),owners[1].object};
    view.modelSlot=1;
    MmsLocalBonePoseV1 pose{};
    MmsId bone{};
    Require(!probe.localBones(&view,&pose,1,0,&bone)&&(bone.lo||bone.hi),
            "resolve the inactive model's target bone through the pose service");
    MmsDisplayKeyDeltaV1 parent{before[0].rows[0],MMS_DISPLAY_EDIT_PARENT};
    parent.beforeParent=before[0].parents[0];parent.afterParent={1,0};
    parent.afterObject=owners[1].object;parent.afterBone=bone;
    MmsDisplayKeyDeltaV1 visibility{before[1].rows[0],MMS_DISPLAY_EDIT_VISIBLE};
    visibility.before=before[1].rows[0].visible;visibility.after=uint8_t(!visibility.before);
    MmsDisplayKeyModelEditV1 models[]={{before[0].view,1,0,&parent},{before[1].view,1,0,&visibility}};
    MmsDisplayKeyBatchV1 batch{H<MmsDisplayKeyBatchV1>(),0,2,0,models};
    const auto verify=[&](bool applied){
        for(unsigned i=0;i<2;++i){
            auto expected=before[i];
            if(applied&&i==0)expected.parents[0]=parent.afterParent;
            if(applied&&i==1)expected.rows[0].visible=visibility.after;
            const auto sample=read(i);
            expected.view.sceneRevision=app.SceneRevision();
            Require(!std::memcmp(&expected.view,&sample.view,sizeof(expected.view))&&
                    !std::memcmp(expected.rows,sample.rows,sizeof(expected.rows))&&
                    !std::memcmp(expected.ik,sample.ik,sizeof(expected.ik))&&
                    !std::memcmp(expected.parents,sample.parents,sizeof(expected.parents)),
                    "both display roots and untouched columns reflect the same commit");
        }
        Require(!app.SelectedModelSlot()&&history.UndoCount()==depth+unsigned(applied),
                "a display command preserves the active model and shares one undo");
    };
    const auto stale=[&]{
        Require(probe.displayKeyBatch(&batch,DraftPlan::Submit)==MMS_E_STALE&&
                app.SceneRevision()==revision&&history.RedoCount()==redo,
                "a stale column or binding rejects both models before publication");
        verify(false);
    };
    ++parent.afterObject.generation;stale();--parent.afterObject.generation;
    parent.afterBone.lo^=1;stale();parent.afterBone=bone;
    visibility.before^=1;stale();visibility.before^=1;
    Require(probe.displayKeyBatch(&batch,DraftPlan::Submit)==MMS_OK&&!history.RedoCount(),
            "bind the root to a stable bone while editing another model");
    verify(true);
    for(unsigned command:{400u,401u,400u}){
        SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
        Settle(app);
        verify(command==401);
    }
    std::puts("Timeline DLL two-model display command PASS");
}
