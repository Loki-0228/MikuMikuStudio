// Reuse the signed Rate fixture while both native and legacy keys are live.
// Only the host inspects the registered rows and independent motion snapshots.
template<class Configure,class Select,class ReadRows,class CheckRows>
void CheckSignedBoneValue(MMDApp& app,const Probe& probe,unsigned bone,const Configure& configure,
                          const Select& select,const ReadRows& rows,const CheckRows& expectRows){
    using Point=MmsUiGeometryPointV1;
    using Parameters=MmsUiCurveParametersV1;
    using Sampling=negative_frames::ModelSamplingState;
    stage="curve-signed-bone-value";
    const unsigned slot=app.SelectedModelSlot();
    auto* raw=app.SelectedModel();
    const auto& model=*mdl::Mdl(raw);
    const auto tail=model.boneKeys[bone].next;
    const auto frame=app.CurrentFrame();
    auto* history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount();
    const auto close=[](double a,double b){return std::abs(a-b)<1e-8;};
    const auto same=[&](Point a,Point b){return close(a.x,b.x)&&close(a.y,b.y);};
    const auto capture=[&]{return Sampling::Capture(app,raw,64ull*1024*1024);};
    const auto sample=[&](const auto& state,double at){
        BoneMotionSample v{};
        Require(state&&state->SampleBone(int(bone),at,v),"read the frozen signed bone interval");
        return v;
    };
    const auto read=[&](unsigned axis,int first,int last,unsigned count){
        Parameters p{H<Parameters>()};
        const auto rc=probe.curveParameters(&p);
        if(rc)std::printf("Signed Value read axis=%u interval=%d..%d rc=%d\n",axis,first,last,rc);
        Require(rc==MMS_OK&&p.mode==MMS_UI_CURVE_VALUE&&p.kind==MMS_TIMELINE_BONE&&p.ownerSlot==slot&&
                p.boneIndex==bone&&p.channel==axis&&p.axis==axis&&p.selectedCount==count&&
                p.sceneRevision==app.SceneRevision()&&p.curveRevision&&p.xMin==first&&p.xMax==last,
                "the DLL resolves the exact signed bone, axis and interval");
        return p;
    };
    configure({MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_X,0,0});
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
    app.CurrentFrame()=-20;
    const auto playhead=read(0,-24,-16,0);
    for(int at:{-25,-24,-1}){
        app.CurrentFrame()=at;
        auto absent=playhead;
        Require(probe.curveParameters(&absent)==MMS_E_UNSUPPORTED&&!std::memcmp(&absent,&playhead,sizeof(playhead)),
                "a missing signed interval cannot fall back onto the first positive interval");
    }
    app.CurrentFrame()=-20;
    select({{MMS_TIMELINE_BONE,slot,bone,0,0},{MMS_TIMELINE_BONE,slot,bone,12,0}});
    auto ambiguous=playhead;
    Require(probe.curveParameters(&ambiguous)==MMS_E_UNSUPPORTED,
            "multiple positive marks cannot use a negative playhead to infer the first positive interval");
    select({{MMS_TIMELINE_BONE,slot,bone,12,0}});
    read(0,0,12,1);
    app.CurrentFrame()=frame;
    const auto exercise=[&](int first,int last,unsigned axis,unsigned grip,Point point){
        const MmsUiCurveOptionsV1 options{MMS_UI_CURVE_VALUE,axis,axis,0};
        configure(options);
        const SelectedTimelineKeys keys{{MMS_TIMELINE_BONE,slot,bone,last,0}};
        select(keys);
        const auto baseline=rows();
        const auto endpoint=[&](int at)->const negative_frames::RegisteredBoneKey&{
            const auto found=std::find_if(baseline.begin(),baseline.end(),[&](const auto& row){
                return row.bone==int(bone)&&row.frame==at;
            });
            Require(found!=baseline.end(),"both signed Value endpoints are registered");
            return *found;
        };
        const auto& a=endpoint(first);
        const auto& b=endpoint(last);
        const auto base=read(axis,first,last,1);
        const double span=last-first,delta=b.values[axis]-a.values[axis];
        Require(base.startValue==a.values[axis]&&base.endValue==b.values[axis]&&b.nativeControls==(last==-16),
                "read the registered pose endpoints with the expected incoming semantics");
        for(unsigned i=0;i<2;++i){
            const double linear=(i+1)/3.;
            const double x=b.nativeControls?b.interpolation[axis+8*i]/127.:linear;
            const double y=b.nativeControls?b.interpolation[axis+8*i+4]/127.:linear;
            Require(same(base.controls[i],{first+x*span,a.values[axis]+y*delta})&&close(base.weights[i],i?1-x:x),
                    "use incoming native controls or exact thirds for legacy linear motion");
        }
        if(first==-24&&!axis)Require(playhead.curveRevision!=base.curveRevision&&
                same(playhead.controls[0],base.controls[0])&&same(playhead.controls[1],base.controls[1]),
                "the unmarked negative playhead and explicit selection resolve the same segment with distinct revisions");
        const auto before=capture();
        MmsBoneMotionInfoV1 registered{};
        MmsSignedBoneValuesV1 originalValues{},committed{};
        Require(probe.boneValues(bone,last,0,&originalValues,&registered)==MMS_OK&&
                !originalValues.storedAxes&&!originalValues.activeAxes,
                "register the unedited signed interval through an independent DLL motion source");
        const auto positive=model.boneKeys[tail];
        const auto redo=history->RedoCount();
        const unsigned index=grip-1,other=1-index;
        // Evaluate the requested cubic at u=1/2, including its fractional
        // time. No host fitting or inverse-curve helper supplies the oracle.
        const auto opposite=base.controls[other];
        const double time=(first+3*(point.x+opposite.x)+last)/8;
        const double expected=(base.startValue+3*(point.y+opposite.y)+base.endValue)/8;
        const auto original=sample(before,time);
        const auto checkSample=[&](const auto& snapshot,bool edited){
            for(double at:{double(first)-.5,double(first),first+span*.125,time,last-span*.25,double(last),last+.5}){
                auto current=sample(snapshot,at);
                const auto prior=sample(before,at);
                if(edited&&at>first&&at<last){
                    if(at==time)Require(std::abs(current.position[axis]-expected)<.0001,
                            "fractional sampling follows the new Value handle, including overshoot");
                    current.position[axis]=prior.position[axis];
                }
                Require(current.position==prior.position&&current.rotation==prior.rotation&&current.scale==prior.scale,
                        "preserve every other translation, quaternion, scale, endpoint and adjacent interval");
            }
            Require(sample(before,time).position==original.position,"the original snapshot remains immutable");
        };
        const auto verify=[&](bool edited,bool retain=false){
            expectRows(baseline);
            ExpectTimelineKeys(app,probe,keys);
            const auto live=read(axis,first,last,1);
            Require(same(live.controls[index],edited?point:base.controls[index])&&
                    same(live.controls[other],opposite)&&live.weights[other]==base.weights[other]&&
                    live.startValue==base.startValue&&live.endValue==base.endValue&&
                    history->UndoCount()==undo+edited&&app.CurrentFrame()==frame&&!GetCapture()&&
                    !std::memcmp(model.boneKeys+tail,&positive,sizeof(positive)),
                    "one signed edit preserves the opposite handle, native rows, positive key and playhead");
            checkSample(capture(),edited);
            MmsBoneMotionInfoV1 info{};
            MmsSignedBoneValuesV1 values{};
            const auto rc=probe.boneValues(bone,last,retain,&values,&info);
            const auto mask=edited?1u<<axis:0u;
            Require(rc==MMS_OK&&values.keyIndex==originalValues.keyIndex&&
                    values.storedAxes==mask&&values.activeAxes==mask&&
                    !std::memcmp(registered.registeredKeyDigest,info.registeredKeyDigest,sizeof(info.registeredKeyDigest)),
                    "distinguish a changed scalar curve from unchanged registration bytes");
            if(edited){
                const auto& x=values.axes[axis];
                Require(x.firstFrame==first&&x.lastFrame==last&&x.startValue==live.startValue&&x.endValue==live.endValue&&
                        x.outWeight==live.weights[0]&&x.inWeight==live.weights[1]&&
                        same(live.controls[0],{first+span*x.outWeight,x.startValue+span*x.outWeight*x.outSlope})&&
                        same(live.controls[1],{last-span*x.inWeight,x.endValue-span*x.inWeight*x.inSlope}),
                        "reconstruct both editor handles solely from the frozen SDK query");
                if(retain)committed=values;
                else Require(!std::memcmp(&committed,&values,sizeof(values)),"redo restores exact authored handles");
            }else Require(!std::memcmp(&originalValues,&values,sizeof(values)),"cancel and undo clear the override");
        };
        Point effective{};
        if(first==-24&&!axis){
            constexpr unsigned samples=2048;
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto& request=i%2?point:base.controls[index];
                if(probe.parameterPreview(&base,grip,&request,&effective)!=MMS_OK||!same(request,effective))
                    Require(false,"repeat fractional previews without reloading either key pool");
            }
            const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
            std::printf("Curve DLL signed Value preview: %u samples, %.1f ns/call\n",samples,ns/samples);
        }
        Require(probe.parameterPreview(&base,grip,&point,&effective)==MMS_OK&&same(effective,point)&&
                probe.parameterCommand(&base,grip,&point,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED,
                "preview a fractional signed control and discard a failed DLL command");
        Settle(app);
        verify(false);
        Require(history->RedoCount()==redo&&app.SceneRevision()==base.sceneRevision,
                "preview and cancellation leave both journal branches and the scene untouched");
        Require(probe.parameterCommand(&base,grip,&point,DraftPlan::Submit)==MMS_OK,
                "commit one signed Value handle through the DLL");
        Settle(app);
        verify(true,true);
        const auto after=capture();
        Require(!history->RedoCount()&&probe.parameterCommand(&base,grip,&base.controls[index],DraftPlan::Submit)==MMS_E_STALE,
                "a stale signed snapshot cannot overwrite the committed handle");
        if(b.nativeControls){
            if(!axis) {
                // Reconstruct the registered key without access to its
                // sparse author. An identity write keeps both handles.
                MmsBoneMotionKeyV1 row{H<MmsBoneMotionKeyV1>()};
                row.frame=last;
                row.flags=MMS_MOTION_KEY_NATIVE_CONTROLS|MMS_MOTION_KEY_PHYSICS_KNOWN|
                          (b.physicsDisabled?MMS_MOTION_KEY_PHYSICS_DISABLED:0u);
                std::copy_n(b.values.begin(),3,row.position);
                std::copy_n(b.values.begin()+3,4,row.rotation);
                std::copy_n(b.values.begin()+7,9,row.scale);
                std::copy_n(b.interpolation.begin(),16,row.interpolation);
                std::copy_n(b.scaleInterpolation.begin(),4,row.scaleInterpolation);
                std::shared_ptr<plugins::HistoryChange> change;
                Require(plugins::PlanSignedBoneMotionRange(app,*history,slot,last,last,{{bone,&row,1}},change)==MMS_OK&&!change,
                        "registered identity writes preserve the signed Value data");
                row.position[0]+=.25;
                Require(plugins::PlanSignedBoneMotionRange(app,*history,slot,last,last,{{bone,&row,1}},change)==MMS_E_UNSUPPORTED&&!change,
                        "a registration-only range cannot overwrite a free Value handle");
            }
            configure({MMS_UI_CURVE_RATE,(axis+1)%3,MMS_UI_CURVE_AXIS_AUTO,0});
            auto output=base;
            Require(probe.curveParameters(&output)==MMS_E_UNSUPPORTED&&!std::memcmp(&output,&base,sizeof(base)),
                    "Rate cannot overwrite a signed key with a Value override, even on another channel");
            configure(options);
        }
        verify(true);
        bool held=true;
        for(unsigned id:{400u,401u,400u}){
            SendMessageW(app.MainWindow(),WM_COMMAND,id,0);
            Settle(app);
            verify(id==401);
            if(held){
                MmsSignedBoneValuesV1 frozen{};
                Require(probe.heldBoneValues(committed.keyIndex,&frozen)==MMS_OK&&
                        !std::memcmp(&frozen,&committed,sizeof(frozen)),
                        "worker still sees both handles after undo and release invalidates the source");
                held=false;
            }
            checkSample(after,true);
            Require(history->RedoCount()==size_t(id==400),"undo and redo the signed edit in one step");
        }
    };
    exercise(-24,-16,0,MMS_UI_CURVE_FIRST,{-21.875,6.125});
    exercise(-24,-16,1,MMS_UI_CURVE_SECOND,{-17.8125,-4.0625});
    exercise(-24,-16,2,MMS_UI_CURVE_FIRST,{-22.6875,.328125});
    exercise(-10,-6,0,MMS_UI_CURVE_SECOND,{-7.0625,7.3125});
    std::puts("Curve DLL signed bone snapshot PASS: XYZ, legacy, digest, worker, release, undo and redo");
    select({{MMS_TIMELINE_BONE,slot,bone,-16,0}});
    const auto base=read(0,-24,-16,1);
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    {
        Snapshot catalog(probe);
        const auto& entry=Entry(catalog.value,geometryIds[1]);
        Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"lease the signed Value canvas");
    }
    const PointerFixture f{app.MainWindow(),probe,g};
    const auto region=f.Add(f.Region(g));
    const auto quarter=[](double v){return std::round(v*4.)/4.;};
    const Point expected{quarter(-24+(48-8)*8./111.),quarter(base.yMin+(116-53)*(base.yMax-base.yMin)/95.)};
    const POINT px{MulDiv(48,int(std::lround(g.widthDip*g.targetDpi/96.))-1,127),
                   MulDiv(53,int(std::lround(g.heightDip*g.targetDpi/96.))-1,127)};
    for(bool cancel:{true,false}){
        MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
        Require(probe.curveRead(&g.target,g.geometryRevision,&view)==MMS_OK&&view.xMin==-24&&view.xMax==-16&&
                view.curveRevision==base.curveRevision&&same(view.controls[0].value,base.controls[0]),
                "the signed parameter and pointer controls share a single curve revision");
        Require(probe.curveRegion(region,MMS_UI_CURVE_FIRST)==MMS_OK&&probe.draftPlan(DraftPlan::Submit)==MMS_OK,
                "arm the signed Value gesture");
        probe.Plan(region,true);
        const auto down=CurvePixel(f,view.controls[0].localDip);
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto token=probe.draftId();
        f.Send(WM_MOUSEMOVE,px.x,px.y,MK_LBUTTON);
        Point active{};
        Require(token&&GetCapture()==app.MainWindow()&&probe.draftRead(token,&active)==MMS_OK&&
                same(active,expected)&&history->UndoCount()==undo,"preview the DLL's snapped negative handle");
        if(cancel)SendMessageW(app.MainWindow(),WM_KEYDOWN,VK_ESCAPE,0);
        f.Send(WM_LBUTTONUP,px.x,px.y);
        Settle(app);
        MmsResult outcome=91;
        const auto current=read(0,-24,-16,1);
        Require(!GetCapture()&&probe.draftResult(token,&outcome)==MMS_OK&&outcome==(cancel?MMS_E_CANCELLED:MMS_OK)&&
                history->UndoCount()==undo+!cancel&&same(current.controls[0],cancel?base.controls[0]:expected)&&
                same(current.controls[1],base.controls[1]),"signed pointer release or Escape commits at most once");
    }
    Require(probe.draftPlan(DraftPlan::Off)==MMS_OK&&probe.curveRegion(0,0)==MMS_OK&&
            probe.inputRemove(region)==MMS_OK&&probe.geometryRelease(g.handle)==MMS_OK,
            "release the signed Value edit component");
    SendMessageW(app.MainWindow(),WM_COMMAND,400,0);
    Settle(app);
    Require(history->UndoCount()==undo&&same(read(0,-24,-16,1).controls[0],base.controls[0]),
            "one undo restores the signed handle after the DLL drag");
    std::puts("Curve DLL signed Value pointer PASS: geometry, capture, snapped frame, Escape, release, undo");
    std::puts("Curve DLL signed bone Value PASS: native XYZ, legacy, playhead, snapshots, cancel, stale, undo and redo");
}
