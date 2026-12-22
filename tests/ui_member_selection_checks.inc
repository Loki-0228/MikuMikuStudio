// Exercises direct commands through the ordinary probe DLL. The host checks
// the editor's marks independently, including empty and hidden tracks.
using ModelMembers=std::vector<MmsModelMemberV1>;

MmsModelSelectionV1 ReadMembers(const Probe& probe,ModelMembers& result){
    MmsModelSelectionV1 view{H<MmsModelSelectionV1>()};
    const auto rc=probe.membersRead(&view,nullptr,0);
    if(rc)std::printf("Model member read rc=%d\n",rc);
    Require(rc==MMS_OK&&view.selectionRevision&&view.projectEpoch,"read model membership header");
    result.resize(view.memberCount);
    MmsModelSelectionV1 full{H<MmsModelSelectionV1>()};
    Require(!probe.membersRead(&full,result.empty()?nullptr:result.data(),view.memberCount)&&
            !std::memcmp(&full,&view,sizeof(view)),"consistent model selection count and data");
    return full;
}
struct MemberNotifications {
    const Probe& probe;
    unsigned delivered=0;
    void Changed(){
        const auto end=GetTickCount64()+1200;
        ++delivered;
        MmsResult r;
        do{
            PumpOwn();
            r=probe.membersCheck(delivered,nullptr,nullptr);
            if(r!=MMS_E_BUSY)break;
            MsgWaitForMultipleObjectsEx(0,nullptr,16,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }while(GetTickCount64()<end);
        if(r)std::printf("Member subscription expected=%u rc=%d\n",delivered,r);
        Require(!r,"deliver a single settled membership notification");
        ModelMembers live;
        const auto now=ReadMembers(probe,live);
        Require(!probe.membersCheck(delivered,&now,live.data()),"event snapshot equals the committed membership");
    }
    void Silent() const {
        PumpOwn();
        Require(!probe.membersCheck(delivered,nullptr,nullptr),"no spurious member event");
    }
    void Start(){
        Require(!probe.membersListen(1)&&!probe.membersCheck(0,nullptr,nullptr),
                "subscribe for asynchronous model selection only");
        Changed();
    }
    void Stop() const {
        Require(!probe.membersListen(0),"unsubscribe from model selection and retire the handle");
        Silent();
    }
};

void CheckMemberAccess(MMDApp& app,const Probe& probe,CurveAccess access){
    Require(app.CameraMode()!=0,"access fixture starts outside model mode");
    if(access==CurveAccess::Settings){
        MmsBoneEditsV1 edits{H<MmsBoneEditsV1>()};
        const auto saved=edits;
        Require(probe.boneEdits(&edits,nullptr,0)==MMS_E_UNSUPPORTED&&!std::memcmp(&saved,&edits,sizeof(edits)),
                "key rights cannot reveal bone edit flags");
        MmsModelMarksV1 marks{H<MmsModelMarksV1>()};
        const auto sentinel=marks;
        Require(probe.modelMarks(&marks,nullptr,0)==MMS_E_UNSUPPORTED&&!std::memcmp(&sentinel,&marks,sizeof(marks)),
                "timeline rights alone do not reveal model marks");
        MmsModelSelectionV1 denied{H<MmsModelSelectionV1>()};
        denied.memberCount=43;
        const auto before=denied;
        Require(probe.membersRead(&denied,nullptr,0)==MMS_E_UNSUPPORTED&&!std::memcmp(&before,&denied,sizeof(before))&&
                probe.membersListen(1)==MMS_E_UNSUPPORTED,"key access grants neither model marks nor their event");
        return;
    }
    ModelMembers marks;
    const auto empty=ReadMembers(probe,marks);
    Require(!empty.rowsRevision&&!empty.object.id.lo&&!empty.object.id.hi&&!empty.object.generation&&
            empty.modelSlot==UINT32_MAX&&marks.empty(),"camera mode has no model or member marks");
    MemberNotifications events{probe};
    events.Start();
    const auto invokes=probe.State().invokes;
    Require(probe.membersChoose(&empty,MMS_SELECTION_CLEAR,nullptr,0,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
            probe.State().invokes==invokes+1,"membership editing requires both capabilities");
    events.Silent();
    if(access!=CurveAccess::NoInput)events.Stop();
    // NoInput keeps its event active across project reset and plugin stop.
}

MmsModelMarksV1 CheckModelMarks(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& source){
    const auto& model=*mdl::Mdl(app.ModelSlot(source.modelSlot));
    CheckLocalPoseRead(app,probe,source);
    MmsBoneEditsV1 edits{H<MmsBoneEditsV1>(),source.object};
    edits.modelSlot=UINT32_MAX;
    std::vector<uint8_t> dirty(model.boneCount+1,0xa7);
    Require(!probe.boneEdits(&edits,dirty.data(),model.boneCount)&&edits.modelSlot==source.modelSlot&&
            edits.frame==app.CurrentFrame()&&edits.projectEpoch==source.projectEpoch&&
            edits.sceneRevision==app.SceneRevision()&&edits.boneCount==model.boneCount&&
            edits.available==uint32_t(model.boneCount&&model.bonePhysicsState)&&
            (!edits.available||!std::memcmp(model.bonePhysicsState,dirty.data(),model.boneCount))&&dirty.back()==0xa7,
            "bone edit flags belong to this instance even when it is inactive");
    MmsModelMarksV1 query{H<MmsModelMarksV1>(),source.object};
    query.modelSlot=UINT32_MAX;
    auto header=query;
    Require(!probe.modelMarks(&header,nullptr,0)&&header.projectEpoch==source.projectEpoch&&
            header.modelSlot==source.modelSlot&&header.sceneRevision==app.SceneRevision()&&
            header.boneCount==model.boneCount&&header.morphCount==model.morphCount&&
            !std::memcmp(&source.object,&header.object,sizeof(header.object)),
            "resolve a live object to its current slot independently of the active editor");
    std::vector<uint8_t> buffer(header.boneCount+1,0xa7);
    query.modelSlot=source.modelSlot;
    auto full=query;
    Require(!probe.modelMarks(&full,buffer.data(),header.boneCount)&&!std::memcmp(&full,&header,sizeof(full))&&
            full.activeBone==(model.selectedBone>=0&&uint32_t(model.selectedBone)<model.boneCount&&
                             model.boneSelection[model.selectedBone]?model.selectedBone:-1)&&
            full.displayMark==model.displayKeyframesPresent&&
            !std::memcmp(full.morphPanel,model.selectedMorphs,sizeof(full.morphPanel))&&
            !std::memcmp(buffer.data(),model.boneSelection,header.boneCount)&&buffer.back()==0xa7,
            "exact per-model mark bytes, panel and active bone on the owner thread");
    const auto before=buffer;
    if(header.boneCount){
        auto shortRead=query;
        const auto r=probe.modelMarks(&shortRead,buffer.data(),header.boneCount-1);
        Require(shortRead.boneCount==header.boneCount,"short read gives the required bone count");
        shortRead.boneCount=query.boneCount;
        Require(r==MMS_E_MEMORY&&!std::memcmp(&query,&shortRead,sizeof(query))&&buffer==before,
                "short mark buffer preserves payload and remaining metadata");
    }
    for(bool generation:{true,false}){
        auto stale=query;
        if(generation)++stale.object.generation;
        else stale.modelSlot=(stale.modelSlot+1)%255;
        const auto expected=stale;
        MmsBoneEditsV1 retired{H<MmsBoneEditsV1>(),stale.object};
        retired.modelSlot=stale.modelSlot;
        const auto oldHeader=retired;
        const auto oldBytes=dirty;
        Require(probe.boneEdits(&retired,dirty.data(),model.boneCount)==MMS_E_STALE&&dirty==oldBytes&&
                !std::memcmp(&retired,&oldHeader,sizeof(retired)),"refuse stale edit flag owners and incorrect slots");
        Require(probe.modelMarks(&stale,buffer.data(),header.boneCount)==MMS_E_STALE&&
                !std::memcmp(&expected,&stale,sizeof(expected))&&buffer==before,
                "wrong slot and stale identity must not leak another model's marks");
    }
    return full;
}

void CheckModelMembers(MMDApp& app,const Probe& probe,uint32_t bone,bool mixed){
    stage="model-members";
    Require(probe.membersWorker()==MMS_OK,"worker cannot query or stage model selection");
    auto& model=*mdl::Mdl(app.SelectedModel());
    ModelMembers previous;
    const auto start=ReadMembers(probe,previous);
    CheckModelMarks(app,probe,start);
    MmsModelTracksV1 page{H<MmsModelTracksV1>()};
    Require(!probe.modelTracks(&page,nullptr,0,nullptr,0)&&page.rowsRevision&&
            page.rowsRevision==start.rowsRevision&&page.view.modelSlot==start.modelSlot&&
            !std::memcmp(&page.object,&start.object,sizeof(page.object)),"model and tracks have the same source identity");
    std::vector<MmsModelTrackV1> rows(page.count);
    Require(!probe.modelTracks(&page,rows.data(),page.count,nullptr,0),"resolve all model references");
    ModelMembers faces;
    for(uint32_t i=page.groupCount;i<page.count;++i)
        if(rows[i].kind==MMS_TIMELINE_MORPH)faces.push_back({rows[i].kind,rows[i].index,i});
    Require(faces.size()==(mixed?3u:1u)&&faces.size()==mdl::FacialFrameCount(model),"all morph occurrences are exposed");
    const MmsModelMemberV1 display{MMS_TIMELINE_DISPLAY,UINT32_MAX,UINT32_MAX};
    const MmsModelMemberV1 movable{MMS_TIMELINE_BONE,bone,UINT32_MAX};
    const MmsModelMemberV1 sameMorph{MMS_TIMELINE_MORPH,faces.front().index,UINT32_MAX};
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"membership uses the normal history owner");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    decltype(model.selectedMorphs) targets{};
    std::memcpy(targets,model.selectedMorphs,sizeof(targets));
    SelectedTimelineKeys keys;
    const auto timeline=ReadTimelineSelection(app,probe,&keys);
    SelectionNotifications keyEvents{app,probe};
    MemberNotifications events{probe};
    keyEvents.Start();
    events.Start();
    const auto expect=[&](const ModelMembers& expected){
        ModelMembers marks;
        const auto live=ReadMembers(probe,marks);
        Require(marks.size()==expected.size()&&live.rowsRevision==page.rowsRevision&&
                !std::memcmp(&live.object,&page.object,sizeof(page.object)),"member count, geometry and owner");
        const auto contains=[&](const auto& item){
            return std::count_if(marks.begin(),marks.end(),[&](const auto& m){
                return !std::memcmp(&m,&item,sizeof(m));})==1;
        };
        for(const auto& m:expected)Require(contains(m),"read back one exact member");
        for(uint32_t i=0;i<model.boneCount;++i)
            Require(bool(model.boneSelection[i])==contains(MmsModelMemberV1{MMS_TIMELINE_BONE,i,UINT32_MAX}),
                    "selected bone matches the business target, including hidden bones");
        for(uint32_t i=0;i<faces.size();++i)
            Require(bool(model.displayFrames[i].selected)==contains(faces[i]),"per-reference expression mark");
        Require(bool(model.displayKeyframesPresent)==contains(display)&&
                !std::memcmp(targets,model.selectedMorphs,sizeof(targets)),"independent display mark and stable panel targets");
        return live;
    };
    const auto submit=[&](const MmsModelSelectionV1& source,uint32_t op,const ModelMembers& items,
                          MmsResult wanted=MMS_OK,DraftPlan plan=DraftPlan::Submit){
        const auto calls=probe.State().invokes;
        const auto prior=app.MessageSeen();
        app.MessageSeen()=0;
        const auto rc=probe.membersChoose(&source,op,items.empty()?nullptr:items.data(),uint32_t(items.size()),plan);
        const auto evaluation=app.MessageSeen();
        app.MessageSeen()=prior;
        if(rc!=wanted||evaluation)std::printf("Member op=%u count=%zu rc=%d expected=%d eval=%u\n",
                                                op,items.size(),rc,wanted,unsigned(evaluation));
        Require(rc==wanted&&!evaluation&&probe.State().invokes==calls+unsigned(plan!=DraftPlan::Off),
                "only an authorized command may publish a member change without evaluation");
        Require(!probe.membersCheck(events.delivered,nullptr,nullptr),"no member notification inside a command");
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&scene==app.SceneRevision()&&
                generation==app.SceneGeneration()&&dirty==app.state.sceneModified&&frame==app.CurrentFrame()&&
                !GetCapture(),"member selection preserves history, playhead, project and capture");
    };
    submit(start,MMS_SELECTION_CLEAR,{},MMS_E_NOT_READY,DraftPlan::Off);
    submit(start,MMS_SELECTION_CLEAR,{},MMS_E_CANCELLED,DraftPlan::FailAfterSubmit);
    submit(start,MMS_SELECTION_ADD,{movable,movable},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_ACTIVATE_MORPH,{display},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_ACTIVATE_MORPH,{},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_ACTIVATE_MORPH,{movable,faces.front()},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_SET_MORPH_PANEL,{faces.front()},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_SET_MORPH_PANEL,{movable},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_SET_MORPH_PANEL,{sameMorph,sameMorph},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_SET_MORPH_PANEL,{{MMS_TIMELINE_MORPH,model.morphCount,UINT32_MAX}},MMS_E_NOT_FOUND);
    submit(start,MMS_SELECTION_REPLACE,{sameMorph,faces.front()},MMS_E_ARGUMENT);
    submit(start,MMS_SELECTION_REPLACE,{display,{MMS_TIMELINE_BONE,model.boneCount,UINT32_MAX}},MMS_E_NOT_FOUND);
    auto stale=start;
    ++stale.object.generation;
    submit(stale,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    stale=start;
    ++stale.rowsRevision;
    submit(stale,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    Require(expect(previous).selectionRevision==start.selectionRevision,"failed commands leave all members untouched");
    events.Silent();
    submit(start,MMS_SELECTION_CLEAR,{});
    const auto empty=expect({});
    if(!previous.empty())events.Changed();else events.Silent();
    submit(empty,MMS_SELECTION_REPLACE,{},MMS_OK,DraftPlan::Select);
    const auto all=expect(faces);
    events.Changed();
    submit(empty,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    submit(all,MMS_SELECTION_REPLACE,{},MMS_OK,DraftPlan::Select);
    events.Silent();
    submit(all,MMS_SELECTION_ADD,{display,movable});
    auto combined=faces;
    combined.push_back(display);
    combined.push_back(movable);
    const auto added=expect(combined);
    events.Changed();
    std::vector<MmsModelMemberV1> shortBuffer(combined.size(),{7,8,9});
    const auto original=shortBuffer;
    MmsModelSelectionV1 shortHeader{H<MmsModelSelectionV1>()};
    auto required=shortHeader;
    required.memberCount=added.memberCount;
    Require(probe.membersRead(&shortHeader,shortBuffer.data(),added.memberCount-1)==MMS_E_MEMORY&&
            !std::memcmp(&shortHeader,&required,sizeof(required))&&
            !std::memcmp(shortBuffer.data(),original.data(),original.size()*sizeof(original[0])),
            "only the count is written on a short membership read");
    submit(added,MMS_SELECTION_REMOVE,{faces.front()});
    combined.erase(combined.begin());
    auto partial=expect(combined);
    events.Changed();
    if(mixed){
        Require(faces[0].index==faces[2].index&&rows[faces[0].track].group!=rows[faces[2].track].group,
                "one expression appears in two source groups");
        submit(partial,MMS_SELECTION_REMOVE,{sameMorph});
        partial=expect({faces[1],display,movable});
        events.Changed();
        const MmsModelMemberV1 hidden{MMS_TIMELINE_BONE,3,UINT32_MAX};
        submit(partial,MMS_SELECTION_REPLACE,{hidden,sameMorph});
        partial=expect({hidden,faces[0],faces[2]});
        events.Changed();
    }
    submit(partial,previous.empty()?MMS_SELECTION_CLEAR:MMS_SELECTION_REPLACE,previous);
    expect(previous);
    events.Changed();
    keyEvents.Silent();
    Require(ExpectTimelineKeys(app,probe,keys).selectionRevision==timeline.selectionRevision,
            "membership leaves keyframe selection and its revision unchanged");
    keyEvents.Stop();
    events.Stop();
    std::puts("Timeline DLL member selection PASS: replace, add, remove, clear, callback rollback, events and isolation");
}

void CheckReferenceMembers(MMDApp& app,const Probe& probe){
    stage="reference-member-selection";
    const auto* model=mdl::Mdl(app.SelectedModel());
    MmsModelTracksV1 page{H<MmsModelTracksV1>()};
    Require(!probe.modelTracks(&page,nullptr,0,nullptr,0)&&page.count==57&&page.groupCount==29&&
            mdl::FacialFrameCount(*model)==2,"use the original mixed-group comparison model");
    std::vector<MmsModelTrackV1> rows(page.count);
    Require(!probe.modelTracks(&page,rows.data(),page.count,nullptr,0),"read ordinary model track identities");
    const auto member=[&](uint32_t n){
        const auto i=page.groupCount+n;
        const auto& item=rows[i];
        return MmsModelMemberV1{item.kind,item.index,item.kind==MMS_TIMELINE_MORPH?i:UINT32_MAX};
    };
    Require(member(0).index==1&&member(1).index==2&&member(2).kind==MMS_TIMELINE_BONE&&
            member(2).index==member(3).index,"reference model has two expressions and a repeated bone");
    const auto combo=GetDlgItem(app.MainWindow(),panel::kMorphCombo3);
    const auto edit=GetDlgItem(app.MainWindow(),panel::kMorphEdit3);
    Require(combo&&edit&&model->boneCount==4&&member(2).index==1&&member(4).index==2,
            "match the sampled panel, repeated bone and secondary bone");
    int expectedFocus=1;
    const auto observe=[&](const char* label,const MmsModelSelectionV1& view){
        const auto sample=CheckModelMarks(app,probe,view);
        const auto* b=model->boneSelection;
        const auto* p=sample.morphPanel;
        const auto idx=SendMessageW(combo,CB_GETCURSEL,0,0);
        const auto target=idx<0?-1:int(SendMessageW(combo,CB_GETITEMDATA,idx,0));
        std::printf("MODEL_MARK %s %d %d %u %u %u %u %u %d %d %d %d %u %u %d\n",
            label,sample.focusedBone,sample.activeBone,unsigned(b[0]),unsigned(b[1]),unsigned(b[2]),unsigned(b[3]),
            sample.displayMark,p[0],p[1],p[2],p[3],unsigned(model->displayFrames[0].selected),
            unsigned(model->displayFrames[1].selected),target);
        Require(target==p[3],"model and visible expression panel agree at callback return");
        Require(sample.focusedBone==expectedFocus&&sample.activeBone==(b[expectedFocus]?expectedFocus:-1),
                "a remembered bone survives deselection without becoming editable");
    };
    ModelMembers active;
    const auto select=[&](const char* label,MmsModelMemberV1 item){
        const auto source=ReadMembers(probe,active);
        Require(!probe.membersChoose(&source,MMS_SELECTION_REPLACE,&item,1,DraftPlan::Submit),
                "select a bone or the display track");
        const auto after=ReadMembers(probe,active);
        Require(active.size()==1&&!std::memcmp(&item,active.data(),sizeof(item)),"read an individual target");
        if(item.kind==MMS_TIMELINE_BONE)expectedFocus=int(item.index);
        observe(label,after);
    };
    // Match the bone selected in the original PMM before replaying the list operations.
    select("setup",member(2));
    {
        const auto source=ReadMembers(probe,active);
        const auto original=CheckModelMarks(app,probe,source);
        const auto item=member(0);
        Require(probe.membersChoose(&source,MMS_SELECTION_ACTIVATE_MORPH,&item,1,DraftPlan::FailAfterSubmit)
                    ==MMS_E_CANCELLED,"an aborted command cannot switch the panel");
        SendMessageW(edit,EM_SETMODIFY,TRUE,0);
        const auto rc=probe.membersChoose(&source,MMS_SELECTION_ACTIVATE_MORPH,&item,1,DraftPlan::Submit);
        const auto modified=SendMessageW(edit,EM_GETMODIFY,0,0);
        SendMessageW(edit,EM_SETMODIFY,FALSE,0);
        const auto retained=CheckModelMarks(app,probe,source);
        Require(rc==MMS_E_BUSY&&modified&&!std::memcmp(&original,&retained,sizeof(retained))&&
                source.selectionRevision==ReadMembers(probe,active).selectionRevision,
                "reject redirection of an unfinished expression edit without changing the target");
    }
    const auto choose=[&](const char* label,int entry,bool first,bool second){
        ModelMembers selected;
        const auto view=ReadMembers(probe,selected);
        const auto target=entry<0?MmsModelMemberV1{}:member(uint32_t(entry));
        const auto op=target.kind==MMS_TIMELINE_MORPH?MMS_SELECTION_ACTIVATE_MORPH:MMS_SELECTION_REPLACE;
        Require(!probe.membersChoose(&view,op,entry<0?nullptr:&target,entry<0?0u:1u,
                                     entry<0?DraftPlan::Select:DraftPlan::Submit),"select by reference identity");
        const auto after=ReadMembers(probe,selected);
        const auto& refs=model->displayFrames;
        std::printf("Timeline DLL reference mark %s %u %u\n",label,unsigned(refs[0].selected),unsigned(refs[1].selected));
        observe(label,after);
        Require(after.rowsRevision==page.rowsRevision && bool(refs[0].selected)==first &&
                bool(refs[1].selected)==second && selected.size()==(entry<0?2u:1u) &&
                (entry<0?std::all_of(selected.begin(),selected.end(),[](auto k){return k.kind==MMS_TIMELINE_MORPH;})
                        :!std::memcmp(&target,selected.data(),sizeof(target))),"read the same native and DLL marks");
    };
    choose("morph1",0,true,false);
    choose("morph2",1,false,true);
    choose("bone1",2,false,false);
    choose("morph1-return",0,true,false);
    choose("bone1-repeat",3,false,false);
    choose("facial",-1,true,true);
    choose("facial-again",-1,true,true);
    const MmsModelMemberV1 display{MMS_TIMELINE_DISPLAY,UINT32_MAX,UINT32_MAX};
    select("display",display);
    select("root",{MMS_TIMELINE_BONE,0,UINT32_MAX});
    select("display-again",display);
    select("bone2",member(4));
    choose("morph2-control",1,false,true);
    select("display-return",display);
    const auto restore=ReadMembers(probe,active);
    Require(!probe.membersChoose(&restore,MMS_SELECTION_REPLACE,nullptr,0,DraftPlan::Select),
            "restore the two selected references for the stationary read benchmark");
    const auto before=ReadMembers(probe,active);
    const auto start=std::chrono::steady_clock::now();
    constexpr uint32_t count=1024;
    for(uint32_t i=0;i<count;++i){
        MmsModelSelectionV1 read{H<MmsModelSelectionV1>()};
        Require(!probe.membersRead(&read,active.data(),before.memberCount)&&
                !std::memcmp(&before,&read,sizeof(read)),"stationary list reads preserve the write token");
    }
    const auto elapsed=std::chrono::steady_clock::now()-start;
    std::printf("Timeline DLL reference reads: %u reads, %u tracks, %u marks, %.3f us/read\n",
                count,page.count,before.memberCount,std::chrono::duration<double,std::micro>(elapsed).count()/count);
    MmsModelMarksV1 observed{H<MmsModelMarksV1>(),before.object};
    observed.modelSlot=before.modelSlot;
    uint8_t flags[4]{};
    const auto markStart=std::chrono::steady_clock::now();
    for(uint32_t i=0;i<count;++i){
        Require(!probe.modelMarks(&observed,flags,4)&&observed.focusedBone==2&&observed.activeBone==-1,
                "the inactive bone focus survives repeated single-call observations");
    }
    const auto markElapsed=std::chrono::steady_clock::now()-markStart;
    std::printf("Timeline DLL model marks: %u reads, %u bones, %.3f us/read\n",
                count,observed.boneCount,std::chrono::duration<double,std::micro>(markElapsed).count()/count);
    // Drive the native editor in this isolated fixture only. A passive
    // subscriber must observe both a display-only and a bone-only change.
    MemberNotifications notifications{probe};
    notifications.Start();
    const auto native=[&](unsigned row,uint32_t kind){
        const auto point=MAKELPARAM(40,167+14*row);
        SendMessageW(app.MainWindow(),WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(app.MainWindow(),WM_LBUTTONUP,0,point);
        notifications.Changed();
        const auto view=ReadMembers(probe,active);
        Require(view.rowsRevision==before.rowsRevision&&active.size()==1&&active.front().kind==kind,
                "native list changes signal the selection without changing geometry");
        PostLanguageSweep(&app);
        notifications.Silent();
    };
    native(1,MMS_TIMELINE_DISPLAY);
    native(0,MMS_TIMELINE_BONE);
    notifications.Stop();
    auto* raw=app.SelectedModel();
    const auto target=member(2);
    const auto original=bone_scale::Pose(raw,target.index);
    bone_scale::Matrix scaled;
    scaled.v[0]=scaled.v[4]=scaled.v[8]=1.75f;
    Require(model->selectedBone!=int(target.index)&&bone_scale::SetPose(raw,target.index,scaled)&&
            !bone_scale::TransformsApplied(raw),"install a pending scale on the next member");
    const auto source=ReadMembers(probe,active);
    const auto prior=app.MessageSeen();
    app.MessageSeen()=0;
    Require(!probe.membersChoose(&source,MMS_SELECTION_REPLACE,&target,1,DraftPlan::Submit)&&
            !app.MessageSeen()&&!bone_scale::TransformsApplied(raw),
            "changing selected bone reads pending scale without evaluating it");
    app.MessageSeen()=prior;
    const auto owner=app.FloatingWindow()?app.FloatingWindow():app.MainWindow();
    for(const int id:{panel::kReadoutScaleXEdit,panel::kReadoutScaleYEdit,panel::kReadoutScaleZEdit}){
        const auto edit=GetDlgItem(owner,id);
        char text[32]{};
        GetWindowTextA(edit,text,sizeof(text));
        if(!edit||!IsWindowEnabled(edit)||std::strcmp(text,"1.75")){
            float values[3]{};
            const bool valid=SelectedBoneScaleReadout(&app,values);
            const auto& bone=model->boneTable[target.index];
            std::printf("Scale field %d present=%d enabled=%d value='%s' bone=%d target=%u valid=%d xyz=%g/%g/%g rigid=%g/%g/%g\n",
                        id,int(edit!=nullptr),int(IsWindowEnabled(edit)),text,model->selectedBone,target.index,int(valid),
                        values[0],values[1],values[2],bone.matInit[0],bone.matInit[5],bone.matInit[10]);
        }
        Require(edit&&IsWindowEnabled(edit)&&!std::strcmp(text,"1.75"),
                "selected bone has live scale fields before the next frame");
    }
    Require(bone_scale::SetPose(raw,target.index,original),"restore test pose");
    std::puts("Timeline DLL pending scale PASS");
    Require(std::none_of(model->bonePhysicsState,model->bonePhysicsState+model->boneCount,[](auto b){return b!=0;}),
            "the fixture has no dirty bones");
    SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(501,BN_CLICKED),0);
    const auto deselected=CheckModelMarks(app,probe,ReadMembers(probe,active));
    Require(deselected.activeBone==-1&&deselected.focusedBone==1&&active.empty(),
            "selecting only edited bones clears the bitmap without losing the last native focus");
    // The test host supplies distinct authored values through its normal edit path.
    // The probe switches panels without assigning weights or pumping messages.
    bool changed=false;
    Require(!plugins::ApplyBoundMorphValue(app,page.view.modelSlot,1,0.37f,changed)&&changed&&
            !plugins::ApplyBoundMorphValue(app,page.view.modelSlot,2,0.84f,changed)&&changed,
            "prepare two distinguishable expression values");
    const auto* history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto revision=app.SceneRevision();
    const auto slider=GetDlgItem(app.MainWindow(),panel::kMorphSlider3);
    const auto switchPanel=[&](unsigned entry,int tick,const char* text,bool panelOnly=false){
        auto item=member(entry);
        if(panelOnly)item.track=UINT32_MAX;
        const auto view=ReadMembers(probe,active);
        const auto previous=app.MessageSeen();
        app.MessageSeen()=0;
        const auto op=panelOnly?MMS_SELECTION_SET_MORPH_PANEL:MMS_SELECTION_ACTIVATE_MORPH;
        const auto rc=probe.membersChoose(&view,op,&item,1,DraftPlan::Submit);
        const auto evaluation=app.MessageSeen();
        app.MessageSeen()=previous;
        char value[32]{};
        GetWindowTextA(edit,value,sizeof(value));
        const auto row=SendMessageW(combo,CB_GETCURSEL,0,0);
        Require(!rc&&!evaluation&&slider&&row>=0&&SendMessageW(combo,CB_GETITEMDATA,row,0)==item.index&&
                SendMessageW(slider,TBM_GETPOS,0,0)==tick&&!std::strcmp(value,text)&&
                model->selectedMorphs[3]==int(item.index)&&app.SceneRevision()==revision&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "expression target, numerical display and slider move together before the next frame");
    };
    switchPanel(0,37,"0.3700");
    switchPanel(1,84,"0.8400");
    switchPanel(0,37,"0.3700");
    MemberNotifications panelEvents{probe};
    panelEvents.Start();
    const auto sourcePanel=ReadMembers(probe,active);
    const auto selected=active;
    const auto retained=[&](int index){
        const auto current=ReadMembers(probe,active);
        const auto marks=CheckModelMarks(app,probe,current);
        Require(current.rowsRevision==sourcePanel.rowsRevision&&active.size()==1&&selected.size()==1&&
                !std::memcmp(selected.data(),active.data(),sizeof(active.front()))&&marks.morphPanel[3]==index,
                "switch the panel without changing membership or row geometry");
    };
    switchPanel(1,84,"0.8400",true);
    panelEvents.Changed();
    retained(2);
    Require(probe.membersChoose(&sourcePanel,MMS_SELECTION_CLEAR,nullptr,0,DraftPlan::Submit)==MMS_E_STALE,
            "a panel-only change invalidates the earlier write token");
    switchPanel(1,84,"0.8400",true);
    panelEvents.Silent();
    SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(522,BN_CLICKED),0);
    panelEvents.Changed();
    retained(1);
    PostLanguageSweep(&app);
    panelEvents.Silent();
    panelEvents.Stop();
    std::puts("Timeline DLL expression panel PASS");
    std::puts("Timeline DLL reference members PASS");
}

void CheckMixedModelMembers(MMDApp& app,const fs::path& directory){
    stage="mixed-selection-setup";
    const auto main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);
    Settle(app);
    const Probe probe;
    const auto path=directory/L"members.pmx";
    Require(fs::is_regular_file(path),"load the dedicated display-frame fixture");
    LoadModelFile(&app,path.c_str(),false);
    Settle(app);
    Require(app.ModelSlot(0)!=nullptr,"load mixed display groups");
    const auto choose=[&](int index){
        const auto combo=GetDlgItem(main,panel::kMainComboModel);
        Require(combo&&SendMessageW(combo,CB_SETCURSEL,index,0)==index,"choose the active model");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(panel::kMainComboModel,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
        Settle(app);
    };
    const auto index=mdl::Mdl(app.ModelSlot(0))->comboSelIndex;
    choose(index);
    Require(!app.CameraMode()&&app.SelectedModel()==app.ModelSlot(0),"bind the mixed display model");
    wchar_t type[16]{};
    if(GetEnvironmentVariableW(L"MMS_TEST_MEMBER_MODEL",type,_countof(type))&&!std::wcscmp(type,L"reference")){
        CheckReferenceMembers(app,probe);
        return;
    }
    CheckModelMembers(app,probe,1,true);
    MemberNotifications events{probe};
    events.Start();
    ModelMembers marks;
    const auto old=ReadMembers(probe,marks);
    choose(0);
    events.Changed();
    Require(ReadMembers(probe,marks).modelSlot==UINT32_MAX,"model marks disappear in camera mode");
    CheckModelMarks(app,probe,old);
    choose(index);
    events.Changed();
    Require(probe.membersChoose(&old,MMS_SELECTION_CLEAR,nullptr,0,DraftPlan::Submit)==MMS_E_STALE,
            "leaving and returning to one model invalidates its prior mark snapshot");
    events.Silent();
    events.Stop();
    // Two identical source files still represent distinct model instances.
    const auto assign=[&](uint32_t slot,uint32_t bone,uint32_t morph){
        const MmsModelMemberV1 member{MMS_TIMELINE_BONE,bone,UINT32_MAX};
        const MmsModelMemberV1 panel{MMS_TIMELINE_MORPH,morph,UINT32_MAX};
        auto source=ReadMembers(probe,marks);
        Require(source.modelSlot==slot&&!probe.membersChoose(&source,MMS_SELECTION_REPLACE,&member,1,DraftPlan::Submit),
                "select a bone on the active instance");
        source=ReadMembers(probe,marks);
        Require(!probe.membersChoose(&source,MMS_SELECTION_SET_MORPH_PANEL,&panel,1,DraftPlan::Submit),
                "switch one instance's panel without changing the selection");
        const auto result=ReadMembers(probe,marks);
        Require(marks.size()==1&&!std::memcmp(&member,marks.data(),sizeof(member)),
                "a panel-only command preserves the selected bone");
        return result;
    };
    const auto first=assign(0,1,1);
    LoadModelFile(&app,path.c_str(),false);
    Settle(app);
    Require(app.ModelSlot(1)&&app.ModelSlot(1)!=app.ModelSlot(0),"two distinct owners of the same mesh");
    choose(mdl::Mdl(app.ModelSlot(1))->comboSelIndex);
    const auto second=assign(1,2,2);
    Require(std::memcmp(&first.object,&second.object,sizeof(first.object))!=0,"object identity is instance-specific");
    const auto aPose=CheckLocalPoseRead(app,probe,first);
    const auto bPose=CheckLocalPoseRead(app,probe,second);
    Require(aPose.ids.size()==bPose.ids.size()&&aPose.ids.size()>1&&
            std::memcmp(&aPose.ids[1],&bPose.ids[1],sizeof(MmsId)),
            "identical meshes expose distinct bone identities on the two models");
    {
        auto* history=plugins::NativeHistory(&app);
        const auto undo=history->UndoCount();
        MmsLocalBoneEditV1 edit{bPose.ids[1],1,MMS_POSE_TRANSLATION_Z,aPose.rows[1]};
        edit.translation[2]=aPose.rows[1].translation[2]+0.875f;
        Require(probe.localPoseApply(&aPose.view,&edit,1,DraftPlan::Submit)==MMS_E_STALE&&
                history->UndoCount()==undo,"an identical mesh cannot provide the target bone identity");
        edit.bone=aPose.ids[1];
        Require(!probe.localPoseApply(&aPose.view,&edit,1,DraftPlan::Submit)&&history->UndoCount()==undo+1,
                "one explicit command on an inactive model");
        const auto checkInactive=[&](bool applied){
            Settle(app);
            const auto a=CheckLocalPoseRead(app,probe,first);
            const auto b=CheckLocalPoseRead(app,probe,second);
            auto before=aPose.rows;
            if(applied){
                before[1].translation[2]=edit.translation[2];
                before[1].edited=1;
            }
            Require(app.SelectedModelSlot()==1&&!app.CameraMode()&&
                    !std::memcmp(a.rows.data(),before.data(),before.size()*sizeof(before[0]))&&
                    !std::memcmp(b.rows.data(),bPose.rows.data(),bPose.rows.size()*sizeof(bPose.rows[0])),
                    "inactive pose changes only its own authoring values without switching the editor");
        };
        checkInactive(true);
        for (unsigned command : {400u,401u,400u}) {
            SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            checkInactive(command==401);
        }
        Require(history->UndoCount()==undo,"inactive pose undo restores journal depth");
        std::puts("Timeline DLL inactive local pose PASS");
    }
    // Two identical meshes have the same indices but distinct ownership.
    // Read after the prior undo so the batch uses its current revision.
    {
        auto& history=*plugins::NativeHistory(&app);
        const auto undo=history.UndoCount(), redo=history.RedoCount();
        const auto revision=app.SceneRevision();
        const auto a=CheckLocalPoseRead(app,probe,first);
        MmsBoneKeySetV1 source{H<MmsBoneKeySetV1>(),first.object};
        source.modelSlot=0;
        Require(!probe.boneKeys(&source,nullptr,0)&&source.frame==0&&source.keyCount,
                "find a registered inactive-model root for the mixed command");
        std::vector<MmsRegisteredBoneKeyV1> keys(source.keyCount);
        Require(!probe.boneKeys(&source,keys.data(),source.keyCount),"read inactive model keys");
        const auto root=std::find_if(keys.begin(),keys.end(),[](const auto& k){return k.boneIndex==1&&!k.frame;});
        Require(root!=keys.end(),"resolve the inactive bone by index and frame");
        MmsKeyedBoneEditV1 bone{*root,MMS_POSE_TRANSLATION_Y};
        std::copy_n(a.rows[1].translation,3,bone.beforeTranslation);
        std::copy_n(a.rows[1].rotation,4,bone.beforeRotation);
        bone.translation[1]=bone.beforeTranslation[1]+.625f;
        MmsLocalMorphViewV1 view{H<MmsLocalMorphViewV1>(),second.object};
        view.modelSlot=1;
        Require(!probe.localMorphs(&view,nullptr,0)&&view.morphCount>2&&view.sceneRevision==source.sceneRevision&&
                view.projectEpoch==source.projectEpoch&&source.frame==view.frame,"read the active morph at the same revision");
        std::vector<float> weights(view.morphCount);
        Require(!probe.localMorphs(&view,weights.data(),view.morphCount),"read active model weights");
        MmsMorphWeightEditV1 morph{2,weights[2],weights[2]+.875f};
        MmsPoseModelEditV1 models[]{{first.object,source.poolGeneration,0,0,1,0,0,&bone,nullptr},
                                    {second.object,0,view.poolGeneration,1,0,1,0,nullptr,&morph}};
        MmsPoseBatchV1 batch{H<MmsPoseBatchV1>(),source.projectEpoch,revision,0,0,2,models};
        const auto verify=[&](bool applied){
            Settle(app);
            const auto* left=mdl::Mdl(app.ModelSlot(0));
            const auto* right=mdl::Mdl(app.ModelSlot(1));
            Require(!app.CameraMode()&&app.SelectedModelSlot()==1&&
                    left->boneTable[1].trans[1]==(applied?bone.translation[1]:bone.beforeTranslation[1])&&
                    left->boneKeys[root->slot].position[1]==(applied?bone.translation[1]:root->translation[1])&&
                    right->morphs[2].value==(applied?morph.after:weights[2])&&
                    right->boneTable[1].trans[1]==bPose.rows[1].translation[1]&&
                    history.UndoCount()==undo+unsigned(applied),
                    "edit only the requested instance for each channel without changing the active model");
        };
        const auto reject=[&](MmsResult expected){
            Require(probe.poseBatch(&batch,DraftPlan::Submit)==expected&&history.RedoCount()==redo&&
                    app.SceneRevision()==revision,"a bad second model must preserve both instances and redo");
            verify(false);
        };
        models[1].object=first.object;
        reject(MMS_E_STALE);
        models[1].object=second.object;
        std::swap(models[0],models[1]);
        reject(MMS_E_ARGUMENT);
        std::swap(models[0],models[1]);
        ++morph.before;
        reject(MMS_E_STALE);
        morph.before=weights[2];
        Require(!probe.poseBatch(&batch,DraftPlan::Submit)&&!history.RedoCount(),"one two-model command");
        verify(true);
        for(unsigned command:{400u,401u,400u}){
            SendMessageW(main,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            verify(command==401);
            Require(history.RedoCount()==unsigned(command==400),"one shared entry for the two model instances");
        }
        std::puts("Timeline DLL two-model pose batch PASS");
    }
    const auto verify=[&]{
        const auto a=CheckModelMarks(app,probe,first), b=CheckModelMarks(app,probe,second);
        Require(a.focusedBone==1&&a.activeBone==1&&a.morphPanel[3]==1&&
                b.focusedBone==2&&b.activeBone==2&&b.morphPanel[3]==2,
                "inactive and active instances retain independent targets across mode changes");
    };
    verify();
    choose(0);
    verify();
    choose(mdl::Mdl(app.ModelSlot(0))->comboSelIndex);
    verify();
    const auto unlisted=assign(0,1,0);
    Require(CheckModelMarks(app,probe,unlisted).morphPanel[3]==0&&CheckModelMarks(app,probe,second).morphPanel[3]==2,
            "index zero is an unlisted but selectable expression and leaves the other model untouched");
    std::puts("Timeline DLL independent model marks PASS");
    std::puts("Timeline DLL mixed members PASS: cross-group occurrences, wildcard, mode switch and stale write");
}
