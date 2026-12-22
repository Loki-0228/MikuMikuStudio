// Only the fixture sends window messages. The plugin binds the actual
// geometry, reads the rectangle, paints a preview and requests publication.
struct MarqueeGesture {
    MMDApp& app;
    const PointerFixture& f;
    MmsHandle region;
    const Probe& probe=f.probe;
    MmsUiTimelineViewV1 grid{};
    MmsTimelineSelectionV1 source{};
    SelectedTimelineKeys original;
    MmsHandle token=0;
    unsigned events=0;
    const decltype(plugins::NativeHistory(&app)) history=plugins::NativeHistory(&app);
    const size_t undo=history->UndoCount(),redo=history->RedoCount();
    const uint64_t scene=app.SceneRevision(),generation=app.SceneGeneration();
    const int frame=app.CurrentFrame(),dirty=app.state.sceneModified;

    void Sync(){
        grid={H<MmsUiTimelineViewV1>()};
        Require(probe.timelineRead(&f.grid.target,f.grid.geometryRevision,&grid)==MMS_OK&&
                grid.part==MMS_UI_TIMELINE_GRID,"read the current grid after a row or scroll change");
        source=ReadTimelineSelection(app,probe,&original);
    }
    POINT At(int32_t frameNumber,uint32_t row)const{return TimelineMovePoint(f,grid,frameNumber,row);}
    void Unchanged() const {
        Require(app.SceneRevision()==scene&&app.SceneGeneration()==generation&&app.CurrentFrame()==frame&&
                app.state.sceneModified==dirty&&history==plugins::NativeHistory(&app)&&
                history->UndoCount()==undo&&history->RedoCount()==redo&&!app.MessageSeen(),
                "marquee operations do not seek, evaluate, dirty the project or publish history");
    }
    void CheckMatches(const MmsTimelineRangeV1& expected,const SelectedTimelineKeys& wanted,bool live)const{
        const MmsTimelineRangeV1 marker{11,22,33,44};
        auto actual=marker;
        uint32_t count=55;
        const auto query=[&](MmsSelectionKeyV1* keys,uint32_t limit){
            return live?probe.marqueeRead(token,&actual,keys,limit,&count):
                probe.timelineRange(&source,&grid,&expected,keys,limit,&count);
        };
        const auto rc=query(nullptr,0);
        if(rc||count!=wanted.size()||(live&&std::memcmp(&actual,&expected,sizeof(expected))))
            std::printf("Marquee live=%d result=%d got=(%d,%d,%u,%u) count=%u expected=(%d,%d,%u,%u) count=%zu\n",
                        int(live),rc,actual.firstFrame,actual.lastFrame,actual.firstRow,actual.lastRow,count,
                        expected.firstFrame,expected.lastFrame,expected.firstRow,expected.lastRow,wanted.size());
        Require(rc==MMS_OK&&count==wanted.size()&&(!live||!std::memcmp(&actual,&expected,sizeof(expected))),
                "a rectangle uses both endpoints, normalized row order and clamped signed frames");
        if(count==0)return;
        SelectedTimelineKeys keys(count,{87,88,89,-90,91});
        const auto before=keys;
        const auto size=count;
        count=77;
        actual=marker;
        Require(query(keys.data(),size-1)==MMS_E_MEMORY&&count==size&&!std::memcmp(&actual,&marker,sizeof(actual))&&
                !std::memcmp(keys.data(),before.data(),size*sizeof(keys[0])),
                "short rectangle outputs change only the required count");
        Require(query(keys.data(),size)==MMS_OK&&count==size&&(!live||!std::memcmp(&actual,&expected,sizeof(actual))),
                "the ordinary DLL retrieves the complete matching set");
        for(const auto& k:wanted){
            Require(std::count_if(keys.begin(),keys.end(),[&](const auto& item){
                return !std::memcmp(&k,&item,sizeof(k));
            })==1,"one exact match per logical key with zero output flags");
        }
    }
    void Press(int32_t frameNumber,uint32_t row,uint32_t operation,DraftPlan plan=DraftPlan::Submit,
               const SelectedTimelineKeys& anchor={}){
        Sync();
        const auto p=At(frameNumber,row);
        Require(probe.marqueePlan(region,operation,plan,kOpaque|kPreview)==MMS_OK,"arm the ordinary marquee editor");
        probe.Plan(region,true);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,p.x,p.y,MK_LBUTTON);
        events=1;
        const auto trace=probe.Trace(events);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,p.x,p.y);
        MmsResult result=51;
        const auto previous=token;
        token=probe.marqueeId();
        Require(token&&token!=previous&&trace.capture==MMS_OK&&GetCapture()==f.window&&plugins::UiPointerActive(&app)&&
                !app.SelectionBoxDragging()&&!negative_frames::BoundDragActive(&app)&&
                probe.marqueeResult(token,&result)==MMS_E_BUSY&&result==51,
                "only the plugin owns the press and its private marquee is live");
        if(previous)Require(probe.marqueeResult(previous,&result)==MMS_E_STALE&&result==51,
                            "starting a new marquee retires the last token");
        CheckMatches({frameNumber,frameNumber,row,row},anchor,true);
        Unchanged();
    }
    void Move(POINT end,const MmsTimelineRangeV1& expected,const SelectedTimelineKeys& wanted){
        f.Send(WM_MOUSEMOVE,end.x,end.y,MK_LBUTTON);
        const auto trace=probe.Trace(++events);
        f.CheckPoint(trace.events[events-1],region,MMS_UI_POINTER_MOVE,end.x,end.y);
        CheckMatches(expected,wanted,true);
        Require(ExpectTimelineKeys(app,probe,original).selectionRevision==source.selectionRevision&&
                GetCapture()==f.window,"marquee previews leave even the selection revision untouched");
        Unchanged();
    }
    void Measure(POINT a,POINT b,const MmsTimelineRangeV1& last,const SelectedTimelineKeys& wanted,const char* label){
        constexpr unsigned samples=128;
        uint32_t delivered=0;
        Require(probe.inputMeasure(1,&delivered)==MMS_OK,"start the marquee preview sample");
        const auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<samples;++i){
            const auto p=i%2?b:a;
            f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
        }
        const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        Require(probe.inputMeasure(0,&delivered)==MMS_OK&&delivered==samples&&GetCapture()==f.window,
                "all alternating rectangles reach the same captured region");
        CheckMatches(last,wanted,true);
        Require(ExpectTimelineKeys(app,probe,original).selectionRevision==source.selectionRevision,
                "the measured previews leave selection unchanged");
        Unchanged();
        std::printf("Timeline DLL marquee %s: %u alternating previews, %.2f us/move\n",label,samples,us/samples);
    }
    void Finish(POINT end,MmsResult expected,uint32_t reason,const SelectedTimelineKeys& selected){
        if(reason==MMS_UI_CANCEL_ESCAPE)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,end.x,end.y);
        const bool up=reason!=MMS_UI_CANCEL_ESCAPE&&reason!=MMS_UI_CANCEL_STALE;
        const auto trace=probe.Trace(events+unsigned(up)+unsigned(reason!=0));
        if(up)f.CheckPoint(trace.events[events],region,MMS_UI_POINTER_UP,end.x,end.y);
        if(reason)Require(trace.events[trace.count-1].kind==MMS_UI_POINTER_CANCEL&&
                          trace.events[trace.count-1].cancelReason==reason,"marquee cancellation reports its cause");
        MmsResult outcome=88;
        const auto rc=probe.marqueeResult(token,&outcome);
        if(rc||outcome!=expected)std::printf("Marquee terminal rc=%d outcome=%d expected=%d reason=%u\n",rc,outcome,expected,reason);
        Require(rc==MMS_OK&&(outcome==expected||(reason==MMS_UI_CANCEL_STALE&&outcome==MMS_E_STALE))&&
                !GetCapture()&&!plugins::UiPointerActive(&app)&&!app.SelectionBoxDragging(),
                "only a successful final request may publish, and all exits drop capture");
        MmsTimelineRangeV1 retired{1,2,3,4};
        const auto before=retired;
        uint32_t count=99;
        Require(probe.marqueeRead(token,&retired,nullptr,0,&count)==MMS_E_STALE&&count==99&&
                !std::memcmp(&before,&retired,sizeof(before)),"a retired draft no longer exposes rectangle data");
        const auto after=ExpectTimelineKeys(app,probe,selected);
        if(expected!=MMS_OK)Require(after.selectionRevision==source.selectionRevision,
                                    "aborted marquee cannot advance the selection revision");
        Unchanged();
    }
    void Disarm()const{
        Require(probe.marqueePlan(0,0,DraftPlan::Off,0)==MMS_OK,"release the DLL marquee plan");
    }
};

