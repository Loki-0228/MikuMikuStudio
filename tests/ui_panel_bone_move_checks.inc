// The surface maps a signed bone track in its own DIP space. The native
// grid region is already gone and cannot supply a row or an anchor.
void CheckPanelBoneMove(MMDApp& app,const Probe& probe,unsigned bone){
    namespace nf=negative_frames;
    stage="panel-bone-mount";
    const auto window=app.MainWindow();
    auto* history=plugins::NativeHistory(&app);
    const auto slot=uint32_t(app.SelectedModelSlot());
    const auto key=[&](int at){return MmsSelectionKeyV1{MMS_TIMELINE_BONE,slot,bone,at,0};};
    const auto pair=[&](int delta){return SelectedTimelineKeys{key(-10+delta),key(12+delta)};};
    const auto source=ExpectTimelineKeys(app,probe,{key(12)});
    const auto* raw=app.SelectedModel();
    const auto& model=*mdl::Mdl(raw);
    const auto tail=model.boneKeys[bone].next;
    Require(history&&tail&&model.boneKeys[tail].frame==12&&model.boneKeys[tail].allocated&&
            model.selectedBone==int(bone)&&app.CurrentFrame()==12,"start on the active positive bone key");
    const auto positive=model.boneKeys[tail];
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto modified=app.state.sceneModified;
    const auto negative=[&]{
        std::vector<nf::RegisteredBoneKey> keys;
        nf::VisitRegisteredBoneKeys(app,raw,&keys,[](void* out,const nf::RegisteredBoneKey& row){
            static_cast<std::vector<nf::RegisteredBoneKey>*>(out)->push_back(row);
        });
        std::sort(keys.begin(),keys.end(),[](const auto& a,const auto& b){return a.frame<b.frame;});
        return keys;
    };
    const auto before=negative();
    Require(before.size()==2&&before[0].frame==-10&&before[1].frame==-6&&
            before[0].bone==int(bone)&&before[1].bone==int(bone),"a stationary neighbour limits the signed pair");
    const auto stored=[&](int delta){
        Require(app.SelectedModel()==raw&&model.selectedBone==int(bone)&&app.CurrentFrame()==12&&
                model.boneKeys[bone].next==tail,"panel movement preserves the model, bone, cursor and positive slot");
        auto expected=positive;
        expected.frame+=delta;
        Require(!std::memcmp(&model.boneKeys[tail],&expected,sizeof(expected)),
                "the positive key preserves its complete payload and selection");
        const auto rows=negative();
        Require(rows.size()==before.size(),"no new signed keys from the panel gesture");
        for(size_t i=0;i<rows.size();++i){
            const auto& a=rows[i];
            const auto& b=before[i];
            Require(a.bone==b.bone&&a.frame==b.frame+(i?0:delta)&&a.selected==(i==0)&&
                    a.values==b.values&&a.nativeControls==b.nativeControls&&a.physicsKnown==b.physicsKnown&&
                    a.physicsDisabled==b.physicsDisabled&&a.interpolation==b.interpolation&&
                    a.scaleInterpolation==b.scaleInterpolation,"only the chosen signed bone key moves");
        }
        ExpectTimelineKeys(app,probe,pair(delta));
    };

    ChooseTimelineKeys(app,probe,source,MMS_SELECTION_REPLACE,{key(-6)});
    Require(!probe.displayPanel(3),"mount a timeline surface for the model");
    Settle(app);
    constexpr char name[]="org.mms.test.uicatalog.display-panel";
    MmsUiTargetRefV1 target{H<MmsUiTargetRefV1>()};
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    Require(!probe.geometryResolve({name,sizeof(name)-1},&target)&&!probe.geometryAcquire(&target,0,&g)&&
            g.targetDpi&&g.widthDip>=120&&g.heightDip>=32,"lease the panel's independent timeline coordinates");
    const PointerFixture f{window,probe,g};
    const auto region=f.Add(f.Region(g));
    const auto at=[&](int frame){
        const double scale=g.targetDpi/96.;
        return POINT{std::lround((16.+(frame+10)*4.)*scale),std::lround(26.*scale)};
    };
    const auto down=at(-10),blocked=at(-5),freePoint=at(-8);
    POINT screen{LONG(g.originPx.x)+down.x,LONG(g.originPx.y)+down.y};
    Require(ClientToScreen(window,&screen),"locate the panel's signed key on screen");
    const auto root=WindowFromPoint(screen);
    wchar_t caption[64]{};
    Require(root&&IsChild(window,root)&&GetWindowTextW(root,caption,64)&&!std::wcscmp(caption,L"Drag timeline keys")&&
            ScreenToClient(root,&screen)&&screen.x==down.x&&screen.y==down.y,"press reaches the DLL child");
    const auto pixels=[&](int delta,int cleared){
        RECT bounds{};
        Require(GetClientRect(root,&bounds)&&PtInRect(&bounds,at(15)),"both preview marks fit inside the surface");
        const auto dc=GetDC(root);
        const auto copy=CreateCompatibleDC(dc);
        const auto bitmap=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);
        Require(dc&&copy&&bitmap,"allocate the print surface for both signed and positive keys");
        const auto old=SelectObject(copy,bitmap);
        SendMessageW(root,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(copy),PRF_CLIENT);
        const auto pixel=[&](int frame){const auto p=at(frame);return GetPixel(copy,p.x,p.y);};
        constexpr COLORREF active=RGB(219,61,130);
        const auto left=pixel(-10+cleared),right=pixel(12+cleared);
        const bool painted=pixel(-10+delta)==active&&pixel(12+delta)==active&&
                           left!=CLR_INVALID&&right!=CLR_INVALID&&left!=active&&right!=active;
        SelectObject(copy,old);
        DeleteObject(bitmap);
        DeleteDC(copy);
        ReleaseDC(root,dc);
        Require(painted,"both marks follow the effective offset and vacate their old positions in the same paint");
    };

    CheckPanelMarquee(app,f,root,region,bone);
    ExpectTimelineKeys(app,probe,{key(-6)});
    SelectionNotifications notifications{app,probe};
    notifications.Start();
    constexpr unsigned samples=128;
    double elapsed=0;
    MmsHandle token=0;
    for(bool escape:{true,false}){
        stage=escape?"panel-bone-cancel":"panel-bone-commit";
        if(!escape){
            ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
            ExpectTimelineKeys(app,probe,{});
            notifications.Changed();
        }
        Require(!probe.panelBoneMovePlan(region,DraftPlan::Submit,bone),"read the signed track again before the press");
        probe.Plan(region,true);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(down.x,down.y));
        const auto press=probe.Trace(1);
        f.CheckPoint(press.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto prior=token;
        token=probe.moveId();
        Require(token&&token!=prior&&press.capture==MMS_OK&&GetCapture()==window&&nf::BoundDragActive(&app)&&
                history->CheckNativeEdit()==MMS_E_BUSY,"a fresh captured panel gesture owns the journal");
        stored(0);
        pixels(0,3);
        if(escape){
            uint32_t count=0;
            Require(!probe.inputMeasure(1,&count),"start the independent bone panel preview sample");
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto p=i%2?freePoint:blocked;
                f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
            }
            elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
            Require(!probe.inputMeasure(0,&count)&&count==samples,"the DLL received all panel bone moves");
        }
        const auto preview=[&](POINT point,int delta,unsigned count){
            f.Send(WM_MOUSEMOVE,point.x,point.y,MK_LBUTTON);
            f.CheckPoint(probe.Trace(count).events[count-1],region,MMS_UI_POINTER_MOVE,point.x,point.y);
            int32_t effective=0;
            Require(!probe.moveRead(token,&effective)&&effective==-10+delta&&nf::NativeDragOffset(&app)==delta&&
                    history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==source.sceneRevision&&
                    app.state.sceneModified==modified,"one constrained delta previews both signs without a journal write");
            stored(0);
            pixels(delta,0);
        };
        preview(blocked,3,2);
        preview(freePoint,2,3);
        notifications.Silent(false);
        if(escape)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,blocked.x,blocked.y);
        Settle(app);
        const auto last=probe.Trace(4).events[3];
        MmsResult outcome=77;
        int32_t retired=91;
        Require(!probe.moveResult(token,&outcome)&&outcome==(escape?MMS_E_CANCELLED:MMS_OK)&&
                probe.moveRead(token,&retired)==MMS_E_STALE&&retired==91&&!GetCapture()&&
                !plugins::UiPointerActive(&app)&&!nf::BoundDragActive(&app)&&!nf::NativeDragOffset(&app),
                "retire the panel movement and consume any trailing release");
        if(escape){
            Require(last.kind==MMS_UI_POINTER_CANCEL&&last.cancelReason==MMS_UI_CANCEL_ESCAPE&&
                    history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==source.sceneRevision&&
                    app.state.sceneModified==modified,"Escape preserves the entire journal and scene");
            ExpectTimelineKeys(app,probe,{key(-6)});
            notifications.Silent();
            pixels(0,2);
        }else{
            f.CheckPoint(last,region,MMS_UI_POINTER_UP,blocked.x,blocked.y);
            Require(history->UndoCount()==undo+1&&!history->RedoCount()&&
                    history->NextKind(false)==plugins::HistoryKind::Model,"both signs commit in one shared edit");
            stored(3);
            pixels(3,2);
            notifications.Changed();
        }
    }
    Require(!probe.panelBoneMovePlan(0,DraftPlan::Off,0)&&!probe.inputRemove(region)&&
            !probe.displayPanel(0)&&!IsWindow(root)&&!probe.geometryRelease(g.handle),
            "retire the bone panel and release its region before replay");
    Settle(app);
    stage="panel-bone-replay";
    for(unsigned id:{400u,401u,400u}){
        SendMessageW(window,WM_COMMAND,id,0);
        Settle(app);
        const bool applied=id==401;
        stored(applied?3:0);
        Require(history->UndoCount()==undo+unsigned(applied)&&history->RedoCount()==unsigned(!applied),
                "one undo and redo cover the full signed group after panel destruction");
        notifications.Changed();
    }
    notifications.Stop();
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{key(12)});
    ExpectTimelineKeys(app,probe,{key(12)});
    std::printf("Timeline DLL panel bone PASS: %u previews, %.2f us/move, -10 and 12, blocked -5 to -7 and 15, pixels, Escape, commit, teardown, undo/redo\n",
                samples,elapsed/samples);
}
