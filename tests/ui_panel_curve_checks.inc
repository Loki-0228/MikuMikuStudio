// Replace one selected frame by another on the same interval only after
// the DLL's successful UP. This leaves both handles and the count intact.
struct CurvePanelRelease {
    MMDApp& app;
    const MmsUiCurveParametersV1& source;
    bool changed=false;
    void Swap(){
        if(source.kind==MMS_TIMELINE_CAMERA){
            auto* keys=app.CameraKeys();
            std::swap(keys[0].selected,keys[keys[0].next].selected);
        }else{
            auto* keys=mdl::Mdl(app.SelectedModel())->boneKeys;
            const auto i=source.boneIndex;
            std::swap(keys[i].allocated,keys[keys[i].next].allocated);
        }
        changed=!changed;
    }
    static LRESULT CALLBACK Observe(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
        if(msg==WM_CAPTURECHANGED){
            RemoveWindowSubclass(hwnd,Observe,id);
            reinterpret_cast<CurvePanelRelease*>(data)->Swap();
        }
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    ~CurvePanelRelease(){
        RemoveWindowSubclass(app.MainWindow(),Observe,reinterpret_cast<UINT_PTR>(this));
        if(changed)Swap();
    }
};

// The plugin owns the geometry and the mapping. Independently locate the
// hit and compute the stored samples in the host, with the native DC absent.
template<class Raw,class Command>
void CheckPanelCurve(MMDApp& app,const Probe& probe,const MmsUiCurveParametersV1& source,
                     uint32_t grip,const Raw& raw,const Command& command){
    stage="panel-curve-bind";
    constexpr char name[]="org.mms.test.uicatalog.display-panel";
    MmsUiTargetRefV1 target{H<MmsUiTargetRefV1>()};
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    Require(!probe.geometryResolve({name,sizeof(name)-1},&target)&&
            !probe.geometryAcquire(&target,0,&g)&&g.targetDpi&&g.widthDip>=120&&g.heightDip>=56,
            "lease a mounted independent curve panel with sufficient logical bounds");
    const auto window=app.MainWindow();
    const PointerFixture f{window,probe,g};
    const auto region=f.Add(f.Region(g));
    const auto scale=g.targetDpi/96.;
    const auto px=[&](double x,double y)->POINT{return {std::lround(x*scale),std::lround(y*scale)};};
    const auto at=grip-1,other=1-at;
    const auto original=source.controls[at];
    const double dx=source.xMax-source.xMin,dy=source.yMax-source.yMin;
    const auto down=px(std::clamp((original.x-source.xMin)*120/dx,1.,119.),
                       std::clamp((source.yMax-original.y)*56/dy,1.,55.));
    POINT screen{LONG(g.originPx.x)+down.x,LONG(g.originPx.y)+down.y};
    Require(ClientToScreen(window,&screen),"resolve the independent grip on the published panel");
    const auto root=WindowFromPoint(screen);
    wchar_t caption[64]{};
    Require(root&&IsChild(window,root)&&GetWindowTextW(root,caption,64)&&!std::wcscmp(caption,L"Drag curve handle")&&
            ScreenToClient(root,&screen)&&screen.x==down.x&&screen.y==down.y,"a real panel child owns the grip hit");
    const bool camera=source.kind==MMS_TIMELINE_CAMERA,rate=source.mode==MMS_UI_CURVE_RATE;
    const auto move=px(rate?42:4,35),up=px(rate?31:81,16);
    const auto pixel=[&](MmsUiGeometryPointV1 control,const MmsUiCurveParametersV1* refreshed=nullptr){
        const auto& plot=refreshed?*refreshed:source;
        const POINT center=px(std::clamp((control.x-plot.xMin)*120/(plot.xMax-plot.xMin),1.,119.),
                              std::clamp((plot.yMax-control.y)*56/(plot.yMax-plot.yMin),1.,55.));
        RECT bounds{};
        Require(GetClientRect(root,&bounds)&&PtInRect(&bounds,center),"panel control is inside the child");
        const HDC dc=GetDC(root);
        const HDC copy=CreateCompatibleDC(dc);
        const HBITMAP pixels=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);
        Require(dc&&copy&&pixels,"allocate a surface for the panel print callback");
        const auto old=SelectObject(copy,pixels);
        SendMessageW(root,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(copy),PRF_CLIENT);
        const auto color=GetPixel(copy,center.x,center.y);
        SelectObject(copy,old);
        DeleteObject(pixels);
        DeleteDC(copy);
        ReleaseDC(root,dc);
        Require(color!=CLR_INVALID,"read the control from the DLL surface");
        return color;
    };
    constexpr COLORREF active=RGB(219,61,130),inactive=RGB(24,124,169);
    const auto project=[&](POINT p){
        MmsUiGeometryPointV1 request{source.xMin+dx*(p.x/scale/120),source.yMax-dy*(p.y/scale/56)},effective{};
        if(rate)request={std::round(request.x),std::round(request.y)};
        Require(!probe.parameterPreview(&source,grip,&request,&effective),"precompute independent constrained control");
        return effective;
    };
    const auto intermediate=project(move),final=project(up);
    const auto same=[](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b){
        return std::abs(a.x-b.x)<1e-8&&std::abs(a.y-b.y)<1e-8;
    };
    Require(!same(final,original)&&!same(final,intermediate),"last sample must be distinct from preview and source");
    auto* history=plugins::NativeHistory(&app);
    const auto before=raw();
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    constexpr unsigned samples=128;
    double elapsed=0;
    stage="panel-curve-gesture";
    auto baseline=source;
    for(const auto plan:{DraftPlan::Cancel,DraftPlan::Omit,DraftPlan::MissingFinal,DraftPlan::FailAfterSubmit,
                         DraftPlan::Unchanged,DraftPlan::Select,DraftPlan::Submit}){
        const bool stale=plan==DraftPlan::Select;
        if(stale&&rate)continue;
        const bool commit=plan==DraftPlan::Submit;
        const bool escape=plan==DraftPlan::Cancel;
        DetachedCurvePanel native(app);
        native.Hide();
        Require(!probe.panelCurvePlan(region,stale?DraftPlan::Submit:plan,grip,&baseline),
                "match the expected source for the DLL gesture");
        if(escape)Require(pixel(original)==active&&pixel(source.controls[other])==inactive,
                          "both original grips are painted at the panel's actual hit points");
        probe.Plan(region,true);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(down.x,down.y));
        const auto press=probe.Trace(1);
        f.CheckPoint(press.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto id=probe.draftId();
        Require(id&&press.capture==MMS_OK&&GetCapture()==window&&plugins::UiPointerActive(&app)&&
                history->CheckNativeEdit()==MMS_E_BUSY,"one captured panel draft excludes competing writes");
        if(escape){
            uint32_t count=0;
            Require(!probe.inputMeasure(1,&count),"start panel control previews");
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto p=(i&1)?move:up;
                f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
            }
            elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
            Require(!probe.inputMeasure(0,&count)&&count==samples,"every MOVE reached the ordinary DLL");
        }
        f.Send(WM_MOUSEMOVE,move.x,move.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(2).events[1],region,MMS_UI_POINTER_MOVE,move.x,move.y);
        MmsUiGeometryPointV1 displayed{};
        Require(!probe.draftRead(id,&displayed)&&same(displayed,intermediate)&&!app.CurveDC()&&!native.queries&&
                raw()==before&&app.SceneRevision()==source.sceneRevision&&history->UndoCount()==undo&&
                history->RedoCount()==redo,"read constrained preview without touching the native controls or history");
        if(escape)Require(pixel(intermediate)==active&&pixel(original)!=active,
                          "the DLL draws the effective control and clears the former grip");
        if(escape)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
        CurvePanelRelease release{app,source};
        if(stale)Require(SetWindowSubclass(window,CurvePanelRelease::Observe,reinterpret_cast<UINT_PTR>(&release),
                                          reinterpret_cast<DWORD_PTR>(&release))!=FALSE,"observe capture release");
        f.Send(WM_LBUTTONUP,up.x,up.y);
        if(stale){
            Require(release.changed,"a different selected frame owns the same Value interval at release");
            release.Swap();
            Require(!probe.curveParameters(&baseline)&&baseline.curveRevision!=source.curveRevision&&
                    same(baseline.controls[at],original),"restoring the marks cannot revive the stale token");
        }
        MmsResult outcome=70;
        const auto result=probe.draftResult(id,&outcome);
        const auto expected=stale?MMS_E_STALE:commit||plan==DraftPlan::Unchanged?MMS_OK:MMS_E_CANCELLED;
        if(result||outcome!=expected)std::printf("Panel curve plan=%u status=%d result=%d expected=%d\n",
                                                 unsigned(plan),result,outcome,expected);
        Require(!result&&outcome==expected&&!GetCapture()&&!plugins::UiPointerActive(&app)&&
                probe.draftRead(id,&displayed)==MMS_E_STALE,"only successful UP publishes and retires the draft");
        if(escape)Require(pixel(original)==active&&pixel(intermediate)!=active,
                          "the cancelled preview is removed from the panel");
        if(!commit)Require(raw()==before&&app.SceneRevision()==source.sceneRevision&&
                           history->UndoCount()==undo&&history->RedoCount()==redo,
                           "escape, omission, rejected callback and no-op preserve both branches");
    }
    Settle(app);
    const auto after=raw();
    const bool scales=!camera&&source.channel==bone_scale::kInterpScaleChannel;
    if(rate){
        auto expected=before;
        if(scales){
            const bool linked=(source.flags&MMS_UI_CURVE_LINKED)!=0;
            Require((linked&&at==1&&source.selectedCount==1)||(!linked&&at==0&&source.selectedCount==2),
                    "the scale test identifies a linked pair or both selected keys");
            expected[at*2]=uint8_t(final.x);
            expected[at*2+1]=uint8_t(final.y);
            expected[4]=uint8_t(linked?127-final.x:final.x);
            expected[5]=uint8_t(linked?127-final.y:final.y);
        }else{
            expected[0]=uint8_t(final.x);
            expected[camera?6:4]=uint8_t(final.y);
        }
        Require(after==expected,"only selected rate bytes and authorized linked neighbours changed");
    }
    const auto check=[&](bool applied){
        MmsUiCurveParametersV1 actual{H<MmsUiCurveParametersV1>()};
        Require(!probe.curveParameters(&actual)&&same(actual.controls[at],applied?final:original)&&
                same(actual.controls[other],source.controls[other])&&actual.weights[other]==source.weights[other]&&
                raw()==(applied?after:before)&&history->UndoCount()==undo+unsigned(applied)&&
                history->RedoCount()==unsigned(!applied),"one history entry preserves the exact opposite grip");
        Require(!probe.panelCurvePlan(region,DraftPlan::Submit,grip,&actual)&&
                pixel(actual.controls[at],&actual)==active&&pixel(actual.controls[other],&actual)==inactive,
                "the DLL repaints both controls from new business data after commit and replay");
    };
    check(true);
    for(unsigned id:{400u,401u,400u}){command(id);check(id==401);}
    Require(!probe.panelCurvePlan(0,DraftPlan::Off,0,nullptr)&&!probe.inputRemove(region)&&
            !probe.geometryRelease(g.handle),"retire the panel region after replaying history");
    if(!rate)std::printf("Curve DLL panel %s stale PASS: same interval, changed selection at capture release\n",
                         camera?"camera":"bone");
    std::printf("Curve DLL panel %s %s PASS: %u previews, %.2f us/move, no native DC, pixels, Escape, omitted, failure, no-op, undo/redo\n",
                camera?"camera":scales?(at?"linked":"multi"):"bone",rate?"Rate":"Value",samples,elapsed/samples);
}
