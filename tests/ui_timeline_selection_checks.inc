// The fixture supplies the user's requested frames. The loaded DLL owns the
// command and all reads and writes of the public selection service.
using SelectedTimelineKeys=std::vector<MmsSelectionKeyV1>;

MmsTimelineSelectionV1 ReadTimelineSelection(MMDApp& app,const Probe& probe,SelectedTimelineKeys* keys=nullptr){
    MmsTimelineSelectionV1 view{H<MmsTimelineSelectionV1>()};
    const auto r=probe.selectionRead(&view,nullptr,0);
    if(r)std::printf("Selection read rc=%d camera=%d slot=%u\n",r,int(app.CameraMode()),unsigned(app.SelectedModelSlot()));
    Require(r==MMS_OK&&view.h.size==sizeof(view)&&view.h.major==1&&!view.h.minor&&
            view.projectEpoch&&view.selectionRevision&&view.sceneRevision==app.SceneRevision()&&
            view.modelSlot==(app.CameraMode()?UINT32_MAX:unsigned(app.SelectedModelSlot())),
            "the DLL reads the active timeline and the complete selection count");
    if(keys){
        keys->resize(view.keyCount);
        MmsTimelineSelectionV1 full{H<MmsTimelineSelectionV1>()};
        Require(probe.selectionRead(&full,keys->empty()?nullptr:keys->data(),view.keyCount)==MMS_OK&&
                !std::memcmp(&full,&view,sizeof(view)),"two-pass selection read uses the same unchanged revision");
    }
    return view;
}

MmsTimelineSelectionV1 ExpectTimelineKeys(MMDApp& app,const Probe& probe,const SelectedTimelineKeys& expected){
    SelectedTimelineKeys keys;
    const auto view=ReadTimelineSelection(app,probe,&keys);
    if(keys.size()!=expected.size()){
        std::printf("Selection count=%zu expected=%zu\n",keys.size(),expected.size());
        for(const auto& key:keys)std::printf("  kind=%u owner=%u index=%u frame=%d flags=%u\n",
            key.kind,key.ownerSlot,key.index,key.frame,key.flags);
    }
    Require(keys.size()==expected.size(),"read back the entire active selection without extra tracks");
    for(const auto& wanted:expected)
        Require(std::count_if(keys.begin(),keys.end(),[&](const auto& key){
                    return !std::memcmp(&wanted,&key,sizeof(key));
                })==1,"each selected signed track identity appears exactly once");
    return view;
}

void ChooseTimelineKeys(MMDApp& app,const Probe& probe,const MmsTimelineSelectionV1& source,
        uint32_t operation,const SelectedTimelineKeys& keys,MmsResult expected=MMS_OK,DraftPlan plan=DraftPlan::Submit){
    auto* history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"the plugin is running with ordinary scene history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto calls=probe.State().invokes;
    const auto prior=app.MessageSeen();
    app.MessageSeen()=0;
    const auto result=probe.selectionCommand(&source,operation,keys.empty()?nullptr:keys.data(),uint32_t(keys.size()),plan);
    const auto evaluation=app.MessageSeen();
    app.MessageSeen()=prior;
    if(result!=expected||evaluation)std::printf("Selection op=%u keys=%zu rc=%d expected=%d eval=%u\n",
                                               operation,keys.size(),result,expected,unsigned(evaluation));
    Require(result==expected&&probe.State().invokes==calls+(plan==DraftPlan::Off?0:1)&&!evaluation,
            "selection returns the command result without arming a scene update");
    Require(!GetCapture()&&history->UndoCount()==undo&&history->RedoCount()==redo&&
            app.SceneRevision()==scene&&app.state.sceneModified==dirty&&app.CurrentFrame()==frame,
            "selection commands preserve the scene, history branches, playhead and input");
}

MmsSelectionKeyV1 CameraSelection(int32_t frame){
    return {MMS_TIMELINE_CAMERA,UINT32_MAX,UINT32_MAX,frame,0};
}

// The ordinary DLL reads and copies the selected keys inside its subscription
// callback. Compare that copy to an independent read after returning to the UI.
struct SelectionNotifications {
    MMDApp& app;
    const Probe& probe;
    uint32_t count=0;

