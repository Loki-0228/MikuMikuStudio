void DisableWorkspaceInFixture(const fs::path& directory){
    const auto data=directory/L"data",path=data/L"settings.json";
    const auto attributes=GetFileAttributesW(data.c_str());
    Require(path==system_settings::Path()&&attributes!=INVALID_FILE_ATTRIBUTES&&
            (attributes&FILE_ATTRIBUTE_DIRECTORY)&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),
            "settings must resolve to the fixture's newly created private data directory");
    constexpr char settings[]=R"({"schemaVersion":1,"sections":{"workspace":{"allowNativeReplacement":false}}})";
    const HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    Require(file!=INVALID_HANDLE_VALUE,"refuse to replace existing settings");
    DWORD written=0;
    const BOOL saved=WriteFile(file,settings,sizeof(settings)-1,&written,nullptr);
    const BOOL closed=CloseHandle(file);
    std::string section;
    Require(saved&&closed&&written==sizeof(settings)-1&&
            system_settings::Store(path).TryReadSection("workspace",section)==system_settings::Result::Ok&&
            section==R"({"allowNativeReplacement":false})","validate the complete isolated settings file before initialization");
}

void CheckWorkspaceFallback(MMDApp& app,const PointerFixture& f,MmsHandle ordinary){
    stage="workspace-curve-policy";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    Require(!probe.workspaceAccess(),"workspace policy preserves service discovery");
    const auto source=ReadCurveView(f,MMS_UI_CURVE_RATE);
    MmsUiCanvasStateV1 state{H<MmsUiCanvasStateV1>()};
    Require(!probe.canvasQuery(&g.target,g.geometryRevision,&state)&&state.status==MMS_UI_CANVAS_DISABLED&&
            !state.reserved&&!state.region&&state.contentRevision==source.curveRevision,"policy disables only native replacement");
    const auto grip=CurvePixel(f,source.controls[0].localDip);
    const auto native=f.Pixel(grip.x,grip.y);
    const MmsUiPaintCommandV1 fill{MMS_UI_PAINT_FILL_RECT,kOpaque|kPreview,0,0,g.widthDip,g.heightDip};
    const MmsUiPaintListV1 frame{H<MmsUiPaintListV1>(),g.target,g.geometryRevision,&fill,1};
    MmsHandle untouched=772;
    Require(native!=kPreview&&probe.canvasMount(&frame,source.curveRevision,&untouched)==MMS_E_UNSUPPORTED&&untouched==772,
            "a valid replacement request is rejected atomically by startup policy");
    f.ExpectPixel(grip.x,grip.y,native);
    Require(!probe.curveRegion(ordinary,MMS_UI_CURVE_FIRST),"the ordinary DLL region remains available");
    probe.Plan(0,true);
    f.Send(WM_LBUTTONDOWN,grip.x,grip.y,MK_LBUTTON);
    f.CheckPoint(probe.Trace(1).events[0],ordinary,MMS_UI_POINTER_DOWN,grip.x,grip.y);
    Require(GetCapture()==f.window&&!plugins::UiPointerActive(&app)&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::Bone,
            "the native Rate editor receives the ordinary region's passed click");
    f.Send(WM_LBUTTONUP,grip.x,grip.y);
    Settle(app);
    Require(!GetCapture()&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None&&
            ReadCurveView(f,MMS_UI_CURVE_RATE).curveRevision==source.curveRevision,"a same-position release leaves the curve intact");
    f.ExpectPixel(grip.x,grip.y,native);
    std::puts("Curve DLL workspace fallback PASS: service enabled, replacement disabled, original pixels and grip preserved");
}

// Use only the observer DLL's own service contexts, resolved target and
// geometry lease. The test compares its answers with real client pixels.
struct CanvasReader {
    Probe reader{L"ui_canvas_reader.dll"};
    MmsUiGeometrySnapshotV1 grid{H<MmsUiGeometrySnapshotV1>()};

