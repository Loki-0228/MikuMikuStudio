// Host side of the ordinary timeline editor DLL. Only this fixture sends
// window messages and checks native keys independently of the plugin API.
POINT TimelineMovePoint(const PointerFixture& f,const MmsUiTimelineViewV1& view,int32_t frame,uint32_t row){
    MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
    Require(f.probe.timelineLocate(&view,frame,row,&cell)==MMS_OK&&cell.frame==frame&&cell.row==row,
            "resolve the requested visible timeline cell");
    const double scale=f.grid.targetDpi/96.;
    return {LONG(std::floor((cell.left+cell.right)*scale*.5)),
            LONG(std::floor((cell.top+cell.bottom)*scale*.5))};
}

void MeasureTimelineMoves(const PointerFixture& f,const MmsUiTimelineViewV1& view,MmsHandle token,
                          uint32_t row,int a,int b,const char* label){
    const auto left=TimelineMovePoint(f,view,a,row);
    const auto right=TimelineMovePoint(f,view,b,row);
    constexpr unsigned samples=128;
    uint32_t count=0;
    Require(f.probe.inputMeasure(1,&count)==MMS_OK,"start the timeline preview sample");
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<samples;++i){
        const auto p=i%2?right:left;
        f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
    }
    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    int32_t effective=0;
    Require(f.probe.inputMeasure(0,&count)==MMS_OK&&count==samples&&
            f.probe.moveRead(token,&effective)==MMS_OK&&effective==b,"all timeline preview samples reached the editor");
    std::printf("Timeline DLL %s: %u alternating previews, %.2f us/move\n",label,samples,us/samples);
}

#include "ui_marquee_checks.inc"
#include "ui_panel_marquee_checks.inc"
#include "ui_signed_rate_checks.inc"
#include "ui_authored_camera_value_checks.inc"