void RefusePartialRateWrites(MMDApp& app,const Probe& probe,const MmsUiCurveParametersV1& previous){
    const auto selection=ReadTimelineSelection(app,probe);
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto dirty=app.state.sceneModified;
    MmsUiGeometryPointV1 result{311,312};
    const MmsUiGeometryPointV1 target{23,66};
    Require(probe.parameterPreview(&previous,MMS_UI_CURVE_FIRST,&target,&result)==MMS_E_UNSUPPORTED&&
            result.x==311&&result.y==312&&
            probe.parameterCommand(&previous,MMS_UI_CURVE_FIRST,&target,DraftPlan::Submit)==MMS_E_UNSUPPORTED,
            "a signed selection cannot preview or commit the positive subset");
    // Check the host's journal planner and the non-journal button route independently.
    std::shared_ptr<plugins::HistoryChange> change;
    if(app.CameraMode()){
        plugins::CameraInterpolationOptions options;
        options.channels=1;
        Require(plugins::PlanCameraInterpolationEdit(app,options,change)==MMS_E_UNSUPPORTED&&!change,
                "no positive-only camera patch");
    }else{
        plugins::BoneInterpolationOptions options;
        options.channels=1;
        Require(plugins::PlanBoneInterpolationEdit(app,selection.modelSlot,options,change)==MMS_E_UNSUPPORTED&&!change,
                "no positive-only bone patch");
    }
    const auto window=app.MainWindow();
    for(int id:{panel::kCurveCopyButton,panel::kCurvePasteButton,panel::kCurveLinearButton}){
        Require(GetDlgItem(window,id)&&!IsWindowEnabled(GetDlgItem(window,id)),
                "the native interpolation action is unavailable");
        SendMessageW(window,WM_COMMAND,id,0);
    }
    const auto after=ReadTimelineSelection(app,probe);
    Require(!std::memcmp(&selection,&after,sizeof(after))&&app.state.sceneModified==dirty&&
            history->UndoCount()==undo&&history->RedoCount()==redo,"signed rejection preserves the selection and journal");
    std::printf("Curve DLL signed %s PASS: no partial preview, command, journal plan or preset\n",
                app.CameraMode()?"camera":"bone");
}

// Only the host fixture supplies the same three keys per track as the
// original PMM. The ordinary DLL receives no pool, slot or native coordinate.
template<class Key>
struct MarqueeTrack {
    Key*& active;
    Key* saved;
    explicit MarqueeTrack(Key*& keys):active(keys),saved(keys) {
        auto* track=mdl::KeyPoolCreate<Key>(3);
        for(unsigned i=0;i<3;++i){
            track[i]=saved[0];
            track[i].frame=i==2?31:i==1?15:0;
            track[i].previous=i==2?1:0;
            track[i].next=i==2?0:i+1;
            track[i].selected=0;
        }
        active=track;
    }
    ~MarqueeTrack(){mdl::KeyPoolDestroy(active);active=saved;}
    MarqueeTrack(const MarqueeTrack&)=delete;
    MarqueeTrack& operator=(const MarqueeTrack&)=delete;
};

void CheckOccupiedMarquee(MMDApp& app,const PointerFixture& f,MmsHandle region){
    stage="plugin-marquee-occupied";
    MarqueeTrack camera(app.CameraKeys());
    MarqueeTrack light(app.LightKeys());
    MarqueeTrack shadow(app.ShadowKeys());
    MarqueeTrack gravity(app.GravityKeys());
    PanelPaint(&app);
    MarqueeGesture m{app,f,region};
    SelectedTimelineKeys all;
    for(uint32_t kind=MMS_TIMELINE_CAMERA;kind<=MMS_TIMELINE_GRAVITY;++kind)
        for(int frame:{0,15,31})all.push_back({kind,UINT32_MAX,UINT32_MAX,frame,0});
    const SelectedTimelineKeys anchor{all.back()};
    for(bool commit:{false,true}){
        m.Press(31,3,MMS_SELECTION_REPLACE,DraftPlan::Submit,anchor);
        const auto origin=m.At(0,0);
        m.Move(origin,{0,31,0,3},all);
        Require(!app.GravityKeys()[2].selected&&app.GravityKeys()[2].frame==31&&!negative_frames::NativeDragOffset(&app),
                "pressing an occupied key can explicitly start a marquee without moving it");
        if(commit)m.Finish(origin,MMS_OK,0,all);
        else m.Finish(origin,MMS_E_CANCELLED,MMS_UI_CANCEL_ESCAPE,{});
    }
    m.Disarm();
    ChooseTimelineKeys(app,f.probe,ExpectTimelineKeys(app,f.probe,all),MMS_SELECTION_CLEAR,{});
    m.Unchanged();
    std::puts("Timeline DLL occupied gravity marquee PASS: all four tracks, cancel, commit and clear");
}