    void Silent(bool pump=true) const {
        if(pump)PumpOwn();
        const auto r=probe.selectionCheck(count,nullptr,nullptr);
        if(r)std::printf("Timeline subscription: unexpected notification at %u, rc=%d\n",count,r);
        Require(r==MMS_OK,"no synchronous, transient, duplicate or unsubscribed selection delivery");
    }
    void Changed(){
        ++count;
        const auto until=GetTickCount64()+1000;
        MmsResult r;
        for(;;){
            PumpOwn();
            r=probe.selectionCheck(count,nullptr,nullptr);
            if(r!=MMS_E_BUSY||GetTickCount64()>=until)break;
            MsgWaitForMultipleObjectsEx(0,nullptr,16,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }
        if(r)std::printf("Timeline subscription: expected %u, rc=%d\n",count,r);
        Require(r==MMS_OK,"one asynchronous selection event and matching subscription statistics");
        SelectedTimelineKeys keys;
        const auto current=ReadTimelineSelection(app,probe,&keys);
        Require(probe.selectionCheck(count,&current,keys.data())==MMS_OK,
                "the delivered header and keys read inside the callback match the final live selection");
        Silent();
    }
    void Start(){
        count=0;
        Require(probe.selectionListen(1)==MMS_OK,"subscribe through the negotiated event mask");
        Require(probe.selectionCurve(nullptr)==MMS_E_NOT_READY,"no stale curve before the initial event");
        Silent(false);
        Changed();
    }
    MmsUiCurveParametersV1 Curve(MmsResult expected=MMS_OK) const {
        MmsUiCurveParametersV1 sampled{H<MmsUiCurveParametersV1>()};
        sampled.curveRevision=77;
        auto live=sampled;
        const auto before=sampled;
        const auto event=probe.selectionCurve(&sampled),read=probe.curveParameters(&live);
        if(event!=expected||read!=expected)
            std::printf("Selection curve event=%d live=%d expected=%d mode=%u count=%u interval=%g..%g\n",
                event,read,expected,sampled.mode,sampled.selectedCount,sampled.xMin,sampled.xMax);
        Require(event==expected&&event==read&&!std::memcmp(&sampled,&live,sizeof(live))&&
                (!event||!std::memcmp(&before,&sampled,sizeof(before))),
                "the callback and later read agree, including untouched output on failure");
        return sampled;
    }
    void Stop() const {
        Require(probe.selectionListen(0)==MMS_OK,"retire the timeline subscription and its query handle");
        Require(probe.selectionCurve(nullptr)==MMS_E_NOT_READY,"retire the last selection curve on unsubscribe");
        Silent();
    }
};

void CheckSelectionNotifications(MMDApp& app,const Probe& probe){
    stage="plugin-selection-notifications";
    SelectionNotifications events{app,probe};
    events.Start();
    Require(probe.selectionListen(2)==MMS_OK,"start two additional listeners without a synchronous callback");
    events.Silent();
    Require(probe.selectionListen(3)==MMS_OK,"a callback can retire itself and a neighbour then resubscribe");
    const auto replace=[&](int frame){
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{CameraSelection(frame)});
    };
    ExpectTimelineKeys(app,probe,{});
    replace(33);
    events.Silent(false);
    events.Changed();
    replace(0);
    events.Changed();
    // Two changes before the UI pumps messages produce a single final set.
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_ADD,{CameraSelection(33)});
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REMOVE,{CameraSelection(0)});
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    events.Silent(false);
    events.Changed();
    replace(33);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{},MMS_E_CANCELLED,
                       DraftPlan::FailAfterSubmit);
    events.Silent();
    replace(0);
    replace(33);
    events.Silent();
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
    events.Stop();
    ExpectTimelineKeys(app,probe,{});
    std::puts("Timeline DLL selection notifications PASS: baseline, same-count replacement, coalescing, unsubscribe");
}

void MeasureTimelineSelection(const Probe& probe,const MmsTimelineSelectionV1& expected,const char* mode){
    constexpr unsigned count=1024;
    SelectedTimelineKeys keys(expected.keyCount);
    for(bool full:{false,true}){
        const auto start=std::chrono::steady_clock::now();
        bool stable=true;
        for(unsigned i=0;i<count;++i){
            MmsTimelineSelectionV1 sample{H<MmsTimelineSelectionV1>()};
            stable&=probe.selectionRead(&sample,full?keys.data():nullptr,full?expected.keyCount:0)==MMS_OK&&
                    !std::memcmp(&sample,&expected,sizeof(expected));
        }
        const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
        Require(stable,"repeated selection reads preserve the exact active selection revision");
        std::printf("Timeline DLL selection %s: %u %s reads, %u keys, %.2f ns/call\n",
                    mode,count,full?"full":"header",expected.keyCount,ns/count);
    }
}

