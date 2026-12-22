// Import the observer's original global VMD at the recorded playhead. Only
// the test host drives Win32 and inspects the resulting committed key pools.
void CheckPanelTimeline(MMDApp& app,const fs::path& directory){
    namespace nf=negative_frames;
    stage="panel-timeline-import";
    const auto window=app.MainWindow();
    realShow(window,SW_SHOWNOACTIVATE);
    Settle(app);
    const Probe probe;
    const Probe peer(L"ui_second_probe.dll");
    auto* history=plugins::NativeHistory(&app);
    Require(history&&!plugins::BoundNativePoseHistory(&app)&&app.CameraMode()&&!app.CurrentFrame(),
            "start the panel test in a new camera project with ordinary shared history");
    for(unsigned step=0;step<2;++step){
        SendMessageW(window,WM_COMMAND,MAKEWPARAM(419,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(window,419)));
        Settle(app);
    }
    const auto motion=directory/L"panel-motion.vmd";
    Require(app.CurrentFrame()==2&&fs::is_regular_file(motion)&&ImportVmdFile(&app,motion.c_str()),
            "import the original four-key camera, light and shadow motion at frame two");
    Settle(app);
    const auto group=[](int first){
        return SelectedTimelineKeys{CameraSelection(first),CameraSelection(first+2),
            {MMS_TIMELINE_LIGHT,UINT32_MAX,UINT32_MAX,first,0},
            {MMS_TIMELINE_SHADOW,UINT32_MAX,UINT32_MAX,first,0}};
    };
    const auto head=[](const auto* keys){
        Require(keys&&keys[0].next&&!keys[0].frame,"a fixed root precedes the imported track");
        return keys[0].next;
    };
    const auto c1=head(app.CameraKeys()),l1=head(app.LightKeys()),s1=head(app.ShadowKeys());
    const auto c2=app.CameraKeys()[c1].next;
    Require(c2&&app.CameraKeys()[c1].frame==4&&app.CameraKeys()[c2].frame==6&&!app.CameraKeys()[c2].next&&
            app.LightKeys()[l1].frame==4&&!app.LightKeys()[l1].next&&
            app.ShadowKeys()[s1].frame==4&&!app.ShadowKeys()[s1].next,
            "the archived VMD establishes precisely two camera, one light and one shadow key");
    const auto firstCamera=app.CameraKeys()[c1],secondCamera=app.CameraKeys()[c2];
    const auto light=app.LightKeys()[l1];
    const auto shadow=app.ShadowKeys()[s1];
    const auto committed=[&](int first){
        const auto same=[](auto actual,const auto& source,int frame){
            if(actual.frame!=uint32_t(frame))return false;
            actual.frame=source.frame;
            actual.selected=source.selected;
            return !std::memcmp(&actual,&source,sizeof(actual));
        };
        if(!nf::BoundDragActive(&app))std::printf("Timeline DLL panel stored first=%d playhead=%d head=%u camera=%u@%u,%u@%u light=%u@%u shadow=%u@%u\n",
            first,app.CurrentFrame(),head(app.CameraKeys()),c1,app.CameraKeys()[c1].frame,c2,app.CameraKeys()[c2].frame,
            head(app.LightKeys()),app.LightKeys()[l1].frame,head(app.ShadowKeys()),app.ShadowKeys()[s1].frame);
        Require(head(app.CameraKeys())==c1&&head(app.LightKeys())==l1&&head(app.ShadowKeys())==s1,
                "four-key movement preserves the first occupied slots");
        Require(same(app.CameraKeys()[c1],firstCamera,first)&&same(app.CameraKeys()[c2],secondCamera,first+2),
                "camera keys retain their payload and links across the group translation");
        Require(same(app.LightKeys()[l1],light,first)&&same(app.ShadowKeys()[s1],shadow,first),
                "lighting and shadow move together without payload changes");
        Require(app.CurrentFrame()==2,"the original playhead stays at frame two");
    };

    stage="panel-timeline-bind";
    Require(!probe.displayPanel(3),"mount the independent timeline panel");
    Settle(app);
    Require(!peer.displayPanel(2),"register a second owner's curve panel without switching tabs");
    Settle(app);
    constexpr char name[]="org.mms.test.uicatalog.display-panel";
    MmsUiTargetRefV1 target{H<MmsUiTargetRefV1>()};
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    Require(!probe.geometryResolve({name,sizeof(name)-1},&target)&&!probe.geometryAcquire(&target,0,&g)&&
            g.targetDpi&&g.widthDip>=80&&g.heightDip>=46,"lease the panel's independent three-row layout");
    MmsUiTimelineViewV1 denied{H<MmsUiTimelineViewV1>()};
    Require(probe.timelineRead(&target,g.geometryRevision,&denied)==MMS_E_UNSUPPORTED,
            "the workspace panel cannot impersonate a native grid");
    const PointerFixture f{window,probe,g};
    const auto region=f.Add(f.Region(g));
    const double scale=g.targetDpi/96.;
    unsigned firstVisible=0;
    const auto point=[&](int frame,unsigned row=0)->POINT {
        if(firstVisible)return {std::lround((10+5*(frame-int(firstVisible)))*scale),
                                std::lround((10+16*((row+2)%3))*scale)};
        return {std::lround((12+8*frame)*scale),std::lround((10+16*row)*scale)};
    };
    auto down=point(4);
    POINT screen{LONG(g.originPx.x)+down.x,LONG(g.originPx.y)+down.y};
    Require(ClientToScreen(window,&screen)!=FALSE,"resolve the DLL's first visible camera marker");
    const auto root=WindowFromPoint(screen);
    wchar_t caption[64]{};
    Require(root&&IsChild(window,root)&&GetWindowTextW(root,caption,64)&&!std::wcscmp(caption,L"Drag timeline keys")&&
            ScreenToClient(root,&screen)&&screen.x==down.x&&screen.y==down.y,
            "the plugin child owns the point from the published panel geometry");
    // Sample all three lanes, including vacated points, from one paint.
    const auto painted=[&](int first,const char* sample=nullptr,const POINT* retired=nullptr){
        RECT bounds{};
        Require(GetClientRect(root,&bounds)&&PtInRect(&bounds,point(8,2)),"all tested positions fit the panel");
        const auto dc=GetDC(root);
        const auto copy=CreateCompatibleDC(dc);
        const auto image=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);
        Require(dc&&copy&&image,"prepare the isolated panel print surface");
        const auto old=SelectObject(copy,image);
        SendMessageW(root,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(copy),PRF_CLIENT);
        const bool clear=!retired||GetPixel(copy,retired->x,retired->y)==RGB(245,247,250);
        std::array<int,4> frames{};
        size_t found=0;
        for(unsigned row=0;row<3;++row){
            for(int frame:{4,6,8}){
                const auto p=point(frame,row);
                if(GetPixel(copy,p.x,p.y)==RGB(219,61,130)){
                    if(found<frames.size())frames[found]=frame;
                    ++found;
                }
            }
        }
        SelectObject(copy,old);DeleteObject(image);DeleteDC(copy);ReleaseDC(root,dc);
        if(sample)std::printf("Timeline DLL panel sample %s camera=%d,%d light=%d shadow=%d committed=%u,%u,%u,%u\n",
            sample,frames[0],frames[1],frames[2],frames[3],app.CameraKeys()[c1].frame,
            app.CameraKeys()[c2].frame,app.LightKeys()[l1].frame,app.ShadowKeys()[s1].frame);
        Require(clear&&found==frames.size()&&frames==std::array<int,4>{first,first+2,first,first},
                "the DLL renders four effective markers and removes their previous positions");
    };

    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto revision=app.SceneRevision();
    const auto dirty=app.state.sceneModified;
    const auto unchanged=[&]{
        committed(4);
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==revision&&
                app.state.sceneModified==dirty,"preview and rejected requests preserve both history branches");
    };
    const SelectedTimelineKeys prior{CameraSelection(4)};
    timeline_scroll::Set(app,1000);
    PanelPaint(&app);
    Require(app.TimelineStartFrame()>8,"the independent marquee covers keys outside the native viewport");
    CheckPanelMarquee(app,f,root,region);
    unchanged();
    constexpr unsigned samples=128;
    double elapsed=0;
    MmsHandle previous=0;
    struct MappingChange {
        const Probe& probe;
        const MmsUiGeometrySnapshotV1& geometry;
        MmsResult result=MMS_E_FAILED;
        void Retire(){
            result=probe.invalidatePanelMapping(&geometry.target,geometry.geometryRevision);
        }
        static LRESULT CALLBACK OnRelease(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
            if(message==WM_CAPTURECHANGED){
                RemoveWindowSubclass(window,OnRelease,id);
                reinterpret_cast<MappingChange*>(data)->Retire();
            }
            return DefSubclassProc(window,message,wp,lp);
        }
    };
    enum class Trial { Reference, Escape, Handoff, Remap, RemapRelease, Omit, Fail, Commit };
    for(const auto trial:{Trial::Reference,Trial::Escape,Trial::Handoff,Trial::Remap,Trial::RemapRelease,
                          Trial::Omit,Trial::Fail,Trial::Commit}){
        stage="panel-timeline-press";
        const bool reference=trial==Trial::Reference,escape=trial==Trial::Escape,commit=trial==Trial::Commit;
        const auto plan=trial==Trial::Fail?DraftPlan::FailAfterSubmit:trial==Trial::Omit?DraftPlan::Omit:DraftPlan::Submit;
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,prior);
        ExpectTimelineKeys(app,probe,prior);
        timeline_scroll::Set(app,1000);
        PanelPaint(&app);
        Require(app.TimelineStartFrame()>8&&!probe.panelMovePlan(region,plan),
                "the DLL discovers all four keys independently of the scrolled native timeline");
        probe.Plan(region,true);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(down.x,down.y));
        const auto press=probe.Trace(1);
        f.CheckPoint(press.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto token=probe.moveId();
        MmsResult outcome=55;
        Require(token&&token!=previous&&press.capture==MMS_OK&&GetCapture()==window&&plugins::UiPointerActive(&app)&&
                nf::BoundDragActive(&app)&&!app.SelectionBoxDragging()&&history->CheckNativeEdit()==MMS_E_BUSY&&
                probe.moveResult(token,&outcome)==MMS_E_BUSY&&outcome==55,"only the panel owns the move and journal");
        if(previous)Require(probe.moveResult(previous,&outcome)==MMS_E_STALE&&outcome==55,
                            "a new panel gesture retires the previous result without exposing the active draft");
        previous=token;
        ExpectTimelineKeys(app,probe,group(4));
        if(reference)painted(4,"press");
        stage="panel-timeline-preview";
        if(escape){
            uint32_t count=0;
            Require(!probe.inputMeasure(1,&count),"begin the measured group drag");
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto p=point(i%2?4:6);
                f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
            }
            elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
            Require(!probe.inputMeasure(0,&count)&&count==samples,"every preview reached the owning DLL");
        }
        const auto move=[&](int frame,unsigned count,const char* sample){
            const auto p=point(frame);
            f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
            f.CheckPoint(probe.Trace(count).events[count-1],region,MMS_UI_POINTER_MOVE,p.x,p.y);
            int32_t effective=0;
            Require(!probe.moveRead(token,&effective)&&effective==frame&&nf::NativeDragOffset(&app)==frame-4&&
                    GetCapture()==window,"the panel reads the common effective preview before release");
            painted(frame,sample);
            unchanged();
        };
        move(6,2,reference?"move":nullptr);
        if(trial==Trial::Handoff){
            stage="panel-timeline-handoff";
            const auto body=GetParent(root),workspace=GetParent(body);
            const auto tabs=FindWindowExW(workspace,nullptr,WC_TABCONTROLW,nullptr);
            Require(tabs&&TabCtrl_GetItemCount(tabs)==2,"two ordinary panel owners share the native workspace");
            const int first=TabCtrl_GetCurSel(tabs);
            const auto select=[&](int index){
                TabCtrl_SetCurSel(tabs,index);
                NMHDR notification{tabs,static_cast<UINT_PTR>(GetDlgCtrlID(tabs)),TCN_SELCHANGE};
                SendMessageW(workspace,WM_NOTIFY,notification.idFrom,reinterpret_cast<LPARAM>(&notification));
                Settle(app);
                Require(TabCtrl_GetCurSel(tabs)==index,"the selected page is published after the host interaction");
            };
            select(1-first);
            const auto cancel=probe.Trace(3).events[2];
            Require(cancel.kind==MMS_UI_POINTER_CANCEL&&cancel.cancelReason==MMS_UI_CANCEL_HIDDEN&&
                    !GetCapture()&&!plugins::UiPointerActive(&app)&&!nf::BoundDragActive(&app)&&
                    !probe.moveResult(token,&outcome)&&outcome==MMS_E_CANCELLED,
                    "switching tabs cancels the shared drag before the other editor receives focus");
            ExpectTimelineKeys(app,probe,prior);
            unchanged();
            const auto child=FindWindowExW(body,nullptr,nullptr,L"Drag curve handle");
            Require(child&&GetFocus()==child&&IsWindowVisible(child)&&!IsWindowVisible(root),
                    "only the peer's mounted root is focused and visible");
            constexpr char peerId[]="org.mms.test.uisecond.display-panel";
            MmsUiTargetRefV1 peerTarget{H<MmsUiTargetRefV1>()};
            MmsUiGeometrySnapshotV1 other{H<MmsUiGeometrySnapshotV1>()};
            Require(!peer.geometryResolve({peerId,sizeof(peerId)-1},&peerTarget)&&
                    !peer.geometryAcquire(&peerTarget,0,&other)&&peerTarget.element!=g.target.element,
                    "the second DLL leases only its own view for input");
            const PointerFixture second{window,peer,other};
            f.Reject(f.Region(other),MMS_E_UNSUPPORTED);
            Require(probe.invalidatePanelMapping(&other.target,other.geometryRevision)==MMS_E_UNSUPPORTED,
                    "the outgoing owner cannot retire the incoming owner's mapping");
            const auto otherRegion=second.Add(second.Region(other));
            peer.Plan(otherRegion,true);
            SendMessageW(child,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(18,16));
            SendMessageW(child,WM_LBUTTONUP,0,MAKELPARAM(18,16));
            peer.Trace(0);
            SendMessageW(child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(18,16));
            Require(peer.Trace(1).capture==MMS_OK&&GetCapture()==window,"the first fresh press belongs to the new panel");
            select(first);
            const auto back=peer.Trace(2).events[1];
            Require(back.kind==MMS_UI_POINTER_CANCEL&&back.cancelReason==MMS_UI_CANCEL_HIDDEN&&
                    !GetCapture()&&GetFocus()==root&&IsWindowVisible(root)&&!IsWindowVisible(child),
                    "the second client relinquishes its own capture on the return trip");
            SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(down.x,down.y));
            probe.Trace(3);
            MmsUiGeometrySnapshotV1 next{H<MmsUiGeometrySnapshotV1>()};
            const auto old=f.Region(g);
            Require(probe.inputRegion(region,&old,nullptr)==MMS_E_STALE&&
                    !probe.geometryAcquire(&target,0,&next)&&SameTarget(next.target,target)&&
                    next.geometryRevision!=g.geometryRevision&&!probe.geometryRelease(g.handle)&&
                    !peer.inputRemove(otherRegion)&&!peer.geometryRelease(other.handle),
                    "both windows survived the switch while their input revisions expired");
            g=next;
            const auto fresh=f.Region(g);
            Require(!probe.inputRegion(region,&fresh,nullptr),"resume on the original panel with renewed geometry");
            ExpectTimelineKeys(app,probe,prior);
            unchanged();
            std::puts("Timeline DLL panel handoff PASS: two owners, restored selection, focus, capture, rebind");
            continue;
        }
        // On the committing pass the final UP returns to six after the
        // preview has gone back to four. Only the release sample may win.
        if(reference||commit)move(4,3,reference?"return":nullptr);
        if(escape)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
        MappingChange mapping{probe,g};
        if(trial==Trial::Remap)mapping.Retire();
        if(trial==Trial::RemapRelease)
            Require(SetWindowSubclass(window,MappingChange::OnRelease,1,reinterpret_cast<DWORD_PTR>(&mapping)),
                    "observe the synchronous capture release during a submitted panel drag");
        stage="panel-timeline-release";
        const auto up=point(reference?4:6);
        f.Send(WM_LBUTTONUP,up.x,up.y);
        Settle(app);
        const auto result=probe.moveResult(token,&outcome);
        const auto expected=commit||reference?MMS_OK:MMS_E_CANCELLED;
        if(result||outcome!=expected)std::printf("Panel move trial=%u rc=%d result=%d expected=%d\n",
                                                unsigned(trial),result,outcome,expected);
        int32_t stale=37;
        Require(!result&&outcome==expected&&!GetCapture()&&!plugins::UiPointerActive(&app)&&
                !nf::BoundDragActive(&app)&&!nf::NativeDragOffset(&app)&&history->CheckNativeEdit()==MMS_OK&&
                probe.moveRead(token,&stale)==MMS_E_STALE&&stale==37,"the draft is terminal and no stale preview survives");
        ExpectTimelineKeys(app,probe,commit?group(6):reference?group(4):prior);
        if(trial==Trial::Remap||trial==Trial::RemapRelease){
            const auto count=trial==Trial::Remap?3u:4u;
            const auto last=probe.Trace(count).events[count-1];
            Require(mapping.result==MMS_OK&&last.kind==MMS_UI_POINTER_CANCEL&&last.cancelReason==MMS_UI_CANCEL_STALE&&
                    probe.invalidatePanelMapping(&g.target,g.geometryRevision)==MMS_E_STALE,
                    "one cancellation retires an exact owner mapping, including a pending UP");
            MmsUiGeometryPointV1 local{12,10},pixel{83,99};
            const auto old=f.Region(g);
            Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&local,1,&pixel)==
                    MMS_E_STALE&&pixel.x==83&&pixel.y==99&&probe.inputRegion(region,&old,nullptr)==MMS_E_STALE,
                    "old geometry and updates cannot revive the previous panel mapping");
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(down.x,down.y));
            SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(down.x,down.y));
            probe.Trace(count);
            MmsUiGeometrySnapshotV1 next{H<MmsUiGeometrySnapshotV1>()};
            Require(!GetCapture()&&!probe.geometryAcquire(&g.target,0,&next)&&next.geometryRevision!=g.geometryRevision&&
                    next.originPx.x==g.originPx.x&&next.originPx.y==g.originPx.y&&next.widthDip==g.widthDip&&
                    next.heightDip==g.heightDip&&next.targetDpi==g.targetDpi&&SameTarget(next.target,g.target)&&
                    !probe.geometryRelease(g.handle),"renew only the mapping with unchanged window and geometry");
            g=next;
            const auto fresh=f.Region(g);
            Require(!probe.inputRegion(region,&fresh,nullptr),"rebind the panel region after its scroll or reorder");
            const auto oldCamera=down;
            ++firstVisible;
            down=point(4);
            painted(4,nullptr,&oldCamera);
            std::printf("Timeline DLL panel mapping PASS: %s, camera=(%ld,%ld)->(%ld,%ld), same instance, revision=%llu\n",
                        trial==Trial::Remap?"preview":"release",oldCamera.x,oldCamera.y,down.x,down.y,
                        static_cast<unsigned long long>(g.geometryRevision));
        }
        if(!commit)unchanged();
        painted(commit?6:4,reference?"release":nullptr);
    }
    stage="panel-timeline-history";
    committed(6);
    Require(history->UndoCount()==undo+1&&!history->RedoCount(),"the four-key commit contributes a single undo");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,{CameraSelection(8)});
    painted(6);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,group(6));
    ExpectTimelineKeys(app,probe,group(6));
    Require(!peer.displayPanel(0)&&!probe.panelMovePlan(0,DraftPlan::Off)&&!probe.inputRemove(region)&&!probe.geometryRelease(g.handle)&&
            !probe.displayPanel(0)&&!IsWindow(root),"release the panel and its input region before replay");
    for(unsigned command:{400u,401u,400u}){
        SendMessageW(window,WM_COMMAND,command,0);
        Settle(app);
        const bool moved=command==401;
        committed(moved?6:4);
        ExpectTimelineKeys(app,probe,group(moved?6:4));
        Require(history->UndoCount()==undo+unsigned(moved)&&history->RedoCount()==unsigned(!moved),
                "one undo or redo replays all four tracks after panel retirement");
    }
    realShow(window,SW_HIDE);
    std::printf("Timeline DLL panel batch PASS: %u previews, %.2f us/move, offscreen keys, pixels, Escape, omitted, failure, no-op, undo/redo\n",
                samples,elapsed/samples);
}