void CheckAccessoryMarqueeMove(MMDApp& app,const PointerFixture& f,HWND scrollbar){
    stage="plugin-accessory-marquee";
    const auto& probe=f.probe;
    MmsModelTracksV1 missing{H<MmsModelTracksV1>()};
    missing.count=13;
    const auto sentinel=missing;
    Require(probe.modelTracks(&missing,nullptr,0,nullptr,0)==MMS_E_NOT_FOUND&&
            !std::memcmp(&missing,&sentinel,sizeof(missing)),"camera mode has no active model tracks");
    SelectedTimelineKeys saved;
    ReadTimelineSelection(app,probe,&saved);
    const auto first=app.TimelineStartFrame();
    timeline_scroll::Set(app,0);
    // The fixture registers keys on real imported accessories. Only the
    // first track has a stationary neighbour, outside the marquee.
    RegisterAccessoryKey(&app,2,0);
    RegisterAccessoryKey(&app,5,0);
    RegisterAccessoryKey(&app,4,1);
    PanelPaint(&app);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
    std::array<MmsObjectRef,2> owners{};
    const auto readTracks=[&](int position){
        MmsAccessoryTracksV1 meta{H<MmsAccessoryTracksV1>()},full{H<MmsAccessoryTracksV1>()};
        MmsAccessoryTrackV1 tracks[2]{};
        Require(probe.accessoryTracks(&meta,nullptr,0)==MMS_OK&&meta.count==2&&
                meta.selectedSlot==app.SelectedAccessorySlot()&&meta.listScroll==position&&!meta.reserved&&
                probe.accessoryTracks(&full,tracks,2)==MMS_OK&&!std::memcmp(&meta,&full,sizeof(meta)),
                "mms.timeline returns all imported accessories independently of the visible key columns");
        for(unsigned i=0;i<2;++i){
            const auto& track=tracks[i];
            const auto expected=plugins::SceneObjectIdentity(app.AccessorySlot(i));
            Require(track.ownerSlot==i&&track.order==app.AccessorySlot(i)->order&&
                    track.object.generation&&(track.object.id.lo||track.object.id.hi)&&
                    !std::memcmp(&expected,&track.object,sizeof(expected)),
                    "each accessory row identifies its imported scene object, slot and display order");
            if(!owners[i].generation)owners[i]=track.object;
            Require(!std::memcmp(&owners[i],&track.object,sizeof(track.object)),
                    "scrolling and editing preserve both accessory object identities and generations");
        }
        Require(std::memcmp(&owners[0],&owners[1],sizeof(owners[0]))!=0,"the two accessory identities differ");
    };
    readTracks(0);
    const auto pair=[](int offset){
        return SelectedTimelineKeys{{MMS_TIMELINE_ACCESSORY,0,UINT32_MAX,2+offset,0},
                                    {MMS_TIMELINE_ACCESSORY,1,UINT32_MAX,4+offset,0}};
    };
    const auto scroll=[&](WPARAM action){
        SendMessageW(f.window,WM_VSCROLL,action,reinterpret_cast<LPARAM>(scrollbar));
    };
    const auto region=f.Add(f.Region(f.grid));
    SelectionNotifications notifications{app,probe};
    notifications.Start();
    MarqueeGesture box{app,f,region};
    const auto keys=pair(0);
    box.Press(2,4,MMS_SELECTION_REPLACE,DraftPlan::Submit,{keys.front()});
    const auto end=box.At(4,5);
    box.Move(end,{2,4,4,5},keys);
    box.Finish(end,MMS_OK,0,keys);
    box.Disarm();
    notifications.Changed();
    const auto beforeScroll=box.grid;
    const auto marks=ExpectTimelineKeys(app,probe,keys);
    scroll(SB_LINEDOWN);
    box.Sync();
    uint32_t count=79;
    const MmsTimelineRangeV1 both{2,4,4,5};
    Require(box.grid.firstFrame==0&&box.grid.listScroll==1&&box.grid.rowsRevision!=beforeScroll.rowsRevision&&
            box.source.selectionRevision==marks.selectionRevision&&
            probe.timelineRange(&marks,&beforeScroll,&both,nullptr,0,&count)==MMS_E_STALE&&count==79,
            "scrolling retires the rectangle but keeps both selected accessory owners");
    box.CheckMatches({2,4,4,4},{keys.back()},false);
    readTracks(1);
    // readView(nullptr,0) deliberately skips enumeration. Pass real key
    // storage to prove that the empty range has no sparse keys at all.
    constexpr int blank=1000;
    timeline_scroll::Set(app,blank);
    PanelPaint(&app);
    MmsTimelineViewV1 sparse{H<MmsTimelineViewV1>()};
    MmsTimelineKeyV1 spare{};
    Require(probe.timelineSparse(&sparse,&spare,1)==MMS_OK&&sparse.firstFrame==blank&&
            sparse.columnCount&&sparse.listScroll==1&&!sparse.keyCount,
            "a key-free view still describes the scrolled viewport");
    readTracks(1);
    timeline_scroll::Set(app,0);
    PanelPaint(&app);
    readTracks(1);
    std::puts("Timeline DLL accessory tracks PASS: stable identities, order, vertical scroll and key-free columns");
    notifications.Silent();

    stage="plugin-accessory-move";
    const auto signedCount=negative_frames::Count(&app);
    const auto check=[&](int offset){
        ExpectTimelineKeys(app,probe,pair(offset));
        const auto* a=app.AccessoryKeys(0);
        const auto* b=app.AccessoryKeys(1);
        Require(a&&b&&a[0].next&&!a[0].selected&&!b[0].selected&&!a[0].frame&&!b[0].frame,
                "both accessory tracks keep their fixed, unselected roots");
        const auto& hidden=a[a[0].next];
        if(4+offset<0){
            Require(negative_frames::Count(&app)==signedCount+2&&!b[0].next&&
                    hidden.frame==5&&!hidden.previous&&!hidden.selected&&!hidden.next,
                    "only the stationary neighbour remains after both selected keys cross zero");
            return;
        }
        Require(b[0].next&&negative_frames::Count(&app)==signedCount,
                "the migrated accessories leave no duplicates before zero");
        const auto& visible=b[b[0].next];
        Require(hidden.selected&&hidden.frame==unsigned(2+offset)&&hidden.next&&
                a[hidden.next].frame==5&&!a[hidden.next].selected&&!a[hidden.next].next&&
                visible.selected&&visible.frame==unsigned(4+offset)&&!visible.next,
                "the two independent chains keep their spacing and the unselected neighbour");
    };
    const auto drag=[&](int firstFrame,int from,int requested,int expected,bool commit){
        MarqueeGesture gesture{app,f,region};
        gesture.Sync();
        const auto& view=gesture.grid;
        const auto down=gesture.At(from,4),request=gesture.At(requested,4);
        MmsUiTimelineCellV1 anchor{H<MmsUiTimelineCellV1>()};
        Require(view.firstFrame==firstFrame&&view.listScroll==1&&
                probe.timelineLocate(&view,from,4,&anchor)==MMS_OK&&anchor.column==uint32_t(from-firstFrame)&&
                anchor.kind==MMS_TIMELINE_ACCESSORY&&anchor.ownerSlot==1&&anchor.index==UINT32_MAX&&
                probe.movePlan(region,DraftPlan::Submit)==MMS_OK,"bind the second accessory at the first visible row");
        probe.Plan(region,true);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto token=probe.moveId();
        Require(token&&GetCapture()==f.window&&probe.Trace(1).capture==MMS_OK,
                "the DLL captured the visible accessory anchor");
        int32_t effective=-1;
        if(firstFrame<0){
            const auto zero=gesture.At(0,4);
            f.Send(WM_MOUSEMOVE,zero.x,zero.y,MK_LBUTTON);
            Require(probe.moveRead(token,&effective)==MMS_OK&&effective==(from<0?-1:1),
                    "the visible accessory stops one frame short of its fixed root");
        }
        f.Send(WM_MOUSEMOVE,request.x,request.y,MK_LBUTTON);
        uint32_t flags=59;
        const auto result=probe.moveRead(token,&effective);
        if(result||effective!=expected)std::printf("Accessory preview %d -> %d rc=%d effective=%d expected=%d\n",
                                                  from,requested,result,effective,expected);
        Require(result==MMS_OK&&effective==expected&&negative_frames::NativeDragOffset(&app)==expected-from&&
                probe.timelineKey(&view,from,4,&flags)==MMS_OK&&flags==MMS_TIMELINE_SELECTED&&
                probe.timelineKey(&view,expected,4,&flags)==MMS_E_NOT_FOUND&&flags==MMS_TIMELINE_SELECTED,
                "the common preview respects the hidden neighbour and leaves the source committed");
        if(from>0){
            Require(app.state.rowHitAcc[200*(expected-firstFrame)]==int(app.AccessoryKeys(1)[0].next)&&
                    app.state.rowHitAcc[200*(from-firstFrame)]==-1,"the native marker follows the signed preview");
            MmsTimelineViewV1 draft{H<MmsTimelineViewV1>()};
            Require(probe.timelineSparse(&draft,&spare,1)==MMS_E_MEMORY&&draft.keyCount>=2,
                    "size the sparse timeline during an accessory drag");
            std::vector<MmsTimelineKeyV1> rows(draft.keyCount);
            Require(probe.timelineSparse(&draft,rows.data(),draft.keyCount)==MMS_OK&&draft.firstFrame==firstFrame&&
                    draft.previewDelta==expected-from&&(draft.flags&MMS_TIMELINE_DRAG_EXISTING),
                    "the plugin can reconstruct the same preview from the selected source keys");
            for(unsigned slot:{0u,1u}){
                Require(std::count_if(rows.begin(),rows.end(),[&](const auto& key){
                    return key.kind==MMS_TIMELINE_ACCESSORY&&key.ownerSlot==slot&&key.frame==2+2*slot&&
                           key.flags==MMS_TIMELINE_SELECTED&&key.row==(slot?0u:UINT32_MAX);
                })==1,"one selected source per accessory, including the offscreen track");
            }
        }
        check(from-4);
        gesture.Unchanged();
        notifications.Silent();
        if(!commit)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,request.x,request.y);
        Settle(app);
        MmsResult outcome=77;
        Require(probe.moveResult(token,&outcome)==MMS_OK&&outcome==(commit?MMS_OK:MMS_E_CANCELLED)&&
                !GetCapture()&&!plugins::UiPointerActive(&app)&&!negative_frames::BoundDragActive(&app)&&
                !negative_frames::NativeDragOffset(&app),"the accessory draft releases its preview and capture");
        check((commit?expected:from)-4);
        if(commit){
            Require(gesture.history->UndoCount()==gesture.undo+1&&!gesture.history->RedoCount(),
                    "a two-track move publishes one shared undo entry");
            notifications.Changed();
        }
        else{
            notifications.Silent();
            Require(gesture.history->UndoCount()==gesture.undo&&gesture.history->RedoCount()==gesture.redo&&
                    app.SceneRevision()==gesture.scene&&app.state.sceneModified==gesture.dirty,
                    "Escape does not change either accessory or the history branches");
        }
    };
    for(bool commit:{false,true})drag(0,4,8,6,commit);
    Require(box.history->UndoCount()==box.undo+1&&!box.history->RedoCount(),
            "one shared history entry retimes both accessories");
    for(int id:{400,401,400}){
        SendMessageW(f.window,WM_COMMAND,id,0);
        Settle(app);
        check(id==401?2:0);
        Require(box.history->UndoCount()==box.undo+size_t(id==401)&&box.history->RedoCount()==size_t(id==400),
                "one Undo or Redo restores the complete pair");
        notifications.Changed();
    }
    stage="plugin-accessory-cross-zero";
    constexpr int origin=-4;
    const auto verifyPair=[&](int offset){
        timeline_scroll::Set(app,origin);
        PanelPaint(&app);
        box.Sync();
        check(offset);
        readTracks(1);
        uint32_t flags=0;
        Require(box.grid.firstFrame==origin&&box.grid.listScroll==1&&app.CurrentFrame()==box.frame&&
                probe.timelineKey(&box.grid,0,4,&flags)==MMS_OK&&flags==MMS_UI_TIMELINE_KEY_FIXED&&
                probe.timelineKey(&box.grid,4+offset,4,&flags)==MMS_OK&&flags==MMS_TIMELINE_SELECTED&&
                probe.timelineKey(&box.grid,offset?4:-2,4,&flags)==MMS_E_NOT_FOUND,
                "the plugin sees exactly one signed accessory anchor and its unchanged fixed root");
        box.CheckMatches({origin,4,4,4},{{MMS_TIMELINE_ACCESSORY,1,UINT32_MAX,0,0},pair(offset).back()},false);
    };
    const auto replay=[&](int command,int offset,size_t undo,size_t redo){
        SendMessageW(f.window,WM_COMMAND,command,0);
        Settle(app);
        verifyPair(offset);
        Require(box.history->UndoCount()==box.undo+undo&&box.history->RedoCount()==redo,
                "both signed tracks change storage in the same history step");
        notifications.Changed();
    };
    verifyPair(0);
    for(bool commit:{false,true}){
        drag(origin,4,-2,-2,commit);
        verifyPair(commit?-6:0);
    }
    replay(400,0,0,1);
    replay(401,-6,1,0);
    for(bool commit:{false,true}){
        drag(origin,-2,4,4,commit);
        verifyPair(commit?0:-6);
    }
    replay(400,-6,1,1);
    replay(401,0,2,0);
    replay(400,-6,1,1);
    replay(400,0,0,2);
    std::puts("Timeline DLL signed accessories PASS: hidden pair (2,4) <-> (-4,-2), Escape, commit, undo and redo");
    notifications.Stop();
    Require(probe.movePlan(0,DraftPlan::Off)==MMS_OK&&probe.inputRemove(region)==MMS_OK,
            "release the accessory editor and input region");
    scroll(SB_LINEUP);
    timeline_scroll::Set(app,first);
    PanelPaint(&app);
    readTracks(0);
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),
                       saved.empty()?MMS_SELECTION_CLEAR:MMS_SELECTION_REPLACE,saved);
    std::puts("Timeline DLL accessories PASS: box, hidden neighbour, preview, Escape, commit, undo and redo");
}