void CheckUnselectedAnchor(MMDApp& app,const PointerFixture& f,MmsHandle region,
                           const MmsUiTimelineViewV1& view,int frame,uint32_t row){
    const auto down=TimelineMovePoint(f,view,frame,row);
    const auto& probe=f.probe;
    uint32_t flags=91;
    Require(probe.timelineKey(&view,frame,row,&flags)==MMS_OK&&!flags&&
            probe.movePlan(region,DraftPlan::Unselected)==MMS_OK,
            "arm an existing movable key outside the current selection");
    probe.Plan(region,true);
    f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
    const auto press=probe.Trace(1);
    f.CheckPoint(press.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
    Require(press.capture==MMS_OK&&GetCapture()==app.MainWindow()&&plugins::UiPointerActive(&app)&&
            !probe.moveId()&&!negative_frames::BoundDragActive(&app),
            "the DLL captures the pointer but cannot implicitly select or drag the unmarked anchor");
    f.Send(WM_LBUTTONUP,down.x,down.y);
    const auto released=probe.Trace(2);
    f.CheckPoint(released.events[1],region,MMS_UI_POINTER_UP,down.x,down.y);
    flags=91;
    Require(!GetCapture()&&!plugins::UiPointerActive(&app)&&!negative_frames::BoundDragActive(&app)&&
            probe.timelineKey(&view,frame,row,&flags)==MMS_OK&&!flags,
            "release preserves the unselected key and drops input capture");
    std::printf("Timeline DLL unselected PASS: frame=%d row=%u begin=MMS_E_CONFLICT\n",frame,row);
}

template<class Select>
void CheckNativeCurveSelection(MMDApp& app,const Probe& probe,MmsSelectionKeyV1 key,Select select){
    stage="native-selection-curve";
    const auto original=ExpectTimelineKeys(app,probe,{key});
    MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
    Require(probe.curveParameters(&p)==MMS_OK&&p.mode==MMS_UI_CURVE_RATE&&p.selectedCount==1,
            "start with a single editable positive key");
    const auto scene=app.SceneRevision();
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    // Neither a subscription nor a fresh parameter read may republish B before preview.
    select();
    const auto changed=ReadTimelineSelection(app,probe);
    Require(changed.selectionRevision!=original.selectionRevision,"the native action changed the selection");
    MmsUiGeometryPointV1 result{311,312};
    const auto preview=probe.parameterPreview(&p,MMS_UI_CURVE_FIRST,&p.controls[0],&result);
    ChooseTimelineKeys(app,probe,changed,MMS_SELECTION_REPLACE,{key});
    const auto restored=ExpectTimelineKeys(app,probe,{key});
    const auto apply=probe.parameterCommand(&p,MMS_UI_CURVE_FIRST,&p.controls[0],DraftPlan::Submit);
    std::printf("Curve DLL native selection kind=%u count=%u preview=%d reapplied=%d\n",key.kind,changed.keyCount,preview,apply);
    Require((preview==MMS_E_NOT_READY||preview==MMS_E_STALE)&&result.x==311&&result.y==312&&apply==MMS_E_STALE,
            "retire the original handle across an unobserved selection change and restore");
    Require(restored.selectionRevision!=changed.selectionRevision&&app.SceneRevision()==scene&&
            history->UndoCount()==undo&&history->RedoCount()==redo,"native reselection preserves both branches");
}

void CheckPluginTimelineMove(MMDApp& app){
    namespace nf=negative_frames;
    stage="plugin-timeline-setup";
    const auto main=app.MainWindow();
    const Probe probe;
    auto* history=plugins::NativeHistory(&app);
    Require(history&&!plugins::BoundNativePoseHistory(&app)&&app.CameraMode()&&app.CameraKeys()&&
            app.CameraKeys()[0].next&&!nf::Count(&app),"a fresh imported camera and the ordinary history are available");
    const auto initial=app.CameraKeys()[app.CameraKeys()[0].next];
    Require(initial.selected&&initial.frame==33&&!initial.next,"the imported VMD key is the only camera selection");
    const auto first=app.TimelineStartFrame();
    const auto sidebar=app.SidebarWidth();
    const auto ratio=app.SidebarRatio();
    RECT outer{},client{};
    Require(GetWindowRect(main,&outer)&&GetClientRect(main,&client),"remember the original host geometry");
    const int width=outer.right-outer.left,height=outer.bottom-outer.top;
    const auto resize=[&](int pixels){
        Require(SetWindowPos(main,nullptr,0,0,pixels,height,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)&&
                GetClientRect(main,&client),"resize only the hidden desktop's own timeline host");
    };
    // Keep both signs and all pointer positions visible in one grid. The
    // DLL obtains the new cell boundaries exclusively from the public view.
    const int wide=MainPanelLayout(&app,client.bottom).Pixels(720);
    const int extra=std::max(0,wide+160-int(client.right));
    if(extra)resize(width+extra);
    Require(client.right>wide,"a complete cross-zero interval fits in the fixture window");
    app.SidebarWidth()=wide;
    app.SidebarRatio()=float(double(wide)/client.right);
    HandleWindowSize(&app);
    constexpr int scroll=-4;
    timeline_scroll::Set(app,scroll);
    PanelPaint(&app);
    Settle(app);
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    {
        Snapshot catalog(probe);
        const auto& entry=Entry(catalog.value,geometryIds[0]);
        Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"acquire the widened timeline grid");
    }
    const PointerFixture f{main,probe,g};
    const auto read=[&]{
        MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
        Require(probe.timelineRead(&g.target,g.geometryRevision,&view)==MMS_OK&&view.part==MMS_UI_TIMELINE_GRID&&
                view.firstFrame==scroll&&view.columnCount>42&&view.modelSlot==UINT32_MAX,
                "the timeline grid covers both signed destinations");
        return view;
    };
    CheckNativeCurveSelection(app,probe,CameraSelection(33),[&]{
        const auto root=TimelineMovePoint(f,read(),0,0);
        f.Send(WM_LBUTTONDOWN,root.x,root.y,MK_LBUTTON);
        Require(nf::BoundDragActive(&app)&&app.SelectionBoxDragging(),"the native click enters controlled movement");
        f.Send(WM_LBUTTONUP,root.x,root.y);
        ExpectTimelineKeys(app,probe,{CameraSelection(0)});
    });
    const auto region=f.Add(f.Region(g));
    const auto keyAt=[&](int frame){
        const auto view=read();
        uint32_t flags=57;
        const auto rc=probe.timelineKey(&view,frame,0,&flags);
        if(rc!=MMS_OK)std::printf("Timeline key: frame=%d result=%d\n",frame,rc);
        Require(rc==MMS_OK,"resolve an actual committed camera key through the DLL");
        return flags;
    };
    const auto empty=[&](int frame){
        const auto view=read();
        uint32_t flags=57;
        Require(probe.timelineKey(&view,frame,0,&flags)==MMS_E_NOT_FOUND&&flags==57,
                "an empty camera cell cannot supply a key or modify the caller's flags");
    };
    const auto command=[&](int id){
        SendMessageW(main,WM_COMMAND,id,0);
        Settle(app);
        timeline_scroll::Set(app,scroll);
        PanelPaint(&app);
    };
    const auto committed=[&](int frame){
        const auto* keys=app.CameraKeys();
        Require(keys&&!keys[0].selected&&!keys[0].frame&&(keyAt(0)&MMS_UI_TIMELINE_KEY_FIXED)&&
                keyAt(frame)==MMS_TIMELINE_SELECTED,"the fixed root stays separate from the selected signed key");
        if(frame>0){
            Require(keys[0].next&&!nf::Count(&app),"exactly one camera key remains in positive storage");
            auto actual=keys[keys[0].next];
            Require(actual.frame==unsigned(frame),"native camera key reached the expected frame");
            actual.frame=initial.frame;
            Require(!std::memcmp(&actual,&initial,sizeof(actual)),"retiming preserves the complete camera payload");
        }else{
            std::vector<nf::RegisteredCameraKey> signedKeys;
            nf::VisitRegisteredCameraKeys(app,&signedKeys,[](void* out,const nf::RegisteredCameraKey& key){
                static_cast<std::vector<nf::RegisteredCameraKey>*>(out)->push_back(key);
            });
            Require(!keys[0].next&&signedKeys.size()==1&&signedKeys[0].frame==frame&&signedKeys[0].selected&&
                    signedKeys[0].nativeControls&&!signedKeys[0].curveOverride&&
                    !std::memcmp(signedKeys[0].interpolation.data(),initial.interpolation,sizeof(initial.interpolation))&&
                    signedKeys[0].values[0]==initial.eye[0]&&signedKeys[0].values[6]==initial.distance,
                    "the selected negative camera key retains its native timing and pose");
        }
    };
    const auto globalView=read();
    for(uint32_t row=0;row<4;++row){
        uint32_t root=0;
        Require(probe.timelineKey(&globalView,0,row,&root)==MMS_OK&&(root&MMS_UI_TIMELINE_KEY_FIXED),
                "camera, light, shadow and gravity roots are fixed");
    }
    committed(33);
    empty(32);empty(-2);
    const auto frame=app.CurrentFrame();
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto dirty=app.state.sceneModified;
    const auto revision=app.SceneRevision();
    const auto unchanged=[&]{
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&app.CurrentFrame()==frame&&
                app.SceneRevision()==revision&&app.state.sceneModified==dirty,
                "the timeline preview has no scene, history or playhead side effects");
        committed(33);
    };
    MmsHandle token=0;
    MmsUiTimelineViewV1 bound{};
    const auto begin=[&](int source,DraftPlan plan,uint32_t failEvent=0){
        bound=read();
        const auto down=TimelineMovePoint(f,bound,source,0);
        Require(probe.movePlan(region,plan)==MMS_OK,"arm the ordinary DLL key editor");
        probe.Plan(region,true,false,false,failEvent);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto previous=token;
        token=probe.moveId();
        MmsResult outcome=52;
        Require(token&&token!=previous&&trace.capture==MMS_OK&&GetCapture()==main&&plugins::UiPointerActive(&app)&&
                !app.SelectionBoxDragging()&&probe.moveResult(token,&outcome)==MMS_E_BUSY&&outcome==52,
                "the plugin owns capture without starting another native pointer path");
        if(previous)Require(probe.moveResult(previous,&outcome)==MMS_E_STALE&&outcome==52,
                            "only the latest timeline result is retained");
    };
    const auto move=[&](int source,int to,int effective,unsigned count){
        const auto p=TimelineMovePoint(f,bound,to,0);
        f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(count).events[count-1],region,MMS_UI_POINTER_MOVE,p.x,p.y);
        int32_t actual=999;
        const auto status=probe.moveRead(token,&actual);
        if(status||actual!=effective)std::printf("Timeline preview: status=%d got=%d expected=%d\n",status,actual,effective);
        Require(status==MMS_OK&&actual==effective&&nf::NativeDragOffset(&app)==effective-source&&
                GetCapture()==main&&!app.MessageSeen(),"the DLL's effective frame follows snapping and host constraints");
        if(source>0)Require(app.state.rowHitBand0[effective-scroll]>0&&
                            (effective==source||app.state.rowHitBand0[source-scroll]<=0),
                            "native painted camera marker and effective draft agree");
    };
    const auto release=[&](int to){
        const auto p=TimelineMovePoint(f,bound,to,0);
        f.Send(WM_LBUTTONUP,p.x,p.y);
        Settle(app);
        timeline_scroll::Set(app,scroll);
    };
    const auto terminal=[&](MmsResult expected){
        MmsResult outcome=71;
        const auto rc=probe.moveResult(token,&outcome);
        if(rc||outcome!=expected)std::printf("Timeline result: status=%d outcome=%d expected=%d\n",rc,outcome,expected);
        int32_t retired=22;
        Require(rc==MMS_OK&&outcome==expected&&probe.moveRead(token,&retired)==MMS_E_STALE&&retired==22&&
                !GetCapture()&&!plugins::UiPointerActive(&app)&&!nf::BoundDragActive(&app)&&!nf::NativeDragOffset(&app),
                "retiring a timeline move clears its preview and releases its capture");
    };
    stage="plugin-timeline-empty-selection";
    {
        const auto index=app.CameraKeys()[0].next;
        CheckTimelineSelectionCommands(app,probe);
        CheckSelectionNotifications(app,probe);
        CheckCameraMarquee(app,f,region);
        CheckUnselectedAnchor(app,f,region,read(),33,0);
        Require(!app.CameraKeys()[0].selected&&!app.CameraKeys()[index].selected&&
                app.CameraKeys()[0].next==index,"a plain draft request does not select a camera key");
    }
    stage="plugin-timeline-cancel";
    SelectionNotifications notifications{app,probe};
    notifications.Start();
    begin(33,DraftPlan::Select);
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    Require(probe.moveGuards(region)==MMS_OK,"reject worker and off-callback draft writes");
    Require(history->CheckNativeEdit()==MMS_E_BUSY,"timeline gesture blocks competing journal writes");
    MeasureTimelineMoves(f,bound,token,0,32,36,"camera");
    move(33,35,36,2);unchanged();
    notifications.Silent();
    SendMessageW(main,WM_KEYDOWN,VK_ESCAPE,0);
    release(37);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_ESCAPE,"Escape consumes the trailing release");
    terminal(MMS_E_CANCELLED);
    const auto cancelledSelection=ExpectTimelineKeys(app,probe,{});
    notifications.Silent();
    Require(!keyAt(33),"cancelling the provisional camera selection restores the unmarked key");
    begin(33,DraftPlan::Select,MMS_UI_POINTER_UP);
    move(33,35,36,2);
    release(37);
    terminal(MMS_E_CANCELLED);
    const auto failed=ExpectTimelineKeys(app,probe,{});
    notifications.Silent();
    notifications.Stop();
    Require(probe.Trace(4).events[3].cancelReason==MMS_UI_CANCEL_ERROR&&
            failed.selectionRevision!=cancelledSelection.selectionRevision&&!keyAt(33),
            "a failed release restores the old marks without reviving the old revision");
    ChooseTimelineKeys(app,probe,failed,MMS_SELECTION_REPLACE,{CameraSelection(33)});
    unchanged();
    Require(history->CheckNativeEdit()==MMS_OK,"cancelling a timeline gesture releases the journal");

    // Simulate a selection change that did not bump geometry or journal
    // revisions. The release proof must still reject the old source.
    begin(33,DraftPlan::Submit);
    move(33,35,36,2);
    auto& selected=app.CameraKeys()[app.CameraKeys()[0].next].selected;
    const auto mark=selected;
    selected=0;
    int32_t staleFrame=57;
    Require(probe.moveRead(token,&staleFrame)==MMS_E_STALE&&staleFrame==57,
            "a stale selection cannot report the last effective position");
    const auto another=TimelineMovePoint(f,bound,37,0);
    f.Send(WM_MOUSEMOVE,another.x,another.y,MK_LBUTTON);
    Require(!GetCapture()&&!nf::BoundDragActive(&app),"invalid selection retires the preview before release");
    release(37);
    MmsResult refused=MMS_OK;
    Require(probe.moveResult(token,&refused)==MMS_OK&&(refused==MMS_E_STALE||refused==MMS_E_CANCELLED)&&
            !GetCapture()&&!nf::BoundDragActive(&app)&&app.CameraKeys()[app.CameraKeys()[0].next].frame==33,
            "revalidate actual selection after capture release before committing a cached range");
    app.CameraKeys()[app.CameraKeys()[0].next].selected=mark;
    PanelPaint(&app);
    unchanged();

    begin(33,DraftPlan::Submit);
    move(33,31,32,2);
    const auto late=TimelineMovePoint(f,bound,37,0);
    timeline_scroll::Set(app,scroll+1);
    timeline_scroll::Set(app,scroll);
    f.Send(WM_LBUTTONUP,late.x,late.y);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_STALE,"scrolling away and back cancels a stale release");
    uint32_t flags=57;
    Require(probe.timelineKey(&bound,33,0,&flags)==MMS_E_STALE&&flags==57,"old key queries retire with the viewport");
    terminal(MMS_E_CANCELLED);unchanged();

    for(const auto plan:{DraftPlan::Omit,DraftPlan::MissingFinal,DraftPlan::Cancel,DraftPlan::FailAfterSubmit,DraftPlan::Unchanged}){
        begin(33,plan);
        move(33,35,36,2);
        release(37);
        const bool cancelled=plan==DraftPlan::Cancel||plan==DraftPlan::FailAfterSubmit;
        const auto trace=probe.Trace(cancelled?4:3);
        Require(trace.events[2].kind==MMS_UI_POINTER_UP&&(!cancelled||trace.events[3].cancelReason==
                (plan==DraftPlan::Cancel?MMS_UI_CANCEL_RELEASE:MMS_UI_CANCEL_ERROR)),
                "only a successful complete timeline request may commit");
        terminal(plan==DraftPlan::Unchanged?MMS_OK:MMS_E_CANCELLED);unchanged();
    }
    stage="plugin-timeline-commit";
    notifications.Start();
    ChooseTimelineKeys(app,probe,ExpectTimelineKeys(app,probe,{CameraSelection(33)}),MMS_SELECTION_CLEAR,{});
    ExpectTimelineKeys(app,probe,{});
    notifications.Changed();
    // The single click accepts a provisional selection without a history entry.
    begin(33,DraftPlan::Select);
    notifications.Silent();
    release(33);
    terminal(MMS_OK);unchanged();
    notifications.Changed();
    ChooseTimelineKeys(app,probe,ExpectTimelineKeys(app,probe,{CameraSelection(33)}),MMS_SELECTION_CLEAR,{});
    notifications.Changed();
    begin(33,DraftPlan::Select);
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    move(33,35,36,2);move(33,31,32,3);unchanged();
    release(37);
    Require(probe.Trace(4).events[3].kind==MMS_UI_POINTER_UP,"the last event supplies the final destination");
    terminal(MMS_OK);committed(38);empty(33);
    notifications.Changed();
    ExpectTimelineKeys(app,probe,{CameraSelection(38)});
    Require(history->UndoCount()==undo+1&&!history->RedoCount()&&
            history->NextKind(false)==plugins::HistoryKind::Global,"one ordinary global timeline history entry");
    command(400);committed(33);empty(38);
    notifications.Changed();
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    Require(history->UndoCount()==undo&&history->RedoCount()==1,"one undo restores the imported frame");
    command(401);committed(38);
    notifications.Changed();
    ExpectTimelineKeys(app,probe,{CameraSelection(38)});
    Require(history->UndoCount()==undo+1&&!history->RedoCount(),"one redo restores the snapped destination");
    command(400);committed(33);
    notifications.Changed();
    notifications.Stop();
    std::puts("Timeline DLL selection delivery PASS: marquee, provisional cancel, click, commit, undo and redo");
    std::puts("Timeline DLL selection camera PASS: empty to capture, Escape restores empty, select and move, undo and redo");
    std::puts("Timeline DLL camera PASS: cancel, stale, missing/failed commit, snapped 33 -> 38, undo and redo");

    stage="plugin-timeline-signed";
    MmsUiCurveParametersV1 prior{H<MmsUiCurveParametersV1>()};
    Require(probe.curveParameters(&prior)==MMS_OK,"read the last positive camera selection");
    const auto linear=[&]{return IsWindowEnabled(GetDlgItem(main,panel::kCurveLinearButton))!=0;};
    Require(linear(),"positive camera presets are available before the drag");
    begin(33,DraftPlan::Submit);
    move(33,0,1,2);
    move(33,-1,-2,3);
    committed(33);empty(-2);
    release(-1);terminal(MMS_OK);committed(-2);empty(33);
    Require(linear(),"a migrated native key keeps its editable incoming controls");
    ExpectTimelineKeys(app,probe,{CameraSelection(-2)});
    SelectionNotifications crossed{app,probe};
    crossed.Start();
    const auto negative=crossed.Curve();
    Require(negative.selectedCount==1&&negative.mode==MMS_UI_CURVE_RATE&&negative.channel==0&&
            negative.curveRevision!=prior.curveRevision&&
            !std::memcmp(prior.controls,negative.controls,sizeof(negative.controls))&&
            probe.parameterCommand(&prior,MMS_UI_CURVE_FIRST,&prior.controls[0],DraftPlan::Submit)==MMS_E_STALE,
            "migration preserves control values but retires the positive source");
    const MmsUiGeometryPointV1 request{31,83};
    MmsUiGeometryPointV1 effective{};
    Require(probe.parameterPreview(&negative,MMS_UI_CURVE_FIRST,&request,&effective)==MMS_OK&&
            effective.x==request.x&&effective.y==request.y&&
            probe.parameterCommand(&negative,MMS_UI_CURVE_FIRST,&request,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED,
            "preview and discard an edit from the signed selection notification");
    committed(-2);
    Require(history->UndoCount()==undo+1&&!history->RedoCount(),"one history entry transfers a key across zero");
    Require(probe.parameterCommand(&negative,MMS_UI_CURVE_FIRST,&request,DraftPlan::Submit)==MMS_OK,
            "the DLL edits a native camera key before frame zero");
    const auto checkSigned=[&](unsigned x,unsigned y,unsigned count){
        MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
        Require(probe.curveParameters(&p)==MMS_OK&&p.controls[0].x==x&&p.controls[0].y==y&&
                history->UndoCount()==undo+count&&app.CurrentFrame()==frame,"read the signed curve and history");
        crossed.Silent();
    };
    checkSigned(31,83,2);
    command(panel::kCurveCopyButton);
    command(panel::kCurveLinearButton);
    checkSigned(20,20,3);
    command(panel::kCurvePasteButton);
    checkSigned(31,83,4);
    command(400);checkSigned(20,20,3);
    command(400);checkSigned(31,83,2);
    command(400);committed(-2);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_ADD,{CameraSelection(0)});
    crossed.Changed();
    const auto mixed=ReadTimelineSelection(app,probe);
    Require(mixed.keyCount==2&&linear(),"a signed and fixed-root selection accepts a single preset transaction");
    const auto rootKey=app.CameraKeys()[0];
    command(panel::kCurvePasteButton);
    checkSigned(31,83,2);
    Require(app.CameraKeys()[0].interpolation[0][0]==31&&app.CameraKeys()[0].interpolation[1][0]==83,
            "one paste reaches both the signed and the positive root");
    command(400);
    Require(!std::memcmp(&rootKey,&app.CameraKeys()[0],sizeof(rootKey)),"undo restores the complete camera root");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REMOVE,{CameraSelection(0)});
    crossed.Changed();
    committed(-2);
    crossed.Stop();
    Require(history->UndoCount()==undo+1&&history->RedoCount()==1,"only the move remains applied");
    std::puts("Curve DLL native signed camera PASS: migrated handle, copy, linear, paste, mixed root and undo");
    command(400);committed(33);empty(-2);
    command(401);committed(-2);
    begin(-2,DraftPlan::Submit);
    move(-2,0,-1,2);
    committed(-2);
    release(3);terminal(MMS_OK);committed(4);empty(-2);
    Require(linear(),"DLL release restores the positive controls without a fresh parameter read");
    Require(history->UndoCount()==undo+2&&!history->RedoCount(),"negative-origin drag returns to positive storage");
    // Replay the selected camera anchor's 4 -> 6 -> 4 path from the original
    // host. A temporary DLL overlay and the native icon share this binding.
    const auto overlay=TimelineMovePoint(f,read(),6,0);
    const auto background=f.Pixel(overlay.x,overlay.y);
    Require(background!=kPreview&&probe.paintPreviewRegion(region,kOpaque|kPreview)==MMS_OK,
            "enable timeline overlay during a business gesture");
    begin(4,DraftPlan::Submit);
    move(4,6,6,2);
    f.ExpectPixel(overlay.x,overlay.y,kPreview);
    committed(4);empty(6);
    move(4,4,4,3);
    f.ExpectPixel(overlay.x,overlay.y,background);
    release(4);terminal(MMS_OK);committed(4);
    Require(probe.paintPreviewRegion(0,0)==MMS_OK&&history->UndoCount()==undo+2,
            "returning the preview to the anchor leaves no journal entry");
    std::puts("Timeline DLL reference PASS: camera row=0 effective=4,6,4 committed=4,4,4 overlay=on,off");
    command(400);committed(-2);
    command(400);committed(33);
    Require(history->UndoCount()==undo&&app.CurrentFrame()==frame,"restore the VMD source before curve editing");
    std::puts("Timeline DLL signed camera PASS: 33 -> -2 -> 4, fixed zero, original payload and selection");

    stage="plugin-timeline-resize";
    Require(probe.movePlan(0,DraftPlan::Off)==MMS_OK,"retire the movement tool before a new marquee");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
    SelectionNotifications reflow{app,probe};
    reflow.Start();
    reflow.Curve(MMS_E_NOT_READY);
    {
        MarqueeGesture box{app,f,region};
        box.Press(32,0,MMS_SELECTION_REPLACE);
        const auto end=box.At(33,0);
        box.Move(end,{32,33,0,0},{CameraSelection(33)});
        box.Finish(end,MMS_OK,0,{CameraSelection(33)});
        box.Disarm();
    }
    reflow.Changed();
    const auto frozen=reflow.Curve();
    const auto beforeResize=history->RedoCount();
    begin(33,DraftPlan::Submit);
    move(33,35,36,2);
    Require(SetWindowPos(main,nullptr,0,0,width+extra,height+64,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE),
            "reflow a live timeline gesture");
    HandleWindowSize(&app);
    PumpOwn();
    f.Send(WM_LBUTTONUP,late.x,late.y);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_STALE&&
            probe.timelineKey(&bound,33,0,&flags)==MMS_E_STALE&&history->RedoCount()==beforeResize&&
            history->UndoCount()==undo&&app.CameraKeys()[app.CameraKeys()[0].next].frame==33,
            "a real layout change cancels a move without losing redo");
    terminal(MMS_E_CANCELLED);
    reflow.Silent();
    const auto resized=reflow.Curve();
    const MmsUiGeometryPointV1 target{27,61};
    MmsUiGeometryPointV1 fitted{};
    Require(!std::memcmp(&resized,&frozen,sizeof(frozen))&&
            probe.parameterPreview(&frozen,MMS_UI_CURVE_FIRST,&target,&fitted)==MMS_OK&&
            fitted.x==target.x&&fitted.y==target.y&&
            probe.parameterCommand(&frozen,MMS_UI_CURVE_FIRST,&target,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED&&
            history->UndoCount()==undo&&history->RedoCount()==beforeResize,
            "a new layout invalidates the pointer mapping but preserves the unmodified numeric source");
    const auto verifyEdit=[&](bool edited){
        auto expected=initial;
        if(edited){
            expected.interpolation[0][0]=27;
            expected.interpolation[1][0]=61;
        }
        const auto& key=app.CameraKeys()[app.CameraKeys()[0].next];
        Require(!std::memcmp(&key,&expected,sizeof(key))&&app.CurrentFrame()==frame&&
                history->UndoCount()==undo+edited&&history->RedoCount()==size_t(!edited),
                "only the requested camera handle changes in one shared history step");
        reflow.Silent();
    };
    Require(probe.parameterCommand(&frozen,MMS_UI_CURVE_FIRST,&target,DraftPlan::Submit)==MMS_OK,
            "commit the numeric edit from the marquee event after reflow");
    verifyEdit(true);
    for(int id:{400,401,400}){
        command(id);
        verifyEdit(id==401);
    }
    reflow.Stop();
    std::puts("Curve DLL reflow PASS: marquee event, capture cancelled, numeric edit, undo and redo");
    Require(probe.movePlan(0,DraftPlan::Off)==MMS_OK&&probe.inputRemove(region)==MMS_OK&&
            probe.geometryRelease(g.handle)==MMS_OK,"release the timeline editing region and lease");
    resize(width);
    app.SidebarWidth()=sidebar;
    app.SidebarRatio()=ratio;
    timeline_scroll::Set(app,first);
    HandleWindowSize(&app);
    PanelPaint(&app);
    Settle(app);
    CheckAuthoredCameraValue(app,probe);
}

