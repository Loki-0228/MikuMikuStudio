// Seed the authored interval through the production journal. The ordinary
// plugin gets only public settings, selection and curve parameter services.
void CheckAuthoredCameraValue(MMDApp& app,const Probe& probe){
    namespace nf=negative_frames;
    namespace au=nf::authoring;
    namespace ac=animation_curve;
    using Point=MmsUiGeometryPointV1;
    using Params=MmsUiCurveParametersV1;
    stage="curve-authored-camera-value";
    auto* history=plugins::NativeHistory(&app);
    Require(history&&app.CameraMode()&&!nf::Count(&app),"start from the positive camera timeline");
    const auto initialFrame=app.CurrentFrame();
    const auto initialUndo=history->UndoCount();
    const auto positive=app.CameraKeys()[app.CameraKeys()[0].next];
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    const auto settings=[&]{
        MmsUiCurveSettingsV1 s{H<MmsUiCurveSettingsV1>()};
        Require(probe.curveSettings(&s)==MMS_OK,"read the camera editor settings");
        return s;
    };
    const auto initial=settings().options;
    const auto configure=[&](MmsUiCurveOptionsV1 options){
        const auto source=settings();
        Require(probe.settingsCommand(&source,&options,DraftPlan::Submit)==MMS_OK,
                "configure the camera editor from the ordinary DLL");
    };
    const auto select=[&](const SelectedTimelineKeys& keys){
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),
                           keys.empty()?MMS_SELECTION_CLEAR:MMS_SELECTION_REPLACE,keys);
        ExpectTimelineKeys(app,probe,keys);
    };
    const auto command=[&](int id){SendMessageW(app.MainWindow(),WM_COMMAND,id,0);Settle(app);};
    std::shared_ptr<plugins::HistoryChange> change;
    const auto commit=[&](plugins::NativeHistoryAction label){
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> tx;
        Require(change&&history->PrepareNative(label,std::move(change),tx)==MMS_OK&&
                history->CommitNative(std::move(tx))==MMS_OK,"install a camera fixture through shared history");
    };
    std::vector<plugins::CameraMotionRangeKey> seed(2);
    for(unsigned i=0;i<2;++i){
        auto& row=seed[i];
        row.frame=i?-8:-32;
        row.values={i?8.:2.,1.,-3.,0.,0.,0.,-32.,41.,0.,-1.,0.};
        row.nativeControls=true;
        for(unsigned c=0;c<6;++c){
            row.controls[c]=std::uint8_t(13+c);
            row.controls[c+6]=std::uint8_t(67+c);
            row.controls[c+12]=std::uint8_t(90+c);
            row.controls[c+18]=std::uint8_t(113+c);
        }
    }
    Require(plugins::PlanSignedCameraMotionRange(app,*history,-32,-8,seed,change)==MMS_OK,
            "plan two camera registrations with native timing");
    commit(plugins::kCameraMotionRangeHistoryLabel);
    const auto registrations=[&]{
        std::vector<nf::RegisteredCameraKey> result;
        nf::VisitRegisteredCameraKeys(app,&result,[](void* output,const nf::RegisteredCameraKey& row){
            static_cast<std::vector<nf::RegisteredCameraKey>*>(output)->push_back(row);
        });
        std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.frame<b.frame;});
        Require(result.size()==2&&!result[0].curveOverride&&result[1].curveOverride==bool(result[1].curves),
                "only the signed destination can own an override");
        for(unsigned i=0;i<2;++i)Require(result[i].frame==seed[i].frame&&result[i].values==seed[i].values&&
                result[i].nativeControls&&result[i].interpolation==seed[i].controls,
                "both registrations retain their values and every original timing byte");
        return result[1].curves;
    };
    const auto same=[](Point a,Point b){return std::abs(a.x-b.x)<1e-10&&std::abs(a.y-b.y)<1e-10;};
    {
        stage="curve-sparse-camera-value";
        select({CameraSelection(-8)});
        const auto readLens=[&](unsigned i){
            const unsigned channel=i?MMS_UI_CURVE_CHANNEL_CAMERA_FOV:MMS_UI_CURVE_CHANNEL_CAMERA_DISTANCE;
            configure({MMS_UI_CURVE_VALUE,channel,6+i,0});
            Params p{H<Params>()};
            const auto rc=probe.curveParameters(&p);
            if(rc)std::printf("Sparse lens read axis=%u rc=%d\n",6+i,rc);
            Require(rc==MMS_OK&&p.mode==MMS_UI_CURVE_VALUE&&p.kind==MMS_TIMELINE_CAMERA&&
                    p.channel==channel&&p.axis==6+i&&p.xMin==-32&&p.xMax==-8&&p.selectedCount==1&&
                    p.startValue==seed[0].values[6+i]&&p.endValue==seed[1].values[6+i],
                    "read the signed camera distance or FOV from the selected registration");
            return p;
        };
        // Temporarily sample the real host evaluator, leaving its unregistered
        // pose untouched before the DLL's next command.
        const auto sample=[&](double at){
            const auto pose=[&]{
                return std::array<float,8>{app.CameraPositionX(),app.CameraPositionY(),app.CameraPositionZ(),
                    app.CameraRotation()[0],app.CameraRotation()[1],app.CameraRotation()[2],app.CameraDistance(),app.CameraFov()};
            };
            const auto saved=pose();
            const auto projection=app.CameraPerspective();
            const auto model=app.CameraParentModel(),bone=app.CameraParentBone();
            nf::EvaluateGlobals(&app,at);
            const auto result=pose();
            for(unsigned i=0;i<3;++i){
                app.CameraPositionAxis(i)=saved[i];
                app.CameraRotation()[i]=saved[i+3];
            }
            app.CameraDistance()=saved[6];
            app.CameraFov()=saved[7];
            app.CameraPerspective()=projection;
            app.CameraParentModel()=model;
            app.CameraParentBone()=bone;
            return result;
        };
        // Perspective allows the distance to cross zero. A free FOV handle
        // can exceed 179 even though the endpoints stay in range.
        const Point requests[]={{-24.125,124.5625},{-13.625,267.1875}};
        const Params base[]={readLens(0),readLens(1)};
        std::array<double,2> at{},expected{};
        std::array<std::array<float,8>,2> before{};
        for(unsigned i=0;i<2;++i){
            const auto& p=base[i];
            const auto channel=p.channel;
            Require(p.weights[0]==seed[1].controls[channel]/127.&&
                    p.weights[1]==(127-seed[1].controls[channel+12])/127.,
                    "the lens axes use separate native channels from the rotation channel");
            const auto opposite=p.controls[1-i];
            at[i]=(p.xMin+p.xMax+3*(requests[i].x+opposite.x))/8;
            expected[i]=(p.startValue+p.endValue+3*(requests[i].y+opposite.y))/8;
            before[i]=sample(at[i]);
        }
        const auto verifyLens=[&](unsigned count){
            const auto author=registrations();
            Require((count?author&&author->Data().valueOverrides&&author->Data().lanes.size()==count:!author)&&
                    history->UndoCount()==initialUndo+1+count&&app.CurrentFrame()==initialFrame&&!GetCapture(),
                    "one sparse author retains precisely the committed lens axes and independent undo entries");
            for(unsigned i=0;i<2;++i){
                const auto live=readLens(i);
                const auto other=1-i;
                const auto& p=base[i];
                const double weight=i?(p.xMax-requests[i].x)/24.:(requests[i].x-p.xMin)/24.;
                Require(same(live.controls[i],i<count?requests[i]:p.controls[i])&&
                        live.weights[i]==(i<count?weight:p.weights[i])&&
                        same(live.controls[other],p.controls[other])&&live.weights[other]==p.weights[other],
                        "read both independent lens controls and their exact facing weights");
                const auto current=sample(at[i]);
                Require(std::equal(before[i].begin(),before[i].begin()+6,current.begin())&&
                        (i<count?std::abs(current[6+i]-expected[i])<.0001:current[6+i]==before[i][6+i])&&
                        (other<count||current[6+other]==before[i][6+other]),
                        "sample the independent cubic midpoint while preserving every unedited camera axis");
            }
            ExpectTimelineKeys(app,probe,{CameraSelection(-8)});
        };
        for(unsigned i=0;i<2;++i){
            const auto p=readLens(i);
            const auto handle=i?MMS_UI_CURVE_SECOND:MMS_UI_CURVE_FIRST;
            Point fitted{};
            Require(probe.parameterPreview(&p,handle,&requests[i],&fitted)==MMS_OK&&same(fitted,requests[i])&&
                    probe.parameterCommand(&p,handle,&requests[i],DraftPlan::Submit)==MMS_OK,
                    "commit a sparse camera lens handle through the DLL");
            Settle(app);
            verifyLens(i+1);
        }
        unsigned count=2;
        for(int id:{400,400,401,401,400,400}){
            command(id);
            if(id==400)--count;
            else ++count;
            verifyLens(count);
            Require(history->RedoCount()==2-count,"undo and redo each lens axis without merging history");
        }
        select({CameraSelection(33)});
        stage="curve-authored-camera-value";
        std::puts("Curve DLL sparse camera Value PASS: perspective crossing, FOV overshoot, facing weights, independent undo and redo");
    }
    au::Track original;
    original.family=au::Family::Camera;
    for(unsigned axis=0;axis<11;++axis){
        au::Lane lane;
        lane.index=axis;
        lane.track.discrete=axis>=8;
        // These inner points have no registered rows. The projection and
        // other scalar lanes change on different frames than the X axis.
        for(int frame:{-32,axis?-17:-24,-8}){
            ac::Key key{};
            key.frame=frame;
            key.value=seed[frame==-8].values[axis];
            key.tangent=ac::Tangent::Free;
            if(lane.track.discrete)key.interpolation=ac::Interpolation::Step;
            if(frame!=-32&&frame!=-8){
                if(!axis)key.value=4.123456789123;
                else if(axis==8)key.value=1.;
                else if(axis<8)key.value+=axis*.375;
            }
            if(axis<8){
                key.inWeight=.247123456789;
                key.outWeight=.314876543219;
                key.inSlope=.217891234567;
                key.outSlope=-.178912345678;
            }
            lane.track.keys.push_back(key);
        }
        // The distance interval spans a projection switch at -17. Its
        // endpoints are identical, so checking only those misses crossings.
        if(axis==6){
            lane.track.keys.erase(lane.track.keys.begin()+1);
            lane.track.keys.front().outSlope=lane.track.keys.back().inSlope=0;
            lane.track.keys.front().outWeight=lane.track.keys.back().inWeight=1./3;
        }
        original.lanes.push_back(std::move(lane));
    }
    Require(plugins::PlanSignedCameraAuthorEdit(app,*history,{{-8,seed[1].values,au::Freeze(original)}},change)==MMS_OK,
            "plan a complete eleven-lane author with an internal X point");
    commit(plugins::kCameraCurveHistoryLabel);
    configure({MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_X,0,0});
    const auto rows=[&]{
        const auto curves=registrations();
        Require(curves&&!curves->Data().valueOverrides,
                "the internal point never becomes a registered key or a sparse replacement");
        return curves;
    };
    const auto frozen=rows();
    const auto read=[&](unsigned end,unsigned selected){
        const auto& keys=original.lanes[0].track.keys;
        Params p{H<Params>()};
        const auto rc=probe.curveParameters(&p);
        if(rc||p.xMin!=keys[end-1].frame||p.xMax!=keys[end].frame)
            std::printf("Authored camera read rc=%d end=%u marks=%u range=%g..%g\n",rc,end,p.selectedCount,p.xMin,p.xMax);
        Require(rc==MMS_OK&&p.mode==MMS_UI_CURVE_VALUE&&p.kind==MMS_TIMELINE_CAMERA&&p.axis==0&&
                p.channel==MMS_UI_CURVE_CHANNEL_X&&p.curveRevision&&p.sceneRevision==app.SceneRevision()&&
                p.selectedCount==selected&&p.xMin==keys[end-1].frame&&p.xMax==keys[end].frame&&
                p.startValue==keys[end-1].value&&p.endValue==keys[end].value,
                "resolve the authored subinterval and its double-precision hidden endpoint");
        return p;
    };
    const auto exercise=[&](unsigned end,unsigned handle,Point request){
        const bool marked=end==2;
        const SelectedTimelineKeys selection=marked?SelectedTimelineKeys{CameraSelection(-8)}:SelectedTimelineKeys{};
        select(selection);
        app.CurrentFrame()=-24;
        const auto source=read(end,unsigned(marked));
        const unsigned side=handle-1,other=1-side;
        const auto& keys=original.lanes[0].track.keys;
        const auto& a=keys[end-1];
        const auto& b=keys[end];
        const double span=b.frame-a.frame;
        Require(source.weights[0]==a.outWeight&&source.weights[1]==b.inWeight&&
                same(source.controls[0],{a.frame+span*a.outWeight,a.value+span*a.outWeight*a.outSlope})&&
                same(source.controls[1],{b.frame-span*b.inWeight,b.value-span*b.inWeight*b.inSlope}),
                "read both hidden-point handles independently of the native timing bytes");
        auto expected=original;
        auto& hidden=expected.lanes[0].track.keys[1];
        if(!side){
            hidden.outWeight=(request.x-a.frame)/span;
            hidden.outSlope=(request.y-a.value)/(hidden.outWeight*span);
        }else{
            hidden.inWeight=(b.frame-request.x)/span;
            hidden.inSlope=(b.value-request.y)/(hidden.inWeight*span);
        }
        const auto verify=[&](bool edited){
            const auto live=read(end,unsigned(marked));
            const auto current=rows();
            Require(au::detail::SameTrack(current->Data(),edited?expected:original)&&
                    au::detail::SameTrack(frozen->Data(),original),
                    "change one side only, retaining the adjacent segment, all other lanes and the frozen author");
            Require(same(live.controls[side],edited?request:source.controls[side])&&
                    same(live.controls[other],source.controls[other])&&live.weights[other]==source.weights[other]&&
                    history->UndoCount()==initialUndo+2+edited&&app.CurrentFrame()==-24&&!GetCapture(),
                    "exact facing weight and single-step camera history survive a hidden-point edit");
            ExpectTimelineKeys(app,probe,selection);
            if(edited){
                const auto opposite=source.controls[other];
                const double at=(a.frame+3*(request.x+opposite.x)+b.frame)/8;
                const double value=(a.value+3*(request.y+opposite.y)+b.value)/8;
                Require(std::abs(ac::Evaluate(current->Data().lanes[0].track,at).value-value)<.0001,
                        "the edited subinterval follows the independent cubic midpoint");
            }
        };
        const auto redo=history->RedoCount();
        Point fitted{};
        Require(probe.parameterPreview(&source,handle,&request,&fitted)==MMS_OK&&same(fitted,request)&&
                probe.parameterCommand(&source,handle,&request,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED,
                "preview a hidden control and discard the DLL command on callback failure");
        Settle(app);
        verify(false);
        Require(app.SceneRevision()==source.sceneRevision&&history->RedoCount()==redo,
                "preview and cancellation preserve both history branches and the scene revision");
        Require(probe.parameterCommand(&source,handle,&request,DraftPlan::Submit)==MMS_OK,
                "the DLL commits one side of the internal camera point");
        Settle(app);
        verify(true);
        Require(probe.parameterCommand(&source,handle,&source.controls[side],DraftPlan::Submit)==MMS_E_STALE,
                "reject the previous subinterval snapshot after publication");
        for(int id:{400,401,400}){
            command(id);
            verify(id==401);
        }
    };
    exercise(2,MMS_UI_CURVE_FIRST,{-20.5,10.125});
    exercise(1,MMS_UI_CURVE_SECOND,{-26.5,-3.625});
    const auto previous=read(1,0);
    app.CurrentFrame()=-23;
    read(2,0);
    Require(probe.parameterCommand(&previous,MMS_UI_CURVE_SECOND,&previous.controls[1],DraftPlan::Submit)==MMS_E_STALE,
            "crossing the hidden key retires the prior parameter target");
    select({CameraSelection(-8)});
    for(unsigned axis:{6u,7u}){
        const bool distance=axis==6;
        configure({MMS_UI_CURVE_VALUE,distance?MMS_UI_CURVE_CHANNEL_CAMERA_DISTANCE:
                   MMS_UI_CURVE_CHANNEL_CAMERA_FOV,axis,0});
        Params p{H<Params>()};
        Require(probe.curveParameters(&p)==MMS_OK&&p.axis==axis&&p.xMin==(distance?-32:-17)&&
                p.xMax==-8&&p.selectedCount==1,"read the distance or field of view interval independently");
        const auto start=history->UndoCount();
        const auto before=rows();
        Point effective{123,456};
        // A distance of -32 rises by 3*u*(1-u)^2*(controlY+32).
        // u=15/24 is the projection switch. The first control crosses
        // zero inside the orthographic suffix, the second only before it.
        const Point bad=distance?Point{-24,130}:Point{-16.99999,900000};
        Require(probe.parameterPreview(&p,MMS_UI_CURVE_FIRST,&bad,&effective)==MMS_E_ARGUMENT&&
                effective.x==123&&effective.y==456&&
                probe.parameterCommand(&p,MMS_UI_CURVE_FIRST,&bad,DraftPlan::Submit)==MMS_E_ARGUMENT&&
                rows()==before&&history->UndoCount()==start,
                "reject an internal projection singularity or out-of-domain slope without publishing");
        const Point good=distance?Point{-24,50}:Point{-14.625,100.25};
        if(distance){
            const Point local{-24,-20};
            constexpr unsigned iterations=2048;
            for(bool crossing:{false,true}){
                const auto& value=crossing?good:local;
                const auto t=std::chrono::steady_clock::now();
                for(unsigned i=0;i<iterations;++i)
                    if(probe.parameterPreview(&p,MMS_UI_CURVE_FIRST,&value,&effective)!=MMS_OK||!same(effective,value))
                        Require(false,"preview distance with a frozen hidden orthographic switch");
                const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t).count();
                std::printf("Curve DLL authored distance %s: %u previews, %.1f ns/call\n",
                            crossing?"perspective crossing":"same sign",iterations,ns/iterations);
            }
        }
        Require(probe.parameterPreview(&p,MMS_UI_CURVE_FIRST,&good,&effective)==MMS_OK&&same(effective,good)&&
                probe.parameterCommand(&p,MMS_UI_CURVE_FIRST,&good,DraftPlan::Submit)==MMS_OK,
                "allow perspective-only zero crossings and a finite field-of-view control");
        Settle(app);
        Params updated{H<Params>()};
        Require(probe.curveParameters(&updated)==MMS_OK&&same(updated.controls[0],good)&&
                updated.weights[1]==p.weights[1]&&history->UndoCount()==start+1&&
                rows()->Data().lanes[8].track.keys[1].frame==-17,
                "the edited camera control retains the projection switch and exact facing weight");
        command(400);
        Require(au::detail::SameTrack(rows()->Data(),original)&&history->UndoCount()==start,
                "one undo restores every authored lane and timing");
    }
    std::puts("Curve DLL authored camera limits PASS: hidden orthographic suffix, perspective crossing and FOV");
    app.CurrentFrame()=initialFrame;
    select({CameraSelection(33)});
    configure(initial);
    command(400);
    command(400);
    ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    Require(history->UndoCount()==initialUndo&&!nf::Count(&app)&&app.CurrentFrame()==initialFrame&&
            !std::memcmp(app.CameraKeys()+app.CameraKeys()[0].next,&positive,sizeof(positive)),
            "undo both fixture operations and restore the original positive camera");
    std::puts("Curve DLL authored camera Value PASS: hidden sides, precise opposite, adjacent lanes, cancel, stale, undo and redo");
}