void CheckCameraMarquee(MMDApp& app,const PointerFixture& f,MmsHandle region){
    stage="plugin-marquee-camera";
    SelectionNotifications notifications{app,f.probe};
    notifications.Start();
    MarqueeGesture m{app,f,region};
    m.Sync();
    const auto& probe=f.probe;
    const MmsTimelineRangeV1 rootsBox{0,1,0,3};
    SelectedTimelineKeys roots;
    for(uint32_t track=MMS_TIMELINE_CAMERA;track<=MMS_TIMELINE_GRAVITY;++track)
        roots.push_back({track,UINT32_MAX,UINT32_MAX,0,0});
    m.CheckMatches(rootsBox,roots,false);
    const auto sample=m.At(0,1),outside=m.At(2,1),origin=m.At(0,0);
    const auto native=f.Pixel(sample.x,sample.y);
    Require(native!=kPreview,"native grid and temporary marquee colors are distinct");
    m.Press(1,3,MMS_SELECTION_REPLACE);
    Require(probe.marqueeGuards()==MMS_OK,"reject off-callback writes and cross-thread marquee use");
    m.Measure(m.At(1,2),origin,rootsBox,roots,"global");
    m.Move(origin,rootsBox,roots);
    f.ExpectPixel(sample.x,sample.y,kPreview);
    Require(f.Pixel(outside.x,outside.y)!=kPreview,"the overlay stops at the last covered cell");
    m.Move({-9,-11},{m.grid.firstFrame,1,0,3},roots);
    notifications.Silent();
    m.Finish(origin,MMS_E_CANCELLED,MMS_UI_CANCEL_ESCAPE,{});
    f.ExpectPixel(sample.x,sample.y,native);

    for(const auto plan:{DraftPlan::Cancel,DraftPlan::Omit,DraftPlan::FailAfterSubmit}){
        m.Press(1,3,MMS_SELECTION_REPLACE,plan);
        m.Move(origin,rootsBox,roots);
        const auto reason=plan==DraftPlan::Cancel?MMS_UI_CANCEL_RELEASE:
                          plan==DraftPlan::FailAfterSubmit?MMS_UI_CANCEL_ERROR:0u;
        m.Finish(origin,MMS_E_CANCELLED,reason,{});
        f.ExpectPixel(sample.x,sample.y,native);
    }
    m.Press(1,3,MMS_SELECTION_REPLACE);
    m.Move(origin,rootsBox,roots);
    timeline_scroll::Set(app,m.grid.firstFrame+1);
    timeline_scroll::Set(app,m.grid.firstFrame);
    m.Finish(origin,MMS_E_CANCELLED,MMS_UI_CANCEL_STALE,{});
    uint32_t count=71;
    Require(probe.timelineRange(&m.source,&m.grid,&rootsBox,nullptr,0,&count)==MMS_E_STALE&&count==71,
            "restoring the same scroll offset cannot revalidate a stale rectangle");
    f.ExpectPixel(sample.x,sample.y,native);
    // Simulate a native retime which leaves both selection and scene revision
    // untouched. A request for the frozen rectangle must still be rejected.
    m.Press(32,0,MMS_SELECTION_REPLACE);
    const auto end=m.At(33,0);
    m.Move(end,{32,33,0,0},{CameraSelection(33)});
    const auto index=app.CameraKeys()[0].next;
    Require(index&&app.CameraKeys()[index].frame==33&&!app.CameraKeys()[index].selected,
            "the unselected source belongs to the captured grid");
    app.CameraKeys()[index].frame=34;
    m.Finish(end,MMS_E_STALE,0,{});
    Require(app.CameraKeys()[index].frame==34&&!app.CameraKeys()[index].selected,
            "a new grid membership cannot be selected or reverted by an old gesture");
    app.CameraKeys()[index].frame=33;
    PanelPaint(&app);
    notifications.Silent();
    m.Press(1,3,MMS_SELECTION_REPLACE);
    m.Move(m.At(1,2),{1,1,2,3},{});
    m.Finish(origin,MMS_OK,0,roots);
    notifications.Changed();
    Require(app.CameraKeys()[0].selected&&app.LightKeys()[0].selected&&app.ShadowKeys()[0].selected&&
            app.GravityKeys()[0].selected,"the actual release point extends the last preview to four native roots");
    auto combined=roots;
    combined.push_back(CameraSelection(33));
    m.Press(32,0,MMS_SELECTION_ADD);
    m.Move(m.At(33,0),{32,33,0,0},{CameraSelection(33)});
    m.Finish(m.At(33,0),MMS_OK,0,combined);
    notifications.Changed();
    m.Press(1,3,MMS_SELECTION_REMOVE);
    m.Move(origin,rootsBox,roots);
    m.Finish(origin,MMS_OK,0,{CameraSelection(33)});
    notifications.Changed();
    const auto selected=notifications.Curve();
    Require(selected.selectedCount==1&&selected.kind==MMS_TIMELINE_CAMERA&&selected.mode==MMS_UI_CURVE_RATE,
            "the selection callback resolves the camera handle of the remaining frame");
    const MmsUiGeometryPointV1 requested{27,61};
    MmsUiGeometryPointV1 effective{};
    Require(probe.parameterPreview(&selected,MMS_UI_CURVE_FIRST,&requested,&effective)==MMS_OK&&
            effective.x==requested.x&&effective.y==requested.y&&
            probe.parameterCommand(&selected,MMS_UI_CURVE_FIRST,&requested,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED,
            "a marquee callback supplies a previewable handle whose pending edit can be discarded");
    notifications.Silent();
    m.Press(30,0,MMS_SELECTION_REPLACE);
    m.Move(m.At(31,0),{30,31,0,0},{});
    m.Finish(m.At(31,0),MMS_OK,0,{});
    notifications.Changed();
    notifications.Curve(MMS_E_NOT_READY);
    notifications.Stop();
    m.Disarm();
    CheckOccupiedMarquee(app,f,region);
    PanelPaint(&app);
    ExpectTimelineKeys(app,probe,{});
    std::puts("Timeline DLL marquee camera PASS: preview pixels, clamping, stale scroll, cancel, error and final rectangle");
}

// These two fixtures have short CP932-representable names. Compare both
// language slots independently, including a missing English translation.
void CheckModelTrackLabels(const MarqueeGesture& gesture,const MmsModelTracksV1& model,
                           const std::vector<MmsModelTrackV1>& tracks,bool measure){
    const auto read=gesture.probe.modelTrackLabels;
    const auto& source=*mdl::Mdl(gesture.app.SelectedModel());
    const auto* headers=static_cast<const mdl::DisplayGroup*>(source.groupNames);
    const auto* bones=static_cast<const mdl::FrameGroup*>(source.rbGroups);
    const auto faceCount=mdl::FacialFrameCount(source);
    for(uint32_t format:{MMS_TIMELINE_TEXT_UTF8,MMS_TIMELINE_TEXT_STORED}){
        MmsModelTrackLabelsV1 meta{H<MmsModelTrackLabelsV1>(),model.object,model.rowsRevision,format};
        Require(read(&meta,nullptr,0,nullptr,0)==MMS_OK&&meta.count==model.count&&
                meta.groupCount==model.groupCount&&meta.byteCount&&meta.format==format&&
                meta.rowsRevision==model.rowsRevision&&!std::memcmp(&meta.object,&model.object,sizeof(model.object)),
                "the label source matches the track sample");
        std::vector<MmsModelTrackLabelV1> labels(meta.count,{1,2,3,4,5,6,7});
        std::vector<char> text(meta.byteCount,'!');
        const auto before=labels;
        const auto bytes=text;
        if(measure){
            auto stale=meta;
            ++stale.object.generation;
            const auto expected=stale;
            Require(read(&stale,labels.data(),meta.count,text.data(),meta.byteCount)==MMS_E_STALE&&
                    !std::memcmp(&stale,&expected,sizeof(stale)),"reject a reused model generation");
            auto shortRead=meta;
            shortRead.count=shortRead.byteCount=0;
            shortRead.groupCount=99;
            auto needed=meta;
            needed.groupCount=99;
            Require(read(&shortRead,labels.data(),meta.count,text.data(),meta.byteCount-1)==MMS_E_MEMORY&&
                    !std::memcmp(&shortRead,&needed,sizeof(needed))&&text==bytes&&
                    !std::memcmp(labels.data(),before.data(),labels.size()*sizeof(labels[0])),
                    "neither stale nor short reads publish a partial label table");
        }
        auto full=meta;
        const auto fetch=[&]{return read(&full,labels.data(),meta.count,text.data(),meta.byteCount);};
        Require(!fetch()&&!std::memcmp(&full,&meta,sizeof(meta)),"read all track names through the ordinary DLL");
        uint32_t cursor=0;
        const auto slot=[&](const auto& fixed,uint32_t length){
            const auto n=int(strnlen_s(fixed,sizeof(fixed)));
            char utf8[sizeof(fixed)*3]{};
            wchar_t wide[sizeof(fixed)]{};
            const char* wanted=fixed;
            int size=n;
            if(n&&format==MMS_TIMELINE_TEXT_UTF8){
                const int chars=MultiByteToWideChar(932,MB_ERR_INVALID_CHARS,fixed,n,wide,int(std::size(wide)));
                Require(chars>0,"decode the fixture label slot");
                size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,chars,utf8,sizeof(utf8),nullptr,nullptr);
                Require(size>0,"encode the fixture label slot");
                wanted=utf8;
            }
            Require(length==uint32_t(size)&&length<=meta.byteCount-cursor&&
                    !std::memcmp(text.data()+cursor,wanted,length),"preserve each language slot and its exact length");
            cursor+=length;
        };
        for(uint32_t i=0;i<meta.count;++i){
            const auto& track=tracks[i];
            const auto& label=labels[i];
            Require(label.kind==track.kind&&label.index==track.index&&label.group==track.group&&label.offset==cursor,
                    "each label belongs to the corresponding track occurrence");
            uint32_t flags=0;
            if(i<meta.groupCount){
                const auto& header=headers[i];
                slot(header.name,label.primaryBytes);
                slot(header.nameEn,label.alternateBytes);
                if(header.flags)flags|=MMS_TIMELINE_LABEL_EXPANDED;
            }else{
                const uint32_t index=i-meta.groupCount;
                const auto& row=index<faceCount?source.displayFrames[index]:bones[index-faceCount];
                slot(row.name,label.primaryBytes);
                slot(row.nameEn,label.alternateBytes);
                if(row.selected)flags|=MMS_TIMELINE_LABEL_MARKED;
                if(track.kind==MMS_TIMELINE_MORPH&&row.selected)flags|=MMS_TIMELINE_LABEL_SELECTED;
            }
            if(track.kind==MMS_TIMELINE_BONE&&source.boneSelection&&source.boneSelection[track.index])
                flags|=MMS_TIMELINE_LABEL_SELECTED;
            Require(label.flags==flags,"read expansion, per-member marks and current editor selection separately");
        }
        Require(cursor==meta.byteCount,"the label table contains no trailing data");
        if(measure){
            constexpr unsigned samples=512;
            const auto expected=labels;
            const auto saved=text;
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i)if(fetch())throw std::runtime_error("repeated model label read failed");
            const auto elapsed=std::chrono::steady_clock::now()-start;
            Require(!std::memcmp(&full,&meta,sizeof(meta))&&saved==text&&
                    !std::memcmp(labels.data(),expected.data(),labels.size()*sizeof(labels[0])),
                    "repeated label reads preserve the model, revision, marks and both names");
            std::printf("Timeline DLL model labels %s: %u reads, %u tracks, %u bytes, %.3f us/read\n",
                        format==MMS_TIMELINE_TEXT_UTF8?"UTF8":"STORED",samples,meta.count,meta.byteCount,
                        std::chrono::duration<double,std::micro>(elapsed).count()/samples);
        }
    }
}