    explicit CanvasReader(const MmsUiGeometrySnapshotV1& reference){
        const auto state=reader.State();
        Require(!state.command&&!state.button&&!state.menu&&reader.workspaceAccess()==MMS_E_UNSUPPORTED,
                "the independent reader has no registrations or takeover authority");
        const auto id=geometryIds[1];
        MmsUiTargetRefV1 target{H<MmsUiTargetRefV1>()};
        Require(!reader.geometryResolve({id,std::strlen(id)},&target)&&!reader.geometryAcquire(&target,0,&grid)&&
                grid.handle&&SameTarget(grid.target,reference.target)&&grid.geometryRevision==reference.geometryRevision,
                "the reader independently resolves the interpolation target and acquires its geometry");
    }
    void Release()const{
        Require(!reader.geometryRelease(grid.handle),"release the reader's independent geometry lease");
    }
    MmsUiCanvasMapV1 Read(uint32_t parts,bool preview=false)const{
        MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
        Require(!reader.curveRead(&grid.target,grid.geometryRevision,&view)&&view.curveRevision&&
                SameTarget(view.target,grid.target)&&view.geometryRevision==grid.geometryRevision,
                "the reader discovers the current business revision through the public curve service");
        MmsUiCanvasMapV1 map{H<MmsUiCanvasMapV1>()};
        map.presentationRevision=77;
        const auto before=map;
        const auto rc=reader.canvasReadMap(&view.target,view.geometryRevision,view.curveRevision,&map);
        if(parts==UINT32_MAX){
            Require(rc==MMS_E_NOT_FOUND&&!std::memcmp(&map,&before,sizeof(map)),
                    "no custom map survives fallback or returns after undo");
            return {};
        }
        Require(!rc&&SameTarget(map.target,view.target)&&map.geometryRevision==view.geometryRevision&&
                map.contentRevision==view.curveRevision&&map.presentationRevision&&map.partCount==parts&&
                map.flags==(preview?MMS_UI_CANVAS_MAP_PREVIEW:0u),"the observer sees the current frame and exact revisions");
        return map;
    }
    void Absent()const{Read(UINT32_MAX);}
    void Miss(const MmsUiCanvasMapV1& map,MmsUiGeometryPointV1 point)const{
        MmsUiCanvasPartV1 part{77};
        const auto sentinel=part;
        Require(reader.canvasHit(&map,&point,&part)==MMS_E_NOT_FOUND&&!std::memcmp(&part,&sentinel,sizeof(part)),
                "outside points cannot fall through to native or former handles");
    }
    void Reject(const MmsUiCanvasMapV1& map,MmsResult expected=MMS_E_STALE)const{
        MmsUiCanvasPartV1 part{77};
        const auto sentinel=part;
        const MmsUiGeometryPointV1 point{1,1};
        Require(reader.canvasLocate(&map,MMS_UI_CURVE_FIRST,&part)==expected&&!std::memcmp(&part,&sentinel,sizeof(part))&&
                reader.canvasHit(&map,&point,&part)==expected&&!std::memcmp(&part,&sentinel,sizeof(part)),
                "empty and expired presentations preserve both observer outputs");
    }
    void Marker(const MmsUiCanvasMapV1& map,uint32_t id,MmsUiGeometryPointV1 local,POINT pixel)const{
        MmsUiCanvasPartV1 part{};
        Require(!reader.canvasLocate(&map,id,&part)&&part.id==id&&!part.reserved&&
                std::abs(part.center.x-local.x)<1e-8&&std::abs(part.center.y-local.y)<1e-8&&
                part.left==part.center.x-2&&part.right==part.center.x+2&&
                part.top==part.center.y-2&&part.bottom==part.center.y+2,
                "each custom grip has the center and full bounds of its painted rectangle");
        for(const auto point:{part.center,MmsUiGeometryPointV1{part.left,part.top}}){
            MmsUiCanvasPartV1 hit{};
            Require(!reader.canvasHit(&map,&point,&hit)&&!std::memcmp(&hit,&part,sizeof(hit)),
                    "center and inclusive edges resolve to the same complete custom grip");
        }
        Miss(map,{part.right,part.center.y});
        Miss(map,{part.center.x,part.bottom});
        MmsUiGeometryPointV1 client{};
        Require(!reader.geometryMap(grid.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&part.center,1,&client)&&
                std::lround(client.x)==grid.originPx.x+pixel.x&&std::lround(client.y)==grid.originPx.y+pixel.y,
                "the independent DIP transform reaches the tested main client pixel");
    }
};