void CheckTimelineSelectionCommands(MMDApp& app,const Probe& probe){
    const auto camera=CameraSelection(33);
    const auto selected=ReadTimelineSelection(app,probe);
    Require(selected.keyCount,"a real VMD import supplies selected keys");
    ChooseTimelineKeys(app,probe,selected,MMS_SELECTION_CLEAR,{},MMS_E_NOT_READY,DraftPlan::Off);
    ChooseTimelineKeys(app,probe,selected,MMS_SELECTION_CLEAR,{},MMS_E_CANCELLED,DraftPlan::FailAfterSubmit);
    Require(ReadTimelineSelection(app,probe).selectionRevision==selected.selectionRevision&&
            app.CameraKeys()[app.CameraKeys()[0].next].selected,"an unsuccessful command cannot clear the selection");
    ChooseTimelineKeys(app,probe,selected,MMS_SELECTION_CLEAR,{});
    const auto empty=ExpectTimelineKeys(app,probe,{});
    Require(empty.selectionRevision!=selected.selectionRevision,"selection changes have a separate revision");
    ChooseTimelineKeys(app,probe,empty,MMS_SELECTION_REPLACE,{camera,CameraSelection(32)},MMS_E_NOT_FOUND);
    ChooseTimelineKeys(app,probe,empty,MMS_SELECTION_ADD,{camera,camera},MMS_E_ARGUMENT);
    Require(ExpectTimelineKeys(app,probe,{}).selectionRevision==empty.selectionRevision&&
            !app.CameraKeys()[app.CameraKeys()[0].next].selected,"invalid batches preserve even their valid prefix");
    SelectedTimelineKeys roots;
    for(unsigned kind=MMS_TIMELINE_CAMERA;kind<=MMS_TIMELINE_GRAVITY;++kind)
        roots.push_back({kind,UINT32_MAX,UINT32_MAX,0,0});
    ChooseTimelineKeys(app,probe,empty,MMS_SELECTION_REPLACE,roots);
    const auto fixed=ExpectTimelineKeys(app,probe,roots);
    Require(app.CameraKeys()[0].selected&&app.LightKeys()[0].selected&&app.ShadowKeys()[0].selected&&
            app.GravityKeys()[0].selected,"fixed frame-zero roots can be selected independently of movement");
    MmsSelectionKeyV1 marker{91,92,93,-94,95};
    const auto before=marker;
    MmsTimelineSelectionV1 shortView{H<MmsTimelineSelectionV1>(),71,72,73,74,75};
    auto limited=shortView;
    limited.keyCount=fixed.keyCount;
    Require(probe.selectionRead(&shortView,&marker,1)==MMS_E_MEMORY&&!std::memcmp(&shortView,&limited,sizeof(limited))&&
            !std::memcmp(&marker,&before,sizeof(before)),"a short selection buffer publishes only the required count");
    ChooseTimelineKeys(app,probe,fixed,MMS_SELECTION_ADD,{camera});
    auto all=roots;
    all.push_back(camera);
    const auto combined=ExpectTimelineKeys(app,probe,all);
    MeasureTimelineSelection(probe,combined,"global");
    ChooseTimelineKeys(app,probe,combined,MMS_SELECTION_REMOVE,roots);
    const auto single=ExpectTimelineKeys(app,probe,{camera});
    Require(single.selectionRevision!=selected.selectionRevision,"returning to the same key retires old snapshots");
    ChooseTimelineKeys(app,probe,selected,MMS_SELECTION_CLEAR,{},MMS_E_STALE);
    Require(ExpectTimelineKeys(app,probe,{camera}).selectionRevision==single.selectionRevision,
            "an old selection cannot clear the new one");
    ChooseTimelineKeys(app,probe,single,MMS_SELECTION_CLEAR,{});
    ExpectTimelineKeys(app,probe,{});
    std::puts("Timeline DLL selection commands PASS: four roots, replace/add/remove/clear, stale, atomic rejection");
}