// These PMX and PMD fixtures have a dedicated facial group, one bone group,
// and a stationary negative neighbour between the signed moving keys.
MmsModelTracksV1 CheckModelTracks(const MarqueeGesture& g,uint32_t bone,uint32_t row,bool folded,
                                 int preview=0){
    const auto& probe=g.probe;
    const auto& model=*mdl::Mdl(g.app.SelectedModel());
    MmsModelTracksV1 meta{H<MmsModelTracksV1>()};
    const auto owner=plugins::SceneObjectIdentity(g.app.SelectedModel());
    Require(probe.modelTracks(&meta,nullptr,0,nullptr,0)==MMS_OK&&meta.rowsRevision&&
            meta.rowsRevision==g.grid.rowsRevision&&!std::memcmp(&meta.object,&owner,sizeof(owner))&&
            meta.view.modelSlot==g.grid.modelSlot&&meta.view.listScroll==g.grid.listScroll&&
            meta.view.firstFrame==g.grid.firstFrame&&meta.view.previewDelta==preview&&!meta.view.keyCount&&
            meta.boneCount==model.boneCount&&meta.morphCount==model.morphCount&&meta.groupCount==4&&
            meta.count==meta.groupCount+mdl::FacialFrameCount(model)+model.rigidBodyCount,
            "the model track header belongs to the bound object, layout and signed viewport");
    MmsTimelineViewV1 retained{H<MmsTimelineViewV1>()};
    uint32_t mask=0;
    for(unsigned i=0;i<4;++i)
        if(g.app.GlobalTrackSelected(static_cast<GlobalTimelineTrack>(i)))mask|=1u<<i;
    Require(probe.timelineSparse(&retained,nullptr,0)==MMS_OK&&retained.globalRowMask==mask&&
            meta.view.globalRowMask==mask,"both DLL reads retain global marks in model mode");
    std::vector<MmsModelTrackV1> rows(meta.count);
    MmsModelTracksV1 links{H<MmsModelTracksV1>()};
    Require(probe.modelTracks(&links,rows.data(),meta.count,nullptr,0)==MMS_OK&&
            !std::memcmp(&links,&meta,sizeof(meta))&&rows[0].kind==MMS_TIMELINE_BONE&&
            rows[0].index==model.displayRootBone&&!rows[0].group&&!rows[0].row&&!rows[0].flags&&
            rows[1].kind==MMS_TIMELINE_DISPLAY&&rows[1].index==UINT32_MAX&&rows[1].group==1&&
            rows[1].row==1&&!rows[1].flags&&rows[2].kind==MMS_TIMELINE_GROUP&&
            rows[2].index==2&&rows[2].group==2&&(rows[2].flags&MMS_TIMELINE_TRACK_FACIAL)&&
            rows[3].kind==MMS_TIMELINE_GROUP&&rows[3].index==3&&rows[3].group==3&&
            rows[3].flags==(folded?MMS_TIMELINE_COLLAPSED:0u)&&
            (!folded||rows[3].row==row),"the DLL distinguishes pinned root, display, facial and custom headers");
    const auto& link=rows.back();
    Require(link.kind==MMS_TIMELINE_BONE&&link.index==bone&&link.group==3&&link.row==row&&
            link.flags==(folded?MMS_TIMELINE_COLLAPSED:0u),"the movable bone keeps its identity when collapsed");
    MmsModelTracksV1 sized{H<MmsModelTracksV1>()};
    MmsModelTimelineKeyV1 spare{11,12,13,-14,15};
    const auto unchanged=spare;
    auto expected=sized;
    Require(probe.modelTracks(&sized,nullptr,0,&spare,1)==MMS_E_MEMORY&&sized.count==meta.count&&
            sized.view.keyCount>=4&&!std::memcmp(&spare,&unchanged,sizeof(spare)),
            "a short key buffer only publishes the required lengths");
    expected.count=meta.count;
    expected.view.keyCount=sized.view.keyCount;
    Require(!std::memcmp(&expected,&sized,sizeof(expected)),"the sizing result contains no mixed-time metadata");
    const auto count=sized.view.keyCount;
    std::vector<MmsModelTimelineKeyV1> keys(count,spare);
    if(!folded){
        std::vector<MmsModelTrackV1> partial(meta.count,{41,42,43,44,45});
        const auto oldRows=partial;
        const auto oldKeys=keys;
        sized={H<MmsModelTracksV1>()};
        Require(probe.modelTracks(&sized,partial.data(),meta.count-1,keys.data(),count)==MMS_E_MEMORY&&
                !std::memcmp(&expected,&sized,sizeof(expected))&&
                !std::memcmp(partial.data(),oldRows.data(),partial.size()*sizeof(partial[0]))&&
                !std::memcmp(keys.data(),oldKeys.data(),keys.size()*sizeof(keys[0])),
                "a short track buffer leaves both arrays intact");
    }
    MmsModelTracksV1 full{H<MmsModelTracksV1>()};
    std::vector<MmsModelTrackV1> tracks(meta.count);
    expected=meta;
    expected.view.keyCount=count;
    Require(probe.modelTracks(&full,tracks.data(),meta.count,keys.data(),count)==MMS_OK&&
            !std::memcmp(&expected,&full,sizeof(full))&&!std::memcmp(tracks.data(),rows.data(),rows.size()*sizeof(rows[0])),
            "full read returns the same object, row revision and group identities");
    CheckModelTrackLabels(g,full,tracks,!folded);
    if(!folded){
        constexpr unsigned samples=512;
        const auto measure=[&](bool includeKeys){
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                if(probe.modelTracks(&full,tracks.data(),meta.count,includeKeys?keys.data():nullptr,includeKeys?count:0))
                    throw std::runtime_error("repeated model timeline read failed");
            }
            const auto elapsed=std::chrono::steady_clock::now()-start;
            Require(full.rowsRevision==meta.rowsRevision&&full.view.keyCount==(includeKeys?count:0),
                    "a steady model timeline read changed the source");
            return std::chrono::duration<double,std::micro>(elapsed).count()/samples;
        };
        const double rowsUs=measure(false),completeUs=measure(true);
        std::printf("Timeline DLL model sampling: %u reads, %u tracks %.3f us, with %u keys %.3f us\n",
                    samples,meta.count,rowsUs,count,completeUs);
    }
    for(int frame:{-10,-6,0,12}){
        const auto slot=frame<0?UINT32_MAX:frame?model.boneKeys[bone].next:bone;
        const auto selected=frame==-10||frame==12;
        Require(std::count_if(keys.begin(),keys.end(),[&](const auto& k){
            return k.kind==MMS_TIMELINE_BONE&&k.index==bone&&k.frame==frame&&k.slot==slot&&
                   k.flags==(selected?MMS_TIMELINE_SELECTED:0u);
        })==1,"one committed key for each signed frame, with a slot only on the native side");
    }
    if(preview)Require(full.view.flags&MMS_TIMELINE_DRAG_EXISTING,"the signed preview stays separate from the keys");
    return full;
}