template<class Command>
void CheckWorkspaceCustomRate(MMDApp& app,const PointerFixture& f,const Command& command,const CanvasReader& observer){
    stage="workspace-custom-rate";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    const auto native=ReadCurveView(f,MMS_UI_CURVE_RATE);
    const auto parameters=[&]{
        MmsUiCurveParametersV1 out{H<MmsUiCurveParametersV1>()};
        Require(!probe.curveParameters(&out)&&out.mode==MMS_UI_CURVE_RATE&&out.kind==MMS_TIMELINE_CAMERA&&
                out.channel==0&&out.selectedCount==1,"read the selected X curve independently of the canvas");
        return out;
    };
    const auto source=parameters();
    const auto bytes=[&]{
        const auto* keys=app.CameraKeys();
        Require(keys&&keys[0].next&&keys[keys[0].next].selected,"camera selection survives custom editing");
        std::array<uint8_t,24> raw{};
        static_assert(sizeof(keys[0].interpolation)==sizeof(raw));
        std::memcpy(raw.data(),keys[keys[0].next].interpolation,sizeof(raw));
        return raw;
    };
    const auto before=bytes();
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    // The plugin uses an inset 3/4 by 3/8 plot. The reference converts the
    // desired data coordinates to physical pixels before sending real messages.
    const auto local=[&](MmsUiGeometryPointV1 v)->MmsUiGeometryPointV1{
        return {g.widthDip*(.125+.75*v.x/127),g.heightDip*(.5-.375*v.y/127)};
    };
    const auto point=[&](MmsUiGeometryPointV1 v){return CurvePixel(f,local(v));};
    const auto down=point(source.controls[0]),opposite=point(source.controls[1]);
    const auto old=CurvePixel(f,native.controls[0].localDip);
    const auto sample=point({22,65}),projected=point({16,64}),up=point({62,44});
    const MmsUiGeometryPointV1 dip{down.x*96./g.targetDpi,down.y*96./g.targetDpi};
    MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
    Require(!probe.curveHit(&native,&dip,&hit)&&hit.handle==MMS_UI_CURVE_NONE&&std::abs(old.y-down.y)>10,
            "the new grip is outside both native hit areas");
    constexpr COLORREF first=RGB(217,45,122),second=RGB(14,140,156);
    MmsHandle editor=0;
    Require(!probe.workspaceRate(&g.target,g.geometryRevision,&editor)&&editor,"mount the DLL's independently drawn Rate editor");
    const auto markers=[&](bool preview){
        const auto map=observer.Read(2,preview);
        observer.Marker(map,MMS_UI_CURVE_FIRST,preview?local({16,64}):local(source.controls[0]),preview?projected:down);
        observer.Marker(map,MMS_UI_CURVE_SECOND,local(source.controls[1]),opposite);
        observer.Miss(map,native.controls[0].localDip);
        if(preview){
            observer.Miss(map,dip);
            observer.Miss(map,{sample.x*96./g.targetDpi,sample.y*96./g.targetDpi});
        }
        return map;
    };
    const auto original=markers(false);
    auto base=original;
    MmsUiCanvasMapV1 cancelled{},committed{};
    f.ExpectPixel(down.x,down.y,first);
    f.ExpectPixel(opposite.x,opposite.y,second);
    Require(f.Pixel(old.x,old.y)!=first,"the original native grip is absent");
    probe.Plan(editor,true);
    f.Send(WM_LBUTTONDOWN,old.x,old.y,MK_LBUTTON);
    f.Send(WM_LBUTTONUP,old.x,old.y);
    f.CheckPoint(probe.Trace(1).events[0],editor,MMS_UI_POINTER_DOWN,old.x,old.y);
    Require(!probe.draftId()&&!GetCapture()&&!plugins::UiPointerActive(&app)&&
            app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"the old grip location is inert");

    constexpr unsigned samples=128;
    double elapsed=0;
    for(const bool escape:{true,false}){
        probe.Plan(editor,true);
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto press=probe.Trace(1);
        f.CheckPoint(press.events[0],editor,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto token=probe.draftId();
        Require(token&&press.capture==MMS_OK&&GetCapture()==f.window&&plugins::UiPointerActive(&app)&&
                history->CheckNativeEdit()==MMS_E_BUSY,"only the replacement's parameter gesture owns the edit");
        if(escape){
            uint32_t count=0;
            Require(!probe.inputMeasure(1,&count),"start continuous custom previews");
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto p=(i&1)?sample:up;
                f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
            }
            elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
            Require(!probe.inputMeasure(0,&count)&&count==samples,"every measured custom preview reached the DLL");
        }
        f.Send(WM_MOUSEMOVE,sample.x,sample.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(2).events[1],editor,MMS_UI_POINTER_MOVE,sample.x,sample.y);
        MmsUiGeometryPointV1 value{};
        Require(!probe.draftRead(token,&value)&&value.x==16&&value.y==64&&bytes()==before&&
                app.SceneRevision()==scene&&history->UndoCount()==undo&&history->RedoCount()==redo,
                "the displayed snap is a draft and preserves the existing redo branch");
        f.ExpectPixel(projected.x,projected.y,first);
        f.ExpectPixel(opposite.x,opposite.y,second);
        Require(f.Pixel(sample.x,sample.y)!=first&&f.Pixel(down.x,down.y)!=first,
                "the effective marker replaces the former grip and differs from the raw pointer");
        const auto preview=markers(true);
        Require(preview.presentationRevision!=base.presentationRevision,"accepted preview replaces the base map");
        observer.Reject(base);
        if(escape)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,up.x,up.y);
        Settle(app);
        const auto end=probe.Trace(3).events[2];
        MmsResult outcome=MMS_E_FAILED;
        Require(!probe.draftResult(token,&outcome)&&outcome==(escape?MMS_E_CANCELLED:MMS_OK)&&
                !GetCapture()&&!plugins::UiPointerActive(&app)&&probe.draftRead(token,&value)==MMS_E_STALE,
                "the replacement reports one final result and retires the parameter draft");
        if(escape){
            Require(end.kind==MMS_UI_POINTER_CANCEL&&end.cancelReason==MMS_UI_CANCEL_ESCAPE&&bytes()==before&&
                    app.SceneRevision()==scene&&history->UndoCount()==undo&&history->RedoCount()==redo,
                    "Escape preserves the selected camera key and history despite a delayed UP");
            f.ExpectPixel(down.x,down.y,first);
            Require(f.Pixel(projected.x,projected.y)!=first,"Escape restores the custom canvas without the preview");
            cancelled=preview;
            base=markers(false);
            Require(base.presentationRevision!=cancelled.presentationRevision&&base.presentationRevision!=original.presentationRevision,
                    "Escape publishes new mapping identity even with identical pixels");
            observer.Reject(original);
            observer.Reject(cancelled);
        }else{
            f.CheckPoint(end,editor,MMS_UI_POINTER_UP,up.x,up.y);
            committed=preview;
        }
    }
    MmsUiCanvasStateV1 state{H<MmsUiCanvasStateV1>()};
    Require(!probe.canvasQuery(&g.target,g.geometryRevision,&state)&&state.status==MMS_UI_CANVAS_AVAILABLE&&!state.region,
            "committing a new content revision retires the old custom frame");
    const auto released=probe.canvasRelease(editor);
    Require(!released||released==MMS_E_NOT_FOUND,"the completed canvas no longer owns an input callback");
    auto expected=before;
    expected[0]=64;
    expected[6]=48;
    Require(expected!=before,"the release differs from the source and last preview");
    const auto check=[&](bool applied){
        observer.Absent();
        for(const auto& map:{original,cancelled,base,committed})observer.Reject(map);
        const auto current=parameters();
        const auto& raw=applied?expected:before;
        Require(bytes()==raw&&current.controls[0].x==raw[0]&&current.controls[0].y==raw[6]&&
                current.controls[1].x==source.controls[1].x&&current.controls[1].y==source.controls[1].y&&
                current.weights[1]==source.weights[1]&&history->UndoCount()==undo+unsigned(applied)&&
                history->RedoCount()==unsigned(!applied),"one custom edit preserves the exact opposite grip and all other curve bytes");
    };
    check(true);
    for(unsigned id:{400u,401u,400u}){command(id);check(id==401);}
    std::puts("Curve DLL workspace mapping PASS: independent reader, DIP bounds, pixels, snapped preview, Escape, commit, undo/redo");
    std::printf("Curve DLL workspace custom PASS: %u previews, %.2f us/move, inset controls, pixels, Escape, release (64,48), undo/redo\n",
                samples,elapsed/samples);
}

