// Drive the ordinary catalog DLL. Compare mms.selection with the independent
// timeline services and the editor's live accessory combo after each command.
struct RowSnapshot {
    MmsRowSelectionV1 view{H<MmsRowSelectionV1>()};
    std::vector<MmsObjectRef> selected;
};
RowSnapshot ReadRowSelection(const Probe& probe){
    RowSnapshot result;
    auto& view=result.view;
    const auto rc=probe.rowsRead(&view,nullptr,0);
    if(rc)std::printf("Timeline row read rc=%d\n",rc);
    Require(rc==MMS_OK&&view.h.size==sizeof(view)&&view.h.major==1&&!view.h.minor&&
            view.projectEpoch&&view.selectionRevision&&view.selectedCount<=view.accessoryCount&&
            view.accessoryCount<=255&&!(view.globalRowMask&~MMS_TIMELINE_GLOBAL_ROW_MASK)&&!view.anchor.reserved,
            "read the complete row selection header");
    result.selected.resize(view.selectedCount);
    MmsRowSelectionV1 full{H<MmsRowSelectionV1>()};
    Require(!probe.rowsRead(&full,view.selectedCount?result.selected.data():nullptr,view.selectedCount)&&
            !std::memcmp(&full,&view,sizeof(view)),"both selection reads use the same committed row revision");
    return result;
}

