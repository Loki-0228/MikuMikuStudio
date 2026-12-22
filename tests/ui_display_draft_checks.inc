// A real input region on the model grid owns the gesture. Only this host
// fixture can compare the plugin's result with the renderer and history.
struct DisplayReleaseCheck {
    const MMDApp& app;
    const mdl::ModelRecord& model;
    const Probe& probe;
    MmsHandle token;
    bool observed=false,restored=false;
    MmsResult read=MMS_OK;
};
LRESULT CALLBACK InspectDisplayRelease(HWND hwnd,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR context){
    if(message==WM_CAPTURECHANGED){
        RemoveWindowSubclass(hwnd,InspectDisplayRelease,id);
        auto& c=*reinterpret_cast<DisplayReleaseCheck*>(context);
        c.observed=true;
        display_preview::Frame frame(c.app,true);
        c.restored=!display_preview::Active(c.model)&&display_preview::Visible(c.model)==c.model.loadComplete;
        DisplayPreviewReply out;
        c.read=c.probe.displayDraftRead(c.token,&out.view,out.ik,2,out.parents,3);
        if(!lp)SendMessageW(hwnd,WM_CANCELMODE,0,0);
    }
    return DefSubclassProc(hwnd,message,wp,lp);
}
void CheckDisplayDrafts(MMDApp& app,bool readOnly,const fs::path& directory){
    stage="display-draft-setup";
    const Probe probe;
    if(readOnly){CheckDisplayDraftDenied(probe);return;}
    const auto window=app.MainWindow();
    const auto first=app.TimelineStartFrame();
    ModelMembers members;
    const auto owner=ReadMembers(probe,members);
    auto& model=*mdl::Mdl(app.ModelSlot(owner.modelSlot));
    const auto viewport=[&] {
        display_preview::Frame frame(app,true);
        return display_preview::Visible(model);
    };
    const auto top=model.boneListPos;
    model.boneListPos=0;
    timeline_scroll::Set(app,0);
    PanelPaint(&app);
    Settle(app);
    MmsUiGeometrySnapshotV1 grid{};
    PointerFixture f{window,probe,grid};
    MmsHandle region=0;
    POINT press{},right{};
    const auto bind=[&](unsigned slot){
        grid={H<MmsUiGeometrySnapshotV1>()};
        Snapshot snapshot(probe);
        const auto& entry=Entry(snapshot.value,geometryIds[0]);
        Require(!probe.geometryAcquire(&entry.target,0,&grid),"lease the active model grid");
        MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
        Require(!probe.timelineRead(&grid.target,grid.geometryRevision,&view)&&view.modelSlot==slot&&
                !view.firstFrame&&view.columnCount>1,"the display root is in the visible model interval");
        uint32_t row=UINT32_MAX;
        for(uint32_t i=0;i<view.rowCount;++i){
            MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
            Require(!probe.timelineLocate(&view,0,i,&cell),"enumerate visible model tracks");
            if(cell.kind==MMS_TIMELINE_DISPLAY){row=i;break;}
        }
        Require(row!=UINT32_MAX,"discover the display row from the public grid");
        press=TimelineMovePoint(f,view,0,row);
        right=TimelineMovePoint(f,view,1,row);
        region=f.Add(f.Region(grid));
    };
    bind(owner.modelSlot);
    auto* history=plugins::NativeHistory(&app);
    Require(history&&!history->UndoCount()&&!history->RedoCount(),"start display gestures with empty history");
    const auto read=[&]{
        DisplayReply out(owner.object);
        Require(!probe.displayKeys(&out.view,out.rows,4,out.ik,7,out.parents,10)&&
                out.view.sceneRevision==app.SceneRevision()&&out.view.keyCount==2&&out.view.parentCount==2&&
                !out.view.ikCount&&!out.rows[0].slot&&!out.rows[0].frame,"sample both keys through the DLL");
        return out;
    };
    const auto before=read();
    const auto dirty=app.state.sceneModified;
    MmsDisplayKeyDeltaV1 delta{before.rows[0],MMS_DISPLAY_EDIT_VISIBLE};
    delta.before=delta.after=before.rows[0].visible;
    const MmsDisplayKeyModelEditV1 request{before.view,1,0,&delta};
    const auto baseline=PreviewDisplay(probe,request);
    delta.after=uint8_t(!delta.before);
    const auto changed=PreviewDisplay(probe,request);
    Require(!baseline.view.flags&&baseline.view.visible==delta.before&&changed.view.visible==delta.after&&
            changed.view.flags==(MMS_DISPLAY_PREVIEW_CHANGED|MMS_DISPLAY_PREVIEW_LIVE_CHANGED),
            "the root controls the playhead in the reference project");
    const auto persistent=[&](bool applied,unsigned undo,unsigned redo){
        auto expected=before;
        expected.view.sceneRevision=app.SceneRevision();
        if(applied)expected.rows[0].visible=delta.after;
        const auto actual=read();
        Require(!std::memcmp(&actual.view,&expected.view,sizeof(actual.view))&&
                !std::memcmp(actual.rows,expected.rows,sizeof(actual.rows))&&
                !std::memcmp(actual.ik,expected.ik,sizeof(actual.ik))&&
                !std::memcmp(actual.parents,expected.parents,sizeof(actual.parents))&&
                model.displayKeys[0].visible==expected.rows[0].visible&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "registered visibility, links, other columns and shared history agree");
        (applied?changed:baseline).ExpectLive(model);
    };
    const auto unchanged=[&]{
        Require(app.SceneRevision()==before.view.sceneRevision&&app.state.sceneModified==dirty,
                "no display preview publishes an edit");
        persistent(false,0,0);
    };
    MmsHandle id=0;
    const auto preview=[&](const DisplayPreviewReply& expected){
        DisplayPreviewReply actual;
        const auto rc=probe.displayDraftRead(id,&actual.view,actual.ik,2,actual.parents,3);
        if(rc||!actual.SameState(expected)||actual.view.flags!=expected.view.flags)
            std::printf("Display draft read rc=%d visible=%u/%u flags=%u/%u\n",rc,unsigned(actual.view.visible),
                        unsigned(expected.view.visible),actual.view.flags,expected.view.flags);
        Require(!rc&&actual.SameState(expected)&&!std::memcmp(&actual.view,&expected.view,sizeof(actual.view))&&
                viewport()==expected.view.visible&&GetCapture()==window,
                "the viewport and DLL read the last applied preview including parent windows");
        unchanged();
    };
    const auto rejectRead=[&](MmsHandle token,MmsResult expected,uint32_t capacity){
        DisplayPreviewReply out;
        const auto saved=out;
        Require(probe.displayDraftRead(token,&out.view,out.ik,2,out.parents,capacity)==expected&&
                saved.SameState(out)&&!std::memcmp(&out.view,&saved.view,sizeof(out.view)),
                "a rejected display read leaves the header and all output spans intact");
    };
    const auto begin=[&](DraftPlan plan){
        Require(!probe.displayDraftPlan(region,plan,&owner.object),"sample the registered root in the plugin");
        probe.Plan(region,true);
        f.Send(WM_LBUTTONDOWN,press.x,press.y,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,press.x,press.y);
        const auto old=id;
        id=probe.displayDraftId();
        MmsResult outcome=52;
        Require(id&&id!=old&&trace.capture==MMS_OK&&plugins::UiPointerActive(&app)&&
                probe.displayDraftResult(id,&outcome)==MMS_E_BUSY&&outcome==52,
                "the display editor exclusively owns the live capture");
        if(old)Require(probe.displayDraftResult(old,&outcome)==MMS_E_STALE&&outcome==52,
                       "a new display draft retires the previous terminal result");
        preview(baseline);
    };
    const auto move=[&](bool toggle,unsigned count){
        const auto point=toggle?right:press;
        f.Send(WM_MOUSEMOVE,point.x,point.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(count).events[count-1],region,MMS_UI_POINTER_MOVE,point.x,point.y);
        preview(toggle?changed:baseline);
    };
    const auto release=[&](bool toggle){
        const auto point=toggle?right:press;
        f.Send(WM_LBUTTONUP,point.x,point.y);
        Settle(app);
    };
    const auto terminal=[&](MmsResult expected){
        MmsResult outcome=53;
        const auto rc=probe.displayDraftResult(id,&outcome);
        if(rc||outcome!=expected)std::printf("Display draft result rc=%d outcome=%d expected=%d\n",rc,outcome,expected);
        Require(!rc&&outcome==expected&&!GetCapture()&&!plugins::UiPointerActive(&app)&&
                !display_preview::source&&viewport()==model.loadComplete,
                "after release the viewport follows only committed state and the DLL sees the outcome");
        rejectRead(id,MMS_E_STALE,3);
    };
    stage="display-draft-capture";
    Require(!probe.displayDraftPlan(region,DraftPlan::Submit,&owner.object),"arm an uncaptured display press");
    probe.Plan(region,false);
    f.Send(WM_LBUTTONDOWN,press.x,press.y,MK_LBUTTON);
    release(true);
    Require(probe.Trace(1).events[0].kind==MMS_UI_POINTER_DOWN&&!probe.displayDraftId()&&!GetCapture(),
            "a handled DOWN alone cannot create a display draft");
    unchanged();
    begin(DraftPlan::Submit);
    Require(!probe.displayDraftGuards()&&history->CheckNativeEdit()==MMS_E_BUSY,
            "worker calls, writes outside the callback and concurrent edits cannot take over");
    int32_t frame=42;
    MmsUiGeometryPointV1 grip{21,32};
    MmsResult outcome=53;
    Require(probe.moveRead(id,&frame)==MMS_E_STALE&&frame==42&&
            probe.draftRead(id,&grip)==MMS_E_STALE&&grip.x==21&&grip.y==32&&
            probe.moveResult(id,&outcome)==MMS_E_STALE&&probe.draftResult(id,&outcome)==MMS_E_STALE&&
            probe.displayDraftResult(region,&outcome)==MMS_E_STALE&&outcome==53,
            "display, timeline, curve and region handles cannot cross services");
    rejectRead(region,MMS_E_STALE,3);
    rejectRead(id,MMS_E_MEMORY,1);
    constexpr unsigned samples=128;
    uint32_t count=0;
    Require(!probe.inputMeasure(1,&count),"start captured display samples");
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<samples;++i){
        const auto point=i%2?right:press;
        f.Send(WM_MOUSEMOVE,point.x,point.y,MK_LBUTTON);
    }
    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    Require(!probe.inputMeasure(0,&count)&&count==samples,"deliver every display preview to the DLL");
    preview(changed);
    move(false,2);
    move(true,3);
    SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
    release(true);
    Require(probe.Trace(4).events[3].cancelReason==MMS_UI_CANCEL_ESCAPE,"Escape consumes the trailing release");
    terminal(MMS_E_CANCELLED);
    unchanged();

    stage="display-draft-cancel";
    begin(DraftPlan::Submit);
    move(true,2);
    const auto other=GetDlgItem(window,panel::kInterpCurveCombo);
    Require(other&&IsChild(window,other),"transfer focus to a control in the same host");
    SendMessageW(window,WM_KILLFOCUS,reinterpret_cast<WPARAM>(other),0);
    release(true);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_FOCUS,"focus loss discards the display gesture");
    terminal(MMS_E_CANCELLED);
    unchanged();
    begin(DraftPlan::Submit);
    move(true,2);
    Require(!probe.inputRemove(region),"the plugin can retire the captured region");
    release(true);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_RELEASE,
            "removing a region cancels its overlay and consumes the trailing release");
    terminal(MMS_E_CANCELLED);
    unchanged();
    region=f.Add(f.Region(grid));
    for(const auto plan:{DraftPlan::Cancel,DraftPlan::Omit,DraftPlan::MissingFinal,
                         DraftPlan::FailAfterSubmit,DraftPlan::Unchanged}){
        begin(plan);
        move(true,2);
        const bool noop=plan==DraftPlan::Unchanged;
        release(!noop);
        const bool cancelled=plan==DraftPlan::Cancel||plan==DraftPlan::FailAfterSubmit;
        const auto trace=probe.Trace(cancelled?4:3);
        if(cancelled)Require(trace.events[3].cancelReason==
                (plan==DraftPlan::Cancel?MMS_UI_CANCEL_RELEASE:MMS_UI_CANCEL_ERROR),
                "a failed callback discards even an already requested commit");
        terminal(noop?MMS_OK:MMS_E_CANCELLED);
        unchanged();
    }
    begin(DraftPlan::Submit);
    move(true,2);
    DisplayReleaseCheck interrupted{app,model,probe,id};
    Require(SetWindowSubclass(window,InspectDisplayRelease,1,reinterpret_cast<DWORD_PTR>(&interrupted))!=FALSE,
            "cancel while the host releases pointer capture");
    release(true);
    RemoveWindowSubclass(window,InspectDisplayRelease,1);
    Require(interrupted.observed&&probe.Trace(4).events[3].cancelReason==MMS_UI_CANCEL_HOST,
            "the provisional display edit cannot publish during capture release");
    Require(interrupted.restored,"a nested draw inside WM_CAPTURECHANGED must not reacquire a released display preview");
    terminal(MMS_E_CANCELLED);
    unchanged();

    stage="display-draft-transfer";
    begin(DraftPlan::Submit);
    move(true,2);
    DisplayReleaseCheck transfer{app,model,probe,id};
    Require(SetWindowSubclass(window,InspectDisplayRelease,1,reinterpret_cast<DWORD_PTR>(&transfer))!=FALSE,
            "observe an external transfer before input dispatch");
    const auto prior=SetCapture(other);
    RemoveWindowSubclass(window,InspectDisplayRelease,1);
    Require(prior==window&&GetCapture()==other&&transfer.observed&&
            probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_CAPTURE,
            "capture theft cancels without releasing the new owner's capture");
    ReleaseCapture();
    release(true);
    terminal(MMS_E_CANCELLED);
    unchanged();
    Require(transfer.restored,"a new owner cannot render the previous capture before the host receives the message");
    Require(transfer.read==MMS_E_STALE&&interrupted.read==MMS_E_STALE,
            "the old draft cannot be read during either form of synchronous capture loss");
    std::puts("Timeline DLL display transfer PASS: released and stolen capture reject stale reads and draws");

    stage="display-draft-geometry";
    RECT rect{};
    Require(GetWindowRect(window,&rect)!=FALSE,"read the hidden host window bounds");
    const auto resize=[&](int delta){
        Require(SetWindowPos(window,nullptr,0,0,rect.right-rect.left,rect.bottom-rect.top+delta,
                             SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE,"resize the captured host");
        HandleWindowSize(&app);
        Settle(app);
    };
    const auto retired=f.Region(grid);
    begin(DraftPlan::Submit);
    move(true,2);
    resize(64);
    terminal(MMS_E_CANCELLED);
    release(true);
    const auto geometryTrace=probe.Trace(3);
    Require(geometryTrace.events[2].kind==MMS_UI_POINTER_CANCEL&&
            geometryTrace.events[2].cancelReason==MMS_UI_CANCEL_STALE,
            "geometry retirement cancels once before the next pointer message");
    unchanged();
    f.Reject(retired,MMS_E_STALE);
    Require(!probe.inputRemove(region)&&!probe.geometryRelease(grid.handle),"release stale grid resources");
    resize(0);
    bind(owner.modelSlot);
    Require(grid.geometryRevision!=retired.geometryRevision,
            "returning to the same window bounds does not resurrect an old revision");
    f.Reject(retired,MMS_E_STALE);
    std::puts("Timeline DLL display geometry PASS: nested release, resize and restored bounds");

    {
        stage="display-draft-viewport";
        DisplayViewportCheck pixels(app);
        pixels.Capture(0);
        begin(DraftPlan::Submit);
        move(true,2);
        pixels.Capture(1);
        SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
        release(true);
        terminal(MMS_E_CANCELLED);
        pixels.Capture(2);
        unchanged();

        stage="display-draft-commit";
        begin(DraftPlan::Submit);
        move(true,2);
        move(false,3);
        release(true);
        f.CheckPoint(probe.Trace(4).events[3],region,MMS_UI_POINTER_UP,right.x,right.y);
        terminal(MMS_OK);
        Require(app.SceneRevision()!=before.view.sceneRevision,"only the final UP candidate publishes a scene edit");
        persistent(true,1,0);
        pixels.Capture(3);
        Require(!probe.displayDraftPlan(0,DraftPlan::Off,nullptr)&&!probe.inputRemove(region)&&
                !probe.geometryRelease(grid.handle),"retire the display editor and its geometry");
        bool firstUndo=true;
        for(unsigned command:{400u,401u,400u}){
            SendMessageW(window,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            Settle(app);
            persistent(command==401,unsigned(command==401),unsigned(command!=401));
            if(firstUndo){pixels.Capture(4);firstUndo=false;}
            Require(!display_preview::source&&viewport()==model.loadComplete,
                    "undo and redo do not revive an old display preview");
        }
    }
    // The native grid region is gone. Register a normal DLL surface, find
    // the exposed child at its published origin and send DOWN to that child.
    // Only the captured MOVE/UP are delivered to the main window.
    {
        stage="display-panel-mount";
        Require(!probe.displayPanel(1),"register a plugin-owned display surface and panel");
        Settle(app);
        constexpr char name[]="org.mms.test.uicatalog.display-panel";
        MmsUiTargetRefV1 target{H<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 panel{H<MmsUiGeometrySnapshotV1>()};
        Require(!probe.geometryResolve({name,sizeof(name)-1},&target)&&
                !probe.geometryAcquire(&target,0,&panel)&&target.element!=grid.target.element&&
                panel.geometryRevision&&panel.targetDpi,"resolve the panel independently of the grid");
        MmsUiTimelineViewV1 denied{H<MmsUiTimelineViewV1>()};
        Require(probe.timelineRead(&target,panel.geometryRevision,&denied)==MMS_E_UNSUPPORTED,
                "panel ownership grants no native timeline binding");
        const PointerFixture owned{window,probe,panel};
        const auto area=owned.Add(owned.Region(panel));
        constexpr int x=7,y=4,end=31;
        POINT at{LONG(panel.originPx.x)+x,LONG(panel.originPx.y)+y};
        Require(ClientToScreen(window,&at)!=FALSE,"map the panel press to screen coordinates");
        const auto root=WindowFromPoint(at);
        wchar_t caption[64]{};
        Require(root&&IsChild(window,root)&&IsWindowVisible(root)&&GetWindowTextW(root,caption,_countof(caption))&&
                !std::wcscmp(caption,L"Drag model visibility")&&ScreenToClient(root,&at)&&at.x==x&&at.y==y,
                "the actual mounted DLL child is foremost at the leased point");
        const auto revision=app.SceneRevision();
        const auto modified=app.state.sceneModified;
        double panelUs=0;
        for(bool cancel:{true,false}){
            stage=cancel?"display-panel-escape":"display-panel-commit";
            Require(!probe.displayDraftPlan(area,DraftPlan::Submit,&owner.object),"plan a display gesture by model identity");
            probe.Plan(area,true);
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
            const auto down=probe.Trace(1);
            owned.CheckPoint(down.events[0],area,MMS_UI_POINTER_DOWN,x,y);
            const auto previous=id;
            id=probe.displayDraftId();
            Require(id&&id!=previous&&down.capture==MMS_OK&&GetCapture()==window&&plugins::UiPointerActive(&app),
                    "a panel press grants one real host capture and a fresh display draft");
            if(cancel){
                SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
                Require(GetCapture()==window&&plugins::UiPointerActive(&app)&&probe.displayDraftId()==id,
                        "a delayed surface press cannot cancel or replace an active draft");
                const auto selector=GetDlgItem(window,panel::kMainComboModel);
                const auto selected=SendMessageW(selector,CB_GETCURSEL,0,0);
                RECT bounds{};
                Require(selected>=0&&SendMessageW(selector,CB_GETCOUNT,0,0)>1&&GetWindowRect(selector,&bounds),
                        "a model selector with another choice is present during the panel gesture");
                SendMessageW(selector,WM_MOUSEWHEEL,MAKEWPARAM(MK_LBUTTON,WORD(selected?WHEEL_DELTA:-WHEEL_DELTA)),
                             MAKELPARAM(bounds.left+2,bounds.top+2));
                Require(SendMessageW(selector,CB_GETCURSEL,0,0)==selected&&GetCapture()==window&&
                        plugins::UiPointerActive(&app)&&probe.displayDraftId()==id,
                        "a wheel delivered to the model selector cannot replace the panel draft's target");
                Require(!probe.inputMeasure(1,&count),"begin measuring the panel capture");
                const auto tick=std::chrono::steady_clock::now();
                for(unsigned i=0;i<samples;++i)owned.Send(WM_MOUSEMOVE,i%2?x:end,y,MK_LBUTTON);
                panelUs=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-tick).count();
                Require(!probe.inputMeasure(0,&count)&&count==samples,"all panel preview events reached the DLL");
            }
            owned.Send(WM_MOUSEMOVE,end,y,MK_LBUTTON);
            owned.CheckPoint(probe.Trace(2).events[1],area,MMS_UI_POINTER_MOVE,end,y);
            DisplayPreviewReply sample;
            Require(!probe.displayDraftRead(id,&sample.view,sample.ik,2,sample.parents,3)&&
                    sample.SameState(changed)&&sample.view.flags==changed.view.flags&&viewport()==delta.after&&
                    app.SceneRevision()==revision&&app.state.sceneModified==modified,
                    "the panel and viewport see the same isolated live display candidate");
            persistent(false,0,1);
            if(cancel)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
            owned.Send(WM_LBUTTONUP,end,y);
            Settle(app);
            const auto last=probe.Trace(3).events[2];
            if(cancel)Require(last.kind==MMS_UI_POINTER_CANCEL&&last.cancelReason==MMS_UI_CANCEL_ESCAPE&&
                              app.SceneRevision()==revision&&app.state.sceneModified==modified,
                              "panel Escape restores visibility without consuming redo or publishing a change");
            else{
                owned.CheckPoint(last,area,MMS_UI_POINTER_UP,end,y);
                Require(app.SceneRevision()!=revision,"panel release publishes the display edit");
            }
            terminal(cancel?MMS_E_CANCELLED:MMS_OK);
            persistent(!cancel,unsigned(!cancel),unsigned(cancel));
        }
        Require(!probe.displayDraftPlan(0,DraftPlan::Off,nullptr)&&!probe.inputRemove(area)&&
                !probe.displayPanel(0)&&!IsWindow(root),"unregister the region and destroy the panel before undo");
        Settle(app);
        owned.Reject(owned.Region(panel),MMS_E_STALE);
        Require(!probe.geometryRelease(panel.handle),"release the retired panel geometry");
        for(unsigned command:{400u,401u,400u}){
            SendMessageW(window,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);
            Settle(app);
            persistent(command==401,unsigned(command==401),unsigned(command!=401));
        }
        std::printf("Timeline DLL display panel PASS: %u previews, %.2f us/move, Escape, commit, teardown and undo/redo\n",
                    samples,panelUs/samples);
    }
    model.boneListPos=top;
    timeline_scroll::Set(app,first);
    PanelPaint(&app);
    Settle(app);
    std::printf("Timeline DLL display draft PASS: %u alternating previews, %.2f us/move, cancel, commit, undo and redo\n",
                samples,us/samples);

    // Keep the same plugin instance across a real PMM replacement. No model
    // reference from the initial gesture may be dereferenced after loading.
    stage="display-draft-reopen";
    const auto checkpoint=directory/L"display-before.pmm";
    const auto attempt=directory/L"display-blocked.pmm";
    Require(SaveSceneCopy(&app,checkpoint.c_str())&&!fs::exists(attempt),"save the two-key project before DOWN");
    const auto startLive=[&](const MmsModelSelectionV1& target,bool stop){
        auto& current=*mdl::Mdl(app.ModelSlot(target.modelSlot));
        current.boneListPos=0;
        timeline_scroll::Set(app,0);
        PanelPaint(&app);
        Settle(app);
        bind(target.modelSlot);
        Require(!probe.displayDraftPlan(region,DraftPlan::Submit,&target.object),
                "the current identity can start an independent display gesture");
        probe.Plan(region,true,false,false,0,stop);
        f.Send(WM_LBUTTONDOWN,press.x,press.y,MK_LBUTTON);
        f.Send(WM_MOUSEMOVE,right.x,right.y,MK_LBUTTON);
        const auto token=probe.displayDraftId();
        DisplayPreviewReply sample;
        display_preview::Frame frame(app,true);
        Require(token&&token!=id&&probe.Trace(2).capture==MMS_OK&&GetCapture()==window&&
                !probe.displayDraftRead(token,&sample.view,sample.ik,2,sample.parents,3)&&
                sample.view.visible==delta.after&&display_preview::Active(current)&&
                display_preview::Visible(current)==delta.after&&current.loadComplete==delta.before&&
                current.displayKeys[0].visible==delta.before,"the isolated viewport alone shows the preview");
        return token;
    };
    const auto revision=app.SceneRevision();
    const auto generation=app.SceneGeneration();
    id=startLive(owner,false);
    const auto originalTarget=grid.target;
    Require(!SaveSceneCopy(&app,attempt.c_str())&&!fs::exists(attempt)&&
            GetCapture()==window&&plugins::UiPointerActive(&app)&&viewport()==delta.after&&
            app.SceneRevision()==revision,"save during capture is refused without ending or recording the gesture");
    persistent(false,0,1);
    Require(LoadSceneFile(checkpoint.c_str()),"replace a PMM while the display gesture owns capture");
    Settle(app);
    const auto resetTrace=probe.Trace(3);
    MmsResult resetOutcome=MMS_E_FAILED;
    Require(resetTrace.events[2].kind==MMS_UI_POINTER_CANCEL&&resetTrace.events[2].cancelReason==MMS_UI_CANCEL_STALE&&
            !probe.displayDraftResult(id,&resetOutcome)&&resetOutcome==MMS_E_CANCELLED&&
            !display_preview::source&&!GetCapture()&&!plugins::UiPointerActive(&app)&&
            app.SceneGeneration()!=generation,"PMM replacement retires capture, result and render source exactly once");
    rejectRead(id,MMS_E_STALE,3);
    release(true);
    probe.Trace(3);
    f.Reject(f.Region(grid),MMS_E_STALE);
    Require(!probe.inputRemove(region)&&!probe.geometryRelease(grid.handle),"discard previous project input leases");
    ModelMembers freshMembers;
    const auto fresh=ReadMembers(probe,freshMembers);
    DisplayReply restored(fresh.object);
    Require(fresh.projectEpoch!=originalTarget.projectEpoch&&
            !probe.displayKeys(&restored.view,restored.rows,4,restored.ik,7,restored.parents,10)&&
            restored.view.projectEpoch==fresh.projectEpoch&&restored.view.keyCount==2&&
            restored.rows[0].visible==delta.before&&restored.rows[1].frame==60&&
            !history->UndoCount()&&!history->RedoCount(),"the new project has the saved keys and no inherited history");
    DisplayPreviewReply rejected;
    Require(probe.previewDisplayKeys(&request,&rejected.view,rejected.ik,2,rejected.parents,3)==MMS_E_STALE,
            "the old display candidate cannot be evaluated against the reopened file");
    std::puts("Timeline DLL display reopen PASS: save refused, capture cancelled, old geometry and candidate rejected");

    stage="display-draft-shutdown";
    id=startLive(fresh,true);
    Require(!probe.geometryRelease(grid.handle),"release the snapshot before stopping with active capture");
}