// The DLL supplies an opaque replacement frame, an input callback and the
// actual curve draft commands. Only this host fixture owns a window or DC.
template<class Command,class Channel>
void CheckWorkspaceCanvas(MMDApp& app,const PointerFixture& f,MmsHandle ordinary,
                          const Command& command,const Channel& channel){
    stage="workspace-curve-admission";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    Require(probe.workspaceAccess()==MMS_OK,"negotiate the complete workspace 1.0 table and reject short or future tables");
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto author=curve_host::CameraAuthoringStamp(app);
    const auto view=[&]{return ReadCurveView(f,MMS_UI_CURVE_RATE);};
    const auto first=view();
    const auto grip=CurvePixel(f,first.controls[0].localDip);
    const auto nativeGrip=f.Pixel(grip.x,grip.y);
    const auto nativeBackground=f.Pixel(8,8);
    const auto stable=[&]{
        const auto current=view();
        Require(app.SceneRevision()==scene&&history->UndoCount()==undo&&history->RedoCount()==redo&&
                curve_host::CameraAuthoringStamp(app)==author&&current.channel==first.channel&&
                current.controls[0].value.x==first.controls[0].value.x&&current.controls[0].value.y==first.controls[0].value.y,
                "presentation and cancelled gestures preserve the authored curve and shared history");
    };
    const auto status=[&](MmsHandle region){
        MmsUiCanvasStateV1 state{H<MmsUiCanvasStateV1>()};
        Require(!probe.canvasQuery(&g.target,g.geometryRevision,&state)&&!state.reserved&&
                state.status==(region?MMS_UI_CANVAS_OWNED:MMS_UI_CANVAS_AVAILABLE)&&state.region==region&&
                state.contentRevision==view().curveRevision,"published workspace ownership follows the exact camera curve");
        return state.contentRevision;
    };
    const auto releaseRetired=[&](MmsHandle region){
        const auto r=probe.canvasRelease(region);
        Require(r==MMS_OK||r==MMS_E_NOT_FOUND,"an invalidated canvas can be discarded after fallback");
    };
    constexpr COLORREF base=RGB(36,97,153),next=RGB(62,45,117),marker=RGB(212,219,109);
    const auto at=first.controls[0].localDip;
    MmsUiPaintCommandV1 commands[]{
        {MMS_UI_PAINT_FILL_RECT,kOpaque|base,0,0,g.widthDip,g.heightDip},
        {MMS_UI_PAINT_FILL_RECT,kOpaque|marker,at.x-3,at.y-3,at.x+3,at.y+3}};
    const MmsUiPaintListV1 frame{H<MmsUiPaintListV1>(),g.target,g.geometryRevision,commands,2};
    MmsHandle layer=0;
    const auto overlay=Background(g);
    Require(nativeGrip!=marker&&nativeBackground!=kRetained&&
            !probe.paintCreate(&g.target,g.geometryRevision,&layer)&&!f.Submit(layer,&overlay,1),
            "an ordinary retained layer and a native grip are visible before replacement");
    f.ExpectPixel(8,8,kRetained);
    const auto originalRevision=status(0);
    const CanvasReader observer(g);
    observer.Absent();
    MmsHandle sentinel=513;
    commands[0].rgba=0x80000000u|base;
    Require(probe.canvasMount(&frame,originalRevision,&sentinel)==MMS_E_ARGUMENT&&sentinel==513,
            "translucent first paint cannot displace the native curve");
    commands[0].rgba=kOpaque|base;
    commands[0].x1-=1;
    Require(probe.canvasMount(&frame,originalRevision,&sentinel)==MMS_E_ARGUMENT&&sentinel==513,
            "a partial first frame cannot acquire the input region");
    commands[0].x1=g.widthDip;
    Require(probe.canvasMount(&frame,originalRevision+1,&sentinel)==MMS_E_STALE&&sentinel==513,
            "refuse stale business content without retaining a callback");
    const auto mount=[&]{
        MmsHandle region=0;
        const auto current=status(0);
        Require(!probe.canvasMount(&frame,current,&region)&&region&&region!=ordinary&&status(region)==current,
                "publish the complete frame and its exclusive region together");
        f.ExpectPixel(8,8,commands[0].rgba&0xffffffu);
        f.ExpectPixel(grip.x,grip.y,marker);
        return region;
    };
    const auto mounted=mount();
    const auto empty=observer.Read(0);
    observer.Reject(empty,MMS_E_NOT_FOUND);
    Require(probe.inputRemove(mounted)!=MMS_OK,"ordinary unregister cannot detach an exclusive region from its canvas");
    commands[0].rgba=kOpaque|next;
    Require(!probe.canvasPresent(mounted,&frame,originalRevision),"publish the next complete frame");
    observer.Reject(empty);
    observer.Reject(observer.Read(0),MMS_E_NOT_FOUND);
    commands[0].rgba=kOpaque|base;
    f.ExpectPixel(8,8,next);
    Require(probe.canvasPresent(mounted,&frame,originalRevision+1)==MMS_E_STALE,"reject an obsolete frame revision");
    commands[0].rgba=0;
    Require(probe.canvasPresent(mounted,&frame,originalRevision)==MMS_E_ARGUMENT,"refuse transparent replacement");
    commands[0].rgba=kOpaque|base;
    f.ExpectPixel(8,8,next);

    stage="workspace-curve-routing";
    // Arm the older ordinary region. The workspace callback explicitly passes
    // and requests capture. Neither that request nor the earlier region wins.
    Require(!probe.curveRegion(0,0),"clear the ordinary probe's grip binding");
    for(const auto message:{WM_LBUTTONDOWN,WM_LBUTTONDBLCLK}){
        probe.Plan(ordinary,true);
        f.Send(message,grip.x,grip.y,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],mounted,MMS_UI_POINTER_DOWN,grip.x,grip.y);
        Require(bool(trace.events[0].modifiers&MMS_UI_POINTER_DOUBLE)==(message==WM_LBUTTONDBLCLK)&&
                !GetCapture()&&!plugins::UiPointerActive(&app)&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,
                "a passed replacement press cannot enter another region or the native grip");
        f.Send(WM_LBUTTONUP,grip.x,grip.y);
        probe.Trace(1);
    }
    const auto restored=[&]{
        status(0);
        f.ExpectPixel(8,8,kRetained);
        f.ExpectPixel(grip.x,grip.y,nativeGrip);
        probe.Plan(0,true);
        f.Send(WM_LBUTTONDOWN,grip.x,grip.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(1).events[0],ordinary,MMS_UI_POINTER_DOWN,grip.x,grip.y);
        Require(GetCapture()==f.window&&!plugins::UiPointerActive(&app)&&
                app.PendingTimelineSelectionRow()==TimelineSelectionRow::Bone,"native input and ordinary PASS routing resume together");
        f.Send(WM_LBUTTONUP,grip.x,grip.y);
        Settle(app);
        Require(!GetCapture()&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"native grip releases normally");
        stable();
    };
    Require(!probe.canvasRelease(mounted),"release the canvas explicitly");
    restored();
    const auto failed=mount();
    probe.Plan(failed,true,false,false,MMS_UI_POINTER_DOWN);
    f.Send(WM_LBUTTONDOWN,grip.x,grip.y,MK_LBUTTON);
    f.Send(WM_LBUTTONUP,grip.x,grip.y);
    const auto error=probe.Trace(2);
    Require(error.events[0].region==failed&&error.events[1].kind==MMS_UI_POINTER_CANCEL&&
            error.events[1].cancelReason==MMS_UI_CANCEL_ERROR&&!GetCapture(),"failed callback cancels without replaying the press");
    restored();
    releaseRetired(failed);
    const auto changed=mount();
    channel(1);
    channel(0);
    Require(status(0)!=originalRevision,"returning to the same channel cannot revive stale replacement content");
    releaseRetired(changed);
    restored();
    Require(!probe.paintDestroy(layer),"retire the restored ordinary layer");
    f.ExpectPixel(8,8,nativeBackground);

    stage="workspace-curve-edit";
    const auto editor=mount();
    const auto pixel=CurvePixel(f,{g.widthDip,g.heightDip});
    const int x=MulDiv(25,pixel.x-1,127),y=MulDiv(74,pixel.y-1,127);
    const auto drag=[&]{
        Require(!probe.curveRegion(editor,MMS_UI_CURVE_FIRST)&&!probe.draftPlan(DraftPlan::Submit)&&
                !probe.paintPreviewRegion(editor,kOpaque|kPreview),"bind the replacement to the shared curve draft");
        probe.Plan(editor,true);
        f.Send(WM_LBUTTONDOWN,grip.x,grip.y,MK_LBUTTON);
        const auto id=probe.draftId();
        Require(id&&probe.Trace(1).capture==MMS_OK&&GetCapture()==f.window&&plugins::UiPointerActive(&app)&&
                app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"replacement owns the real capture");
        f.Send(WM_MOUSEMOVE,x,y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(2).events[1],editor,MMS_UI_POINTER_MOVE,x,y);
        MmsUiGeometryPointV1 point{};
        Require(!probe.draftRead(id,&point)&&point.x==24&&point.y==52,"the public draft follows the plugin's snapped preview");
        f.ExpectPixel(x,y,kPreview);
        f.ExpectPixel(grip.x,grip.y,marker);
        stable();
        return id;
    };
    const auto cancelled=drag();
    SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
    f.Send(WM_LBUTTONUP,x,y);
    MmsResult outcome=MMS_E_FAILED;
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_ESCAPE&&!GetCapture()&&
            !probe.draftResult(cancelled,&outcome)&&outcome==MMS_E_CANCELLED,"Escape withdraws only the active draft");
    f.ExpectPixel(x,y,base);
    status(editor);
    stable();
    const auto committed=drag();
    f.Send(WM_LBUTTONUP,x,y);
    Settle(app);
    Require(!probe.draftResult(committed,&outcome)&&outcome==MMS_OK&&!GetCapture()&&!plugins::UiPointerActive(&app),
            "the captured release commits and returns a terminal result to the DLL");
    Require(!probe.draftPlan(DraftPlan::Off)&&!probe.curveRegion(0,0)&&!probe.paintPreviewRegion(0,0),
            "retire replacement behavior on the probe");
    status(0);
    releaseRetired(editor);
    f.ExpectPixel(8,8,nativeBackground);
    const auto edited=[&]{
        const auto current=view();
        const auto* keys=app.CameraKeys();
        const auto& raw=keys[keys[0].next].interpolation;
        Require(current.controls[0].value.x==24&&current.controls[0].value.y==52&&raw[0][0]==24&&raw[1][0]==52&&
                history->UndoCount()==undo+1&&!history->RedoCount(),"public and raw camera grips agree after one shared edit");
    };
    edited();
    command(400);
    const auto previous=view();
    Require(previous.controls[0].value.x==first.controls[0].value.x&&previous.controls[0].value.y==first.controls[0].value.y&&
            history->UndoCount()==undo&&history->RedoCount()==1,"one undo restores the pre-replacement curve");
    command(401);
    edited();
    command(400);
    std::puts("Curve DLL workspace canvas PASS: exclusive paint and input, PASS, fallback, snapped preview, Escape, commit, undo/redo");
    CheckWorkspaceCustomRate(app,f,command,observer);
    observer.Release();
}