void CheckFoldedMove(MMDApp& app,const PointerFixture& f,MmsHandle region,uint32_t bone){
    stage="plugin-folded-move";
    auto* raw=app.SelectedModel();
    auto& model=*mdl::Mdl(raw);
    auto* links=mdl::RigidGroups(raw);
    uint32_t group=UINT32_MAX;
    for(uint32_t i=0;i<model.rigidBodyCount;++i)
        if(mdl::FrameTargetIndex(links[i])==bone){group=mdl::FrameGroupIndex(links[i]);break;}
    Require(group>1&&group<mdl::DisplayGroupCount(model),"fold the signed bone track");
    auto& expanded=mdl::DisplayGroups(raw)[group].flags;
    const auto previous=expanded;
    MmsModelTracksV1 active{H<MmsModelTracksV1>()};
    Require(previous&&f.probe.modelTracks(&active,nullptr,0,nullptr,0)==MMS_OK&&active.rowsRevision,
            "bind the expanded model before folding the group");
    ModelMembers memberMarks;
    ChooseModelGroups(app,f.probe,ReadMembers(f.probe,memberMarks),{{group,0}});
    Require(!expanded,"ordinary plugin command folds the target display group");
    const auto& probe=f.probe;
    MmsModelTrackLabelsV1 stale{H<MmsModelTrackLabelsV1>(),active.object,active.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
    const auto saved=stale;
    Require(probe.modelTrackLabels(&stale,nullptr,0,nullptr,0)==MMS_E_STALE&&
            !std::memcmp(&stale,&saved,sizeof(saved)),"folding the group expires its old label request");
    const auto slot=uint32_t(app.SelectedModelSlot());
    const auto keys=[&](int delta){
        return SelectedTimelineKeys{{MMS_TIMELINE_BONE,slot,bone,-10+delta,0},
                                    {MMS_TIMELINE_BONE,slot,bone,12+delta,0}};
    };
    for(bool commit:{false,true}){
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
        MarqueeGesture g{app,f,region};
        g.Sync();
        uint32_t header=UINT32_MAX;
        for(uint32_t i=0;i<g.grid.rowCount;++i){
            MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
            Require(probe.timelineLocate(&g.grid,-10,i,&cell)==MMS_OK,"locate the folded anchor");
            if(cell.kind==MMS_UI_TIMELINE_GROUP&&cell.index==group&&(cell.flags&MMS_UI_TIMELINE_COLLAPSED))header=i;
        }
        Require(header!=UINT32_MAX&&probe.movePlan(region,DraftPlan::Select,12)==MMS_OK,"arm a folded group move");
        const auto down=g.At(-10,header),move=g.At(-8,header);
        probe.Plan(region,true);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto token=probe.moveId();
        Require(token&&GetCapture()==f.window&&probe.Trace(1).capture==MMS_OK,"capture the folded cell");
        ExpectTimelineKeys(app,probe,keys(0));
        if(!commit)MeasureTimelineMoves(f,g.grid,token,header,-10,-8,"folded bone");
        f.Send(WM_MOUSEMOVE,move.x,move.y,MK_LBUTTON);
        int32_t actual=0;
        Require(probe.moveRead(token,&actual)==MMS_OK&&actual==-8&&negative_frames::NativeDragOffset(&app)==2,
                "preview the complete signed group");
        CheckModelTracks(g,bone,header,true,2);
        g.Unchanged();
        if(!commit)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,move.x,move.y);
        Settle(app);
        MmsResult result=41;
        Require(!GetCapture()&&probe.moveResult(token,&result)==MMS_OK&&result==(commit?MMS_OK:MMS_E_CANCELLED)&&
                g.history->UndoCount()==g.undo+unsigned(commit),"finish one folded move or cancel it");
        ExpectTimelineKeys(app,probe,commit?keys(2):SelectedTimelineKeys{});
        if(commit)for(int id:{400,401,400}){
            SendMessageW(f.window,WM_COMMAND,id,0);
            Settle(app);
            ExpectTimelineKeys(app,probe,keys(id==400?0:2));
        }
        timeline_scroll::Set(app,g.grid.firstFrame);
        PanelPaint(&app);
    }
    ChooseModelGroups(app,probe,ReadMembers(probe,memberMarks),{{group,uint32_t(previous!=0)}});
    Require(bool(expanded)==bool(previous),"ordinary plugin command restores the folded display group");
    std::puts("Timeline DLL folded move PASS: signed range, cancel, commit, undo and redo");
}
void CheckModelMarquee(MMDApp& app,const PointerFixture& f,MmsHandle region,uint32_t row,uint32_t bone){
    stage="plugin-marquee-model";
    CheckModelGroupCommands(app);
    CheckTimelineScrollCommands(app);
    MarqueeGesture m{app,f,region};
    m.Sync();
    const auto initialTracks=CheckModelTracks(m,bone,row,false);
    CheckModelMembers(app,f.probe,bone,false);
    Require(f.probe.timelineWorker(&m.grid,region)==MMS_OK,"the model timeline cannot be sampled on a worker thread");
    timeline_scroll::Set(app,1000);
    PanelPaint(&app);
    MmsModelTracksV1 empty{H<MmsModelTracksV1>()};
    std::vector<MmsModelTrackV1> rows(initialTracks.count);
    MmsModelTimelineKeyV1 spare{1,2,3,4,5};
    const auto marker=spare;
    Require(f.probe.modelTracks(&empty,rows.data(),initialTracks.count,&spare,1)==MMS_OK&&
            empty.view.firstFrame==1000&&!empty.view.keyCount&&empty.count==initialTracks.count&&
            empty.rowsRevision==initialTracks.rowsRevision&&rows.back().index==bone&&rows.back().row==row&&
            !std::memcmp(&spare,&marker,sizeof(marker)),"empty columns retain the complete model topology");
    timeline_scroll::Set(app,m.grid.firstFrame);
    PanelPaint(&app);
    m.Sync();
    const auto identity=[&](int at){return MmsSelectionKeyV1{MMS_TIMELINE_BONE,m.grid.modelSlot,bone,at,0};};
    const SelectedTimelineKeys pair{identity(-10),identity(12)},negatives{identity(-10),identity(-6)};
    const SelectedTimelineKeys all{identity(-10),identity(-6),identity(0),identity(12)};
    SelectionNotifications notifications{app,f.probe};
    notifications.Start();
    notifications.Curve(MMS_E_UNSUPPORTED);
    m.CheckMatches({-10,12,row,row},all,false);
    m.Press(13,row,MMS_SELECTION_REPLACE);
    m.Measure(m.At(-5,row),m.At(-11,row),{-11,13,row,row},all,"signed");
    m.Move(m.At(-11,row),{-11,13,row,row},all);
    m.Move(m.At(-5,row),{-5,13,row,row},{identity(0),identity(12)});
    m.Finish(m.At(1,row),MMS_OK,0,{identity(12)});
    notifications.Changed();
    const auto positive=notifications.Curve();
    Require(positive.kind==MMS_TIMELINE_BONE&&positive.mode==MMS_UI_CURVE_RATE&&positive.selectedCount==1,
            "a shrinking marquee resolves the remaining bone key");

    auto* raw=app.SelectedModel();
    auto& model=*mdl::Mdl(raw);
    auto* links=mdl::RigidGroups(raw);
    uint32_t group=UINT32_MAX;
    for(uint32_t i=0;i<model.rigidBodyCount;++i)
        if(mdl::FrameTargetIndex(links[i])==bone){group=mdl::FrameGroupIndex(links[i]);break;}
    Require(group>1&&group<mdl::DisplayGroupCount(model),"the movable bone has a collapsible display group");
    auto& expanded=mdl::DisplayGroups(raw)[group].flags;
    const auto prior=expanded;
    expanded=0;
    PostLanguageSweep(&app);
    PanelPaint(&app);
    m.Sync();
    uint32_t header=UINT32_MAX;
    for(uint32_t i=0;i<m.grid.rowCount;++i){
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        Require(f.probe.timelineLocate(&m.grid,-10,i,&cell)==MMS_OK,"read the republished group row");
        if(cell.kind==MMS_UI_TIMELINE_GROUP&&cell.index==group&&(cell.flags&MMS_UI_TIMELINE_COLLAPSED))header=i;
    }
    Require(header!=UINT32_MAX,"the actual grid exposes the collapsed bone group");
    Require(m.grid.rowsRevision!=initialTracks.rowsRevision,"folding changes the bound row revision");
    uint32_t flags=73;
    Require(f.probe.timelineKey(&m.grid,-10,header,&flags)==MMS_E_UNSUPPORTED&&flags==73,
            "an aggregate group does not imply a single movable key");
    m.CheckMatches({-10,-6,header,header},negatives,false);
    m.CheckMatches({12,12,header,header},{identity(12)},false);
    m.Press(-11,header,MMS_SELECTION_REPLACE);
    m.Move(m.At(-5,header),{-11,-5,header,header},negatives);
    m.Finish(m.At(-5,header),MMS_OK,0,negatives);
    notifications.Changed();
    notifications.Curve(MMS_E_UNSUPPORTED);
    m.Disarm();
    expanded=prior;
    PostLanguageSweep(&app);
    PanelPaint(&app);
    ChooseTimelineKeys(app,f.probe,ExpectTimelineKeys(app,f.probe,negatives),MMS_SELECTION_REPLACE,pair);
    ExpectTimelineKeys(app,f.probe,pair);
    notifications.Changed();
    notifications.Curve(MMS_E_UNSUPPORTED);
    RefusePartialRateWrites(app,f.probe,positive);
    notifications.Stop();
    std::puts("Timeline DLL model tracks PASS: identity, source order, signed keys, short buffers, empty columns and worker");
    std::puts("Timeline DLL marquee model PASS: reverse signed row, shrinking box, collapsed group and exact members");
}