#include "ui_panel_bone_move_checks.inc"
void CheckPluginModelMove(MMDApp& app,unsigned bone){
    namespace nf=negative_frames;
    stage="plugin-timeline-bone";
    auto* raw=app.SelectedModel();
    auto& model=*mdl::Mdl(raw);
    const auto window=app.MainWindow();
    const auto first=app.TimelineStartFrame(),width=app.SidebarWidth();
    const auto ratio=app.SidebarRatio();
    RECT client{};
    GetClientRect(window,&client);
    const auto wide=MainPanelLayout(&app,client.bottom).Pixels(550);
    Require(client.right>wide,"room for the model timeline in the isolated desktop");
    app.SidebarWidth()=wide;
    app.SidebarRatio()=float(double(wide)/client.right);
    HandleWindowSize(&app);
    model.boneListPos=0;
    for(unsigned group=0;group<model.groupCount;++group)mdl::DisplayGroups(raw)[group].flags=1;
    PostLanguageSweep(&app);
    constexpr int scroll=-12;
    timeline_scroll::Set(app,scroll);
    Require(nf::RegisterBone(raw,bone,-10)&&nf::RegisterBone(raw,bone,-6),"register a moving and a stationary negative bone key");
    PanelPaint(&app);
    Settle(app);
    Probe probe;
    MmsUiGeometrySnapshotV1 geometry{H<MmsUiGeometrySnapshotV1>()};
    {
        Snapshot snapshot(probe);
        const auto& entry=Entry(snapshot.value,geometryIds[0]);
        Require(probe.geometryAcquire(&entry.target,0,&geometry)==MMS_OK,"lease the model grid");
    }
    PointerFixture f{window,probe,geometry};
    const auto region=f.Add(f.Region(geometry));
    const auto read=[&]{
        MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
        Require(probe.timelineRead(&geometry.target,geometry.geometryRevision,&view)==MMS_OK&&
                view.modelSlot==0&&view.firstFrame==scroll&&view.columnCount>30,"the signed model interval fits the grid");
        return view;
    };
    const auto initial=read();
    uint32_t row=UINT32_MAX,families=0;
    SelectedTimelineKeys roots;
    for(unsigned i=0;i<initial.rowCount;++i){
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        Require(probe.timelineLocate(&initial,0,i,&cell)==MMS_OK,"enumerate a real grid row");
        if(cell.kind==MMS_TIMELINE_BONE&&cell.index==bone)row=i;
        if(cell.kind==MMS_TIMELINE_BONE||cell.kind==MMS_TIMELINE_DISPLAY||cell.kind==MMS_TIMELINE_MORPH){
            uint32_t flags=0;
            Require(probe.timelineKey(&initial,0,i,&flags)==MMS_OK&&(flags&MMS_UI_TIMELINE_KEY_FIXED),
                    "visible model tracks expose a fixed root");
            if(!(families&(1u<<cell.kind)))roots.push_back({cell.kind,cell.ownerSlot,cell.index,0,0});
            families|=1u<<cell.kind;
        }
    }
    std::printf("Timeline DLL model roots: mask=0x%x\n",families);
    Require(row!=UINT32_MAX,"the published row identifies the movable signed bone");
    const auto index=model.boneKeys[bone].next;
    Require(index&&model.boneKeys[index].frame==12&&model.boneKeys[index].allocated,
            "the same bone also has a selected positive key");
    const auto source=model.boneKeys[index];
    auto* history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto revision=app.SceneRevision();
    const auto frame=app.CurrentFrame();
    const auto dirty=app.state.sceneModified;
    const auto identity=[&](int at){return MmsSelectionKeyV1{MMS_TIMELINE_BONE,initial.modelSlot,bone,at,0};};
    const auto pair=[&](int delta){return SelectedTimelineKeys{identity(-10+delta),identity(12+delta)};};
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,roots);
    auto selectedRoots=ExpectTimelineKeys(app,probe,roots);
    ChooseTimelineKeys(app,probe,selectedRoots,MMS_SELECTION_REPLACE,pair(0));
    const auto beforeScroll=ExpectTimelineKeys(app,probe,pair(0));
    MeasureTimelineSelection(probe,beforeScroll,"model");
    timeline_scroll::Set(app,1000);
    PanelPaint(&app);
    Require(ExpectTimelineKeys(app,probe,pair(0)).selectionRevision==beforeScroll.selectionRevision,
            "scrolling both keys out of the grid does not lose or invalidate the active selection");
    timeline_scroll::Set(app,scroll);
    PanelPaint(&app);
    const auto check=[&](int delta){
        ExpectTimelineKeys(app,probe,pair(delta));
        const auto view=read();
        uint32_t flags=0;
        Require(probe.timelineKey(&view,-10+delta,row,&flags)==MMS_OK&&flags==MMS_TIMELINE_SELECTED&&
                probe.timelineKey(&view,12+delta,row,&flags)==MMS_OK&&flags==MMS_TIMELINE_SELECTED&&
                probe.timelineKey(&view,-6,row,&flags)==MMS_OK&&!flags,
                "both signs move together while the adjacent unselected key stays fixed");
        auto key=model.boneKeys[index];
        Require(key.frame==unsigned(12+delta)&&nf::Count(&app)==2&&app.CurrentFrame()==frame,
                "bone movement does not seek or insert extra keys");
        key.frame=source.frame;
        Require(!std::memcmp(&key,&source,sizeof(key)),"preserve every other positive bone key field");
    };
    check(0);
    CheckModelMarquee(app,f,region,row,bone);
    check(0);
    CheckUnselectedAnchor(app,f,region,read(),-6,row);
    check(0);
    Require(history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==revision&&
            app.state.sceneModified==dirty,"refusing an unmarked bone anchor preserves both marked keys and history");
    SelectionNotifications notifications{app,probe};
    notifications.Start();
    for(bool abort:{true,false}){
        if(abort){
            ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{identity(-6)});
            ExpectTimelineKeys(app,probe,{identity(-6)});
        }else{
            ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
            ExpectTimelineKeys(app,probe,{});
        }
        notifications.Changed();
        const auto view=read();
        const auto at=[&](int number){return TimelineMovePoint(f,view,number,row);};
        const auto down=at(-10),motion=at(-7),last=at(-5);
        Require(probe.movePlan(region,DraftPlan::Select,12)==MMS_OK,"arm signed selection and movement on the same press");
        probe.Plan(region,true);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto token=probe.moveId();
        Require(token&&GetCapture()==window&&probe.Trace(1).capture==MMS_OK,"capture the newly selected negative bone key");
        check(0);
        if(abort)MeasureTimelineMoves(f,view,token,row,-10,-8,"mixed bone");
        f.Send(WM_MOUSEMOVE,motion.x,motion.y,MK_LBUTTON);
        int32_t effective=0;
        Require(probe.moveRead(token,&effective)==MMS_OK&&effective==-8&&nf::NativeDragOffset(&app)==2&&
                app.state.rowHitBone[200*(14-scroll)+row]==int(index),"negative anchor previews the positive marker at the same offset");
        check(0);
        Require(!app.MessageSeen()&&app.SceneRevision()==revision&&app.state.sceneModified==dirty&&
                history->UndoCount()==undo&&history->RedoCount()==redo,"model preview leaves scene and history intact");
        if(abort)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,last.x,last.y);
        Settle(app);
        MmsResult outcome=55;
        const auto rc=probe.moveResult(token,&outcome);
        if(rc||outcome!=(abort?MMS_E_CANCELLED:MMS_OK))std::printf("Timeline model outcome rc=%d result=%d\n",rc,outcome);
        Require(!GetCapture()&&!nf::BoundDragActive(&app)&&rc==MMS_OK&&outcome==(abort?MMS_E_CANCELLED:MMS_OK),
                "model draft reports its terminal result");
        if(abort){
            ExpectTimelineKeys(app,probe,{identity(-6)});
            notifications.Silent();
            Require(model.boneKeys[index].frame==12&&!model.boneKeys[index].allocated&&
                    history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==revision&&
                    app.state.sceneModified==dirty,"Escape restores the unrelated prior selection without editing the model");
        }else{
            check(3);
            notifications.Changed();
        }
    }
    Require(history->UndoCount()==undo+1&&history->NextKind(false)==plugins::HistoryKind::Model,
            "one shared edit covers both signs");
    for(int id:{400,401,400}){
        SendMessageW(window,WM_COMMAND,id,0);
        Settle(app);
        timeline_scroll::Set(app,scroll);
        PanelPaint(&app);
        check(id==400?0:3);
        notifications.Changed();
    }
    notifications.Stop();
    std::puts("Timeline DLL bone notification PASS: signed pair, provisional cancel, undo and redo");
    CheckFoldedMove(app,f,region,bone);
    check(0);
    MmsUiCurveSettingsV1 settings{H<MmsUiCurveSettingsV1>()};
    Require(probe.curveSettings(&settings)==MMS_OK,"read bone editor before changing mode");
    auto value=settings.options;
    value.mode=MMS_UI_CURVE_VALUE;
    Require(probe.settingsCommand(&settings,&value,DraftPlan::Submit)==MMS_OK,"switch the signed pair to Value");
    notifications.Start();
    notifications.Curve(MMS_E_UNSUPPORTED);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{identity(-6)});
    notifications.Changed();
    const auto atMinus6=notifications.Curve();
    Require(atMinus6.mode==MMS_UI_CURVE_VALUE&&atMinus6.selectedCount==1&&atMinus6.boneIndex==bone&&
            atMinus6.xMin==-10&&atMinus6.xMax==-6,"a single legacy bone key resolves its signed incoming interval");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{identity(12)});
    notifications.Changed();
    const auto at12=notifications.Curve();
    Require(at12.mode==MMS_UI_CURVE_VALUE&&at12.selectedCount==1&&at12.boneIndex==bone&&
            at12.xMin==0&&at12.xMax==12,"a single positive key restores its own Value interval");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_ADD,{identity(-10)});
    notifications.Changed();
    notifications.Curve(MMS_E_UNSUPPORTED);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REMOVE,{identity(-10)});
    notifications.Changed();
    Require(notifications.Curve().curveRevision!=at12.curveRevision&&
            probe.parameterCommand(&at12,MMS_UI_CURVE_FIRST,&at12.controls[0],DraftPlan::Submit)==MMS_E_STALE,
            "adding and removing a signed key cannot revive a positive Value snapshot");
    std::puts("Curve DLL signed Value PASS: legacy interval, mixed selection rejected, no stale handle revival");
    notifications.Stop();
    MmsUiCurveSettingsV1 current{H<MmsUiCurveSettingsV1>()};
    Require(probe.curveSettings(&current)==MMS_OK&&
            probe.settingsCommand(&current,&settings.options,DraftPlan::Submit)==MMS_OK,"restore Rate editing");
    {
        DetachedCurvePanel panel(app);
        panel.Hide();
        CheckNativeCurveSelection(app,probe,identity(12),[&]{SendMessageW(window,WM_COMMAND,274,0);});
    }
    Require(history->UndoCount()==undo&&probe.movePlan(0,DraftPlan::Off)==MMS_OK&&
            probe.inputRemove(region)==MMS_OK&&probe.geometryRelease(geometry.handle)==MMS_OK,
            "restore the original frame and retire the model gesture");
    app.SidebarWidth()=width;
    app.SidebarRatio()=ratio;
    timeline_scroll::Set(app,first);
    HandleWindowSize(&app);
    PanelPaint(&app);
    Settle(app);
    std::puts("Timeline DLL selection model PASS: three root kinds, offscreen pair, cancel restores -6, empty to group move");
    std::puts("Timeline DLL model PASS: signed pair (-10,12) -> (-7,15), stationary -6, cancel, undo and redo");
    CheckPanelBoneMove(app,probe,bone);
    // Rate covers every marked bone. Value resolves the selected axis of
    // the active bone even if another bone has a signed mark.
    Require(bone!=0&&nf::RegisterBone(raw,0,-8),"prepare an unrelated signed bone key");
    const MmsSelectionKeyV1 other{MMS_TIMELINE_BONE,initial.modelSlot,0,-8,0};
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{identity(12),other});
    ExpectTimelineKeys(app,probe,{identity(12),other});
    MmsUiCurveParametersV1 scoped{H<MmsUiCurveParametersV1>()};
    Require(probe.curveParameters(&scoped)==MMS_E_UNSUPPORTED,"Rate covers every marked bone");
    Require(probe.curveSettings(&current)==MMS_OK&&
            probe.settingsCommand(&current,&value,DraftPlan::Submit)==MMS_OK&&
            probe.curveParameters(&scoped)==MMS_OK&&scoped.mode==MMS_UI_CURVE_VALUE&&
            scoped.boneIndex==bone&&scoped.selectedCount==1&&scoped.xMin==0&&scoped.xMax==12,
            "a different signed bone does not block the active Value axis");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REMOVE,{other});
    Require(probe.curveSettings(&current)==MMS_OK&&
            probe.settingsCommand(&current,&settings.options,DraftPlan::Submit)==MMS_OK,"restore single-bone Rate");
    std::puts("Curve DLL axis scope PASS: signed sibling blocks Rate only");
    CheckSignedBoneRate(app,probe,bone);
}