struct RowNotifications {
    const Probe& probe;
    uint32_t delivered=0;
    void Changed(){
        ++delivered;
        const auto end=GetTickCount64()+1200;
        MmsResult r;
        do{
            PumpOwn();
            r=probe.rowsCheck(delivered,nullptr,nullptr);
            if(r!=MMS_E_BUSY)break;
            MsgWaitForMultipleObjectsEx(0,nullptr,16,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }while(GetTickCount64()<end);
        if(r)std::printf("Row event expected=%u rc=%d\n",delivered,r);
        Require(!r,"receive exactly one settled row notification");
        const auto now=ReadRowSelection(probe);
        Require(!probe.rowsCheck(delivered,&now.view,now.selected.data()),
                "the callback and a later read agree on every selected accessory in display order");
    }
    void Silent() const {
        PumpOwn();
        Require(!probe.rowsCheck(delivered,nullptr,nullptr),"no transient or duplicate row notification");
    }
    void Start(){
        Require(!probe.rowsListen(1)&&!probe.rowsCheck(0,nullptr,nullptr),
                "subscribe only to row changes with no synchronous callback");
        Changed();
    }
    void Stop() const {
        Require(!probe.rowsListen(0),"retire the explicit row subscription");
        Silent();
    }
};

void CheckRowAccess(const Probe& probe,CurveAccess access){
    if(access==CurveAccess::Settings){
        MmsRowSelectionV1 denied{H<MmsRowSelectionV1>()};
        denied.selectedCount=42;
        const auto before=denied;
        Require(probe.rowsRead(&denied,nullptr,0)==MMS_E_UNSUPPORTED&&!std::memcmp(&denied,&before,sizeof(before))&&
                probe.rowsListen(1)==MMS_E_UNSUPPORTED,"key permission cannot read or subscribe to row marks");
    }else{
        RowNotifications events{probe};
        events.Start();
        const auto view=ReadRowSelection(probe).view;
        const auto calls=probe.State().invokes;
        Require(probe.rowsChoose(&view,MMS_SELECTION_CLEAR,nullptr,0,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+1,"editing rows requires both selection.members.edit and ui.command");
        events.Silent();
        events.Stop();
    }
    std::puts("Timeline DLL row access PASS");
}

using TimelineRows=std::vector<MmsTimelineRowV1>;
using RowOwners=std::array<MmsObjectRef,2>;

void ChooseRows(MMDApp& app,const Probe& probe,const MmsRowSelectionV1& source,uint32_t op,const TimelineRows& items,
                MmsResult wanted=MMS_OK,DraftPlan plan=DraftPlan::Submit){
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"the host owns normal scene history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto calls=probe.State().invokes;
    const auto prior=app.MessageSeen();
    app.MessageSeen()=0;
    const auto rc=probe.rowsChoose(&source,op,items.empty()?nullptr:items.data(),uint32_t(items.size()),plan);
    const auto evaluation=app.MessageSeen();
    app.MessageSeen()=prior;
    if(rc!=wanted||evaluation)std::printf("Row op=%u count=%zu rc=%d expected=%d eval=%u\n",
                                           op,items.size(),rc,wanted,unsigned(evaluation));
    Require(rc==wanted&&!evaluation&&probe.State().invokes==calls+unsigned(plan!=DraftPlan::Off),
            "row commands report the requested result without arming an evaluation");
    Require(history->UndoCount()==undo&&history->RedoCount()==redo&&scene==app.SceneRevision()&&
            generation==app.SceneGeneration()&&dirty==app.state.sceneModified&&frame==app.CurrentFrame()&&
            !GetCapture(),"row selection preserves history, playhead, project and capture");
}

void CheckRowsInModelMode(MMDApp& app){
    stage="timeline-row-model-mode";
    const Probe probe;
    const auto before=ReadRowSelection(probe).view;
    Require(!app.CameraMode()&&before.modelSlot==uint32_t(app.SelectedModelSlot()),
            "row metadata distinguishes the active model");
    ChooseRows(app,probe,before,MMS_SELECTION_CLEAR,{},MMS_E_NOT_READY);
    const auto after=ReadRowSelection(probe).view;
    Require(!std::memcmp(&before,&after,sizeof(after)),"model mode cannot mutate the retained global selection");
    std::puts("Timeline DLL row model mode PASS");
}

void CheckRowBuffer(const Probe& probe){
    MmsRowSelectionV1 view{H<MmsRowSelectionV1>()};
    view.selectedCount=37;
    view.globalRowMask=9;
    const auto before=view;
    MmsObjectRef one{};
    one.generation=41;
    const auto sentinel=one;
    Require(probe.rowsRead(&view,&one,1)==MMS_E_MEMORY&&view.selectedCount==2&&
            !std::memcmp(&sentinel,&one,sizeof(one)),"short row buffer reports two entries without writing one");
    view.selectedCount=before.selectedCount;
    Require(!std::memcmp(&view,&before,sizeof(view))&&probe.rowsRead(&view,nullptr,1)==MMS_E_ARGUMENT&&
            probe.rowsRead(&view,&view.activeAccessory,1)==MMS_E_ARGUMENT&&!std::memcmp(&view,&before,sizeof(view)),
            "short, null and aliased buffers preserve all unrelated metadata");
    --view.h.size;
    const auto old=view;
    Require(probe.rowsRead(&view,nullptr,0)==MMS_E_ARGUMENT&&!std::memcmp(&old,&view,sizeof(view)),
            "short row headers cannot receive an incompatible snapshot");
}

MmsRowSelectionV1 ExpectRows(MMDApp& app,const Probe& probe,const RowOwners& owners,uint32_t globals,
                             uint32_t selected,uint32_t active,const MmsTimelineRowV1& anchor){
    const auto now=ReadRowSelection(probe);
    const auto& view=now.view;
    MmsTimelineViewV1 sparse{H<MmsTimelineViewV1>()};
    MmsAccessoryTracksV1 list{H<MmsAccessoryTracksV1>()};
    MmsAccessoryTrackV1 tracks[2]{};
    Require(!probe.timelineSparse(&sparse,nullptr,0)&&!probe.accessoryTracks(&list,tracks,2)&&list.count==2&&
            sparse.globalRowMask==globals&&view.globalRowMask==globals&&view.accessoryCount==2&&
            view.modelSlot==UINT32_MAX&&view.sceneRevision==app.SceneRevision()&&
            !std::memcmp(&view.anchor,&anchor,sizeof(anchor)),"global mask and range anchor agree with the timeline");
    Require(!std::memcmp(&view.activeAccessory,&owners[active],sizeof(MmsObjectRef))&&
            list.selectedSlot==active&&app.SelectedAccessorySlot()==active&&!probe.accessoryRow(active),
            "row commands keep the active identity, combo choice and editor in sync");
    size_t offset=0;
    for(unsigned i=0;i<2;++i){
        const bool marked=(selected&(1u<<i))!=0;
        Require(!std::memcmp(&tracks[i].object,&owners[i],sizeof(MmsObjectRef))&&
                bool(tracks[i].flags&MMS_TIMELINE_ACCESSORY_SELECTED)==marked,
                "the independent accessory track service reports matching marks");
        if(marked){
            Require(offset<now.selected.size()&&!std::memcmp(&now.selected[offset],&owners[i],sizeof(MmsObjectRef)),
                    "read back the expected accessory identity in display order");
            ++offset;
        }
    }
    Require(offset==now.selected.size(),"no extra selected accessories");
    return view;
}

RowOwners CheckJointRows(MMDApp& app,const Probe& probe){
    stage="timeline-row-commands";
    Settle(app);
    MmsAccessoryTracksV1 tracks{H<MmsAccessoryTracksV1>()};
    MmsAccessoryTrackV1 data[2]{};
    Require(!probe.accessoryTracks(&tracks,data,2)&&tracks.count==2&&tracks.selectedSlot==1&&
            data[0].ownerSlot==0&&data[1].ownerSlot==1,"discover two accessory identities through the DLL");
    const RowOwners owners{data[0].object,data[1].object};
    const MmsTimelineRowV1 a{owners[0],MMS_TIMELINE_ACCESSORY},b{owners[1],MMS_TIMELINE_ACCESSORY};
    const MmsTimelineRowV1 none{{},UINT32_MAX},camera{{},MMS_TIMELINE_CAMERA},light{{},MMS_TIMELINE_LIGHT},
                           shadow{{},MMS_TIMELINE_SHADOW},gravity{{},MMS_TIMELINE_GRAVITY};
    SelectedTimelineKeys keys;
    const auto original=ReadTimelineSelection(app,probe,&keys);
    SelectionNotifications keyEvents{app,probe};
    MemberNotifications memberEvents{probe};
    RowNotifications events{probe};
    keyEvents.Start();
    memberEvents.Start();
    events.Start();
    auto view=ReadRowSelection(probe).view;
    Require(!view.globalRowMask&&view.accessoryCount==2&&view.projectEpoch==original.projectEpoch&&
            !std::memcmp(&view.activeAccessory,&owners[1],sizeof(MmsObjectRef))&&!probe.rowsWorker(),
            "the native combo publishes the current identity and rejects worker access");
    const auto initial=view;
    const auto submit=[&](uint32_t op,const TimelineRows& items,MmsResult result=MMS_OK,DraftPlan plan=DraftPlan::Submit){
        ChooseRows(app,probe,view,op,items,result,plan);
        Require(!probe.rowsCheck(events.delivered,nullptr,nullptr),"row commits never dispatch synchronously");
    };
    const auto changed=[&](uint32_t globals,uint32_t selected,uint32_t active,const MmsTimelineRowV1& anchor){
        const auto now=ExpectRows(app,probe,owners,globals,selected,active,anchor);
        Require(now.selectionRevision!=view.selectionRevision,"a changed row selection advances its revision");
        view=now;
        events.Changed();
        keyEvents.Silent();
        memberEvents.Silent();
    };
    submit(MMS_SELECTION_REPLACE,{a},MMS_E_NOT_READY,DraftPlan::Off);
    submit(MMS_SELECTION_REPLACE,{a},MMS_E_CANCELLED,DraftPlan::FailAfterSubmit);
    submit(MMS_SELECTION_REPLACE,{},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_CLEAR,{a},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{a,a},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{camera,camera},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{none},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{{{},MMS_TIMELINE_BONE}},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{{{},MMS_TIMELINE_ACCESSORY}},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{{owners[0],MMS_TIMELINE_LIGHT}},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ADD,{{{},MMS_TIMELINE_CAMERA,1}},MMS_E_ARGUMENT);
    submit(MMS_SELECTION_ACTIVATE_MORPH,{light},MMS_E_ARGUMENT);
    for(auto op:{MMS_SELECTION_TOGGLE_ROW,MMS_SELECTION_EXTEND_ROWS,MMS_SELECTION_ADD_ROW_RANGE}){
        submit(op,{},MMS_E_ARGUMENT);
        submit(op,{light,a},MMS_E_ARGUMENT);
    }
    auto stale=a;
    ++stale.object.generation;
    submit(MMS_SELECTION_REPLACE,{camera,stale},MMS_E_STALE);
    for(auto field:{&MmsRowSelectionV1::projectEpoch,&MmsRowSelectionV1::sceneRevision,
                    &MmsRowSelectionV1::rowsRevision,&MmsRowSelectionV1::selectionRevision}){
        auto old=view;
        ++(old.*field);
        ChooseRows(app,probe,old,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    }
    const auto still=ReadRowSelection(probe).view;
    Require(!std::memcmp(&still,&initial,sizeof(still))&&app.SelectedAccessorySlot()==1,
            "invalid, stale and cancelled commands preserve the original marks, revision and active row");
    events.Silent();
    {
        SetActiveWindow(app.MainWindow());
        Require(GetActiveWindow()==app.MainWindow(),"activate the isolated accessory panel");
        const auto edit=GetDlgItem(app.MainWindow(),panel::kAccPosXEdit);
        const auto previous=GetFocus();
        wchar_t saved[128]{},text[128]{};
        Require(edit&&GetWindowTextLengthW(edit)<int(_countof(saved))&&GetWindowTextW(edit,saved,_countof(saved)),
                "read the active accessory position before typing a draft");
        const auto modified=SendMessageW(edit,EM_GETMODIFY,0,0);
        const auto selection=SendMessageW(edit,EM_GETSEL,0,0);
        {
            struct RestoreEdit {
                HWND edit,focus;
                const wchar_t* text;
                LRESULT modified,selection;
                ~RestoreEdit(){
                    // Blur may commit the edit. Discard only the test draft first.
                    SetWindowTextW(edit,text);
                    SendMessageW(edit,EM_SETMODIFY,FALSE,0);
                    SetFocus(focus);
                    SendMessageW(edit,EM_SETSEL,LOWORD(selection),HIWORD(selection));
                    SendMessageW(edit,EM_SETMODIFY,modified,0);
                }
            } restore{edit,previous,saved,modified,selection};
            Require(IsWindowEnabled(edit)!=FALSE,"the loaded accessory enables its position edit");
            SetFocus(edit);
            const auto draft=std::wcscmp(saved,L"12.375")?L"12.375":L"13.125";
            Require(GetFocus()==edit,"focus the real accessory position editor");
            SendMessageW(edit,EM_SETSEL,0,-1);
            SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(draft));
            Require(GetWindowTextW(edit,text,_countof(text))&&!std::wcscmp(text,draft)&&
                    SendMessageW(edit,EM_GETMODIFY,0,0),"enter an uncommitted accessory position");
            submit(MMS_SELECTION_REPLACE,{a},MMS_E_BUSY);
            Require(GetFocus()==edit&&SendMessageW(edit,EM_GETMODIFY,0,0)&&
                    GetWindowTextW(edit,text,_countof(text))&&!std::wcscmp(text,draft),
                    "a rejected activation leaves the unfinished accessory edit intact and focused");
        }
        Require(GetFocus()==previous&&SendMessageW(edit,EM_GETMODIFY,0,0)==modified&&
                GetWindowTextW(edit,text,_countof(text))&&!std::wcscmp(text,saved),
                "restore the prior focus and accessory readout without committing the draft");
        events.Silent();
        const auto retained=ExpectRows(app,probe,owners,0,2,1,initial.anchor);
        Require(!std::memcmp(&initial,&retained,sizeof(initial)),"a busy edit prevents both row and active owner changes");
    }
    submit(MMS_SELECTION_REPLACE,{a});
    changed(0,1,0,a);
    ChooseRows(app,probe,initial,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    submit(MMS_SELECTION_REPLACE,{a});
    events.Silent();
    Require(ReadRowSelection(probe).view.selectionRevision==view.selectionRevision,
            "an identical single selection is a no-op");
    submit(MMS_SELECTION_TOGGLE_ROW,{a});
    changed(0,0,0,a);
    submit(MMS_SELECTION_EXTEND_ROWS,{light});
    changed(14,1,0,a);
    submit(MMS_SELECTION_ADD_ROW_RANGE,{b});
    changed(14,3,0,a);
    CheckRowBuffer(probe);
    submit(MMS_SELECTION_REMOVE,{a,shadow});
    changed(10,2,0,none);
    submit(MMS_SELECTION_EXTEND_ROWS,{gravity},MMS_E_NOT_READY);
    submit(MMS_SELECTION_ADD_ROW_RANGE,{b},MMS_E_NOT_READY);
    events.Silent();
    submit(MMS_SELECTION_ADD,{b});
    changed(10,2,1,b);
    submit(MMS_SELECTION_TOGGLE_ROW,{a});
    changed(10,3,0,a);
    submit(MMS_SELECTION_TOGGLE_ROW,{b});
    changed(10,1,0,b);
    submit(MMS_SELECTION_CLEAR,{});
    changed(0,0,0,none);
    submit(MMS_SELECTION_REPLACE,{},MMS_OK,DraftPlan::Select);
    changed(0,3,0,none);
    submit(MMS_SELECTION_ADD,{camera,shadow});
    changed(5,3,0,none);
    submit(MMS_SELECTION_REPLACE,{b,gravity});
    changed(8,2,0,none);
    // Two commits before the next pump expose only the final snapshot.
    submit(MMS_SELECTION_REPLACE,{camera});
    view=ExpectRows(app,probe,owners,1,0,0,camera);
    submit(MMS_SELECTION_REPLACE,{b});
    changed(0,2,1,b);
    Require(ExpectTimelineKeys(app,probe,keys).selectionRevision==original.selectionRevision,
            "row actions preserve every selected key and the key selection revision");
    events.Stop();
    memberEvents.Stop();
    keyEvents.Stop();
    std::puts("Timeline DLL row commands PASS");
    return owners;
}

void CheckScrolledRows(MMDApp& app,const Probe& probe,const MmsRowSelectionV1& old,const RowOwners& owners){
    const MmsTimelineRowV1 gravity{{},MMS_TIMELINE_GRAVITY},b{owners[1],MMS_TIMELINE_ACCESSORY};
    const MmsTimelineRowV1 a{owners[0],MMS_TIMELINE_ACCESSORY},none{{},UINT32_MAX};
    auto live=ReadRowSelection(probe).view;
    Require(old.rowsRevision!=live.rowsRevision&&old.anchor.kind==MMS_TIMELINE_ACCESSORY&&
            !std::memcmp(&old.anchor.object,&owners[0],sizeof(MmsObjectRef))&&live.anchor.kind==UINT32_MAX,
            "scrolling the first accessory out retires its native range anchor");
    ChooseRows(app,probe,old,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    ChooseRows(app,probe,live,MMS_SELECTION_EXTEND_ROWS,{b},MMS_E_NOT_READY);
    ChooseRows(app,probe,live,MMS_SELECTION_REPLACE,{gravity});
    live=ExpectRows(app,probe,owners,8,0,0,gravity);
    ChooseRows(app,probe,live,MMS_SELECTION_EXTEND_ROWS,{b});
    live=ExpectRows(app,probe,owners,8,3,0,gravity);
    ChooseRows(app,probe,live,MMS_SELECTION_REPLACE,{b});
    live=ExpectRows(app,probe,owners,0,2,1,b);
    ChooseRows(app,probe,live,MMS_SELECTION_REPLACE,{a});
    live=ExpectRows(app,probe,owners,0,1,0,none);
    MmsAccessoryTracksV1 tracks{H<MmsAccessoryTracksV1>()};
    Require(!probe.accessoryTracks(&tracks,nullptr,0)&&tracks.listScroll==1,
            "a single hidden accessory is marked and activated without scrolling or borrowing a visible anchor");
    ChooseRows(app,probe,live,MMS_SELECTION_EXTEND_ROWS,{b},MMS_E_NOT_READY);
    ChooseRows(app,probe,live,MMS_SELECTION_REPLACE,{b});
    ExpectRows(app,probe,owners,0,2,1,b);
}

void CheckRetiredRow(MMDApp& app,const Probe& probe,const MmsRowSelectionV1& old,const RowOwners& owners){
    const auto live=ReadRowSelection(probe).view;
    Require(live.accessoryCount==1&&!std::memcmp(&owners[1],&live.activeAccessory,sizeof(MmsObjectRef)),
            "renumbering an accessory preserves its scene identity");
    ChooseRows(app,probe,old,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    ChooseRows(app,probe,live,MMS_SELECTION_REPLACE,{{owners[0],MMS_TIMELINE_ACCESSORY}},MMS_E_STALE);
    const auto after=ReadRowSelection(probe).view;
    Require(!std::memcmp(&after,&live,sizeof(live)),"a retired identity cannot select its former display position");
    std::puts("Timeline DLL row identity PASS");
}
