#include "ui_signed_value_checks.inc"

// The host seeds the motion through the same signed range planner used by
// mms.scene.evaluate. Only the ordinary DLL selects and edits the handles.
void CheckSignedBoneRate(MMDApp& app,const Probe& probe,unsigned bone){
    namespace nf=negative_frames;
    using Rows=std::vector<nf::RegisteredBoneKey>;
    stage="curve-signed-bone-rate";
    const unsigned slot=app.SelectedModelSlot();
    auto* raw=app.SelectedModel();
    const auto& model=*mdl::Mdl(raw);
    const auto tail=model.boneKeys[bone].next;
    const auto positive=model.boneKeys[tail];
    const auto scale=bone_scale::KeyCurve(raw,int(tail));
    auto* history=plugins::NativeHistory(&app);
    Require(history&&!plugins::BoundNativePoseHistory(&app)&&model.selectedBone==int(bone)&&
            positive.frame==12&&positive.allocated&&app.CurrentFrame()==12,"start on the ordinary positive bone key");
    const auto undo=history->UndoCount();
    const auto settings=[&]{
        MmsUiCurveSettingsV1 s{H<MmsUiCurveSettingsV1>()};
        Require(probe.curveSettings(&s)==MMS_OK,"read the current bone editor settings");
        return s;
    };
    const auto initial=settings().options;
    const auto configure=[&](MmsUiCurveOptionsV1 options){
        const auto source=settings();
        Require(probe.settingsCommand(&source,&options,DraftPlan::Submit)==MMS_OK,
                "configure the signed curve editor with the plugin command");
    };
    const auto identity=[&](int frame){return MmsSelectionKeyV1{MMS_TIMELINE_BONE,slot,bone,frame,0};};
    const auto select=[&](const SelectedTimelineKeys& keys){
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,keys);
        ExpectTimelineKeys(app,probe,keys);
    };
    const auto command=[&](unsigned id){SendMessageW(app.MainWindow(),WM_COMMAND,id,0);Settle(app);};
    const auto rows=[&]{
        Rows keys;
        nf::VisitRegisteredBoneKeys(app,raw,&keys,[](void* out,const nf::RegisteredBoneKey& key){
            static_cast<Rows*>(out)->push_back(key);
        });
        std::sort(keys.begin(),keys.end(),[](const auto& a,const auto& b){
            return a.bone==b.bone?a.frame<b.frame:a.bone<b.bone;
        });
        return keys;
    };
    const auto expectRows=[&](const Rows& expected){
        const auto live=rows();
        Require(live.size()==expected.size(),"preserve all signed bone rows");
        for(size_t i=0;i<live.size();++i){
            const auto& a=live[i];
            const auto& b=expected[i];
            Require(a.bone==b.bone&&a.frame==b.frame&&a.selected==b.selected&&a.nativeControls==b.nativeControls&&
                    a.physicsKnown==b.physicsKnown&&a.physicsDisabled==b.physicsDisabled&&a.values==b.values&&
                    a.interpolation==b.interpolation&&a.scaleInterpolation==b.scaleInterpolation,
                    "compare every signed pose, physics flag, native control and mark including unrelated legacy rows");
        }
    };
    const auto original=rows();
    // Keep the existing legacy keys at -10, -6 and on the other bone intact.
    // At half time the incoming symmetric X coordinates give u=1/2.
    MmsBoneMotionKeyV1 seed[2]{};
    for(unsigned i=0;i<2;++i){
        auto& key=seed[i];
        key.h=H<MmsBoneMotionKeyV1>();
        key.frame=i?-16:-24;
        key.flags=MMS_MOTION_KEY_NATIVE_CONTROLS|MMS_MOTION_KEY_PHYSICS_KNOWN|
                  (i?MMS_MOTION_KEY_PHYSICS_DISABLED:0u);
        key.position[0]=i?5.0:1.0;
        key.position[1]=i?-3.0:2.0;
        key.position[2]=i?2.5:-1.25;
        key.rotation[1]=i?.6:0.;
        key.rotation[3]=i?.8:1.;
        key.scale[0]=i?1.5:1.0;
        key.scale[1]=i?.25:-.125;
        key.scale[4]=key.scale[8]=1;
        std::copy_n(positive.interpolation,16,key.interpolation);
        key.interpolation[0]=32;key.interpolation[4]=20;
        key.interpolation[8]=95;key.interpolation[12]=36;
        // Different controls on each endpoint expose accidental use of the
        // left key for the right key's incoming segment.
        if(i){
            // Y is also used for a uniform mixed-sign Rate selection.
            key.interpolation[2]=41;key.interpolation[6]=12;
            key.interpolation[10]=92;key.interpolation[14]=103;
        }
        std::copy_n(scale.begin(),4,key.scaleInterpolation);
    }
    std::shared_ptr<plugins::HistoryChange> change;
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> tx;
    Require(plugins::PlanSignedBoneMotionRange(app,*history,slot,-24,-16,{{bone,seed,2}},change)==MMS_OK&&change&&
            history->PrepareNative(plugins::kBoneMotionRangeHistoryLabel,std::move(change),tx)==MMS_OK&&
            history->CommitNative(std::move(tx))==MMS_OK&&history->UndoCount()==undo+1,
            "install two native signed bone endpoints in the shared journal");
    const auto capture=[&]{return nf::ModelSamplingState::Capture(app,raw,64ull*1024*1024);};
    const auto sample=[&](const auto& snapshot,double y){
        BoneMotionSample value{};
        const double expected=1+4*(3*(y+36)+127)/(8*127);
        Require(snapshot&&snapshot->SampleBone(int(bone),-20,value)&&std::abs(value.position[0]-expected)<.002,
                "the production signed sampler follows the right endpoint's incoming Bezier");
    };
    const auto frozen=capture();
    sample(frozen,20);
    const auto right=identity(-16);
    for(unsigned channel:{MMS_UI_CURVE_CHANNEL_X,MMS_UI_CURVE_CHANNEL_Y,MMS_UI_CURVE_CHANNEL_BONE_SCALE}){
        const bool linked=channel==MMS_UI_CURVE_CHANNEL_X;
        const bool scaling=channel==MMS_UI_CURVE_CHANNEL_BONE_SCALE;
        configure({MMS_UI_CURVE_RATE,channel,MMS_UI_CURVE_AXIS_AUTO,linked?MMS_UI_CURVE_LINKED:0u});
        SelectedTimelineKeys keys{right};
        if(!linked)keys.push_back(identity(12));
        select(keys);
        const auto baseline=rows();
        auto expected=baseline;
        auto tailBefore=model.boneKeys[tail],tailAfter=tailBefore;
        auto scaleAfter=scale;
        const uint8_t x=linked?32:27,y=linked?84:61;
        bool leftSeen=false,rightSeen=false;
        for(auto& key:expected){
            if(key.bone!=int(bone)||(key.frame!=-24&&key.frame!=-16))continue;
            const bool left=key.frame==-24;
            Require(key.nativeControls&&key.physicsKnown&&key.physicsDisabled==!left&&key.selected==!left,
                    "both new endpoints carry native controls and distinct physics flags");
            if(left){
                leftSeen=true;
                if(linked){key.interpolation[8]=127-x;key.interpolation[12]=127-y;}
            }else{
                rightSeen=true;
                if(scaling){key.scaleInterpolation[0]=x;key.scaleInterpolation[1]=y;}
                else{key.interpolation[channel]=x;key.interpolation[channel+4]=y;}
            }
        }
        Require(leftSeen&&rightSeen,"both requested signed keys are present");
        if(scaling){scaleAfter[0]=x;scaleAfter[1]=y;}
        else if(!linked){tailAfter.interpolation[channel]=x;tailAfter.interpolation[channel+4]=y;}
        const auto read=[&]{
            MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
            const auto rc=probe.curveParameters(&p);
            if(rc)std::printf("Signed bone read channel=%u rc=%d\n",channel,rc);
            Require(rc==MMS_OK&&p.kind==MMS_TIMELINE_BONE&&p.ownerSlot==slot&&p.mode==MMS_UI_CURVE_RATE&&
                    p.channel==channel&&p.selectedCount==keys.size()&&bool(p.flags&MMS_UI_CURVE_LINKED)==linked,
                    "one Rate source includes every selected key of both signs");
            return p;
        };
        const auto base=read();
        const auto* controls=scaling?seed[1].scaleInterpolation:seed[1].interpolation+channel;
        const auto stride=scaling?1:4;
        Require(base.controls[0].x==controls[0]&&base.controls[0].y==controls[stride]&&
                base.controls[1].x==controls[2*stride]&&base.controls[1].y==controls[3*stride],
                "read both original controls from the DLL");
        const auto verify=[&](bool edited){
            expectRows(edited?expected:baseline);
            const auto& native=edited?tailAfter:tailBefore;
            Require(!std::memcmp(model.boneKeys+tail,&native,sizeof(native))&&
                    bone_scale::KeyCurve(raw,int(tail))==(edited?scaleAfter:scale)&&
                    history->UndoCount()==undo+1+edited&&app.CurrentFrame()==12&&model.selectedBone==int(bone),
                    "one shared edit preserves the playhead, active bone and every other positive field");
            ExpectTimelineKeys(app,probe,keys);
            const auto live=read();
            Require(live.controls[0].x==(edited?x:base.controls[0].x)&&live.controls[0].y==(edited?y:base.controls[0].y)&&
                    live.controls[1].x==base.controls[1].x&&live.controls[1].y==base.controls[1].y,
                    "read back the edit with exact untouched opposite handle");
            sample(capture(),edited&&linked?y:20);
            sample(frozen,20);
        };
        const auto redo=history->RedoCount();
        const MmsUiGeometryPointV1 requested{double(x),double(y)};
        MmsUiGeometryPointV1 fitted{};
        if(linked){
            Require((base.flags&MMS_UI_CURVE_SECOND_BLOCKED)&&!(base.flags&MMS_UI_CURVE_FIRST_BLOCKED),
                    "a legacy interval on the right disables only the second linked handle");
            const MmsUiGeometryPointV1 unavailable{90,70};
            fitted={311,312};
            Require(probe.parameterPreview(&base,MMS_UI_CURVE_SECOND,&unavailable,&fitted)==MMS_E_UNSUPPORTED&&
                    fitted.x==311&&fitted.y==312&&
                    probe.parameterCommand(&base,MMS_UI_CURVE_SECOND,&unavailable,DraftPlan::Submit)==MMS_E_UNSUPPORTED,
                    "no partial edit or misleading preview across an unrepresentable join");
            constexpr unsigned samples=2048;
            const auto start=std::chrono::steady_clock::now();
            for(unsigned i=0;i<samples;++i){
                const auto& point=(i&1)?requested:base.controls[0];
                if(probe.parameterPreview(&base,MMS_UI_CURVE_FIRST,&point,&fitted)!=MMS_OK||
                   fitted.x!=point.x||fitted.y!=point.y)throw std::runtime_error("signed linked preview changed");
            }
            const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
            std::printf("Curve DLL native signed preview: %u samples, %.1f ns/call\n",samples,elapsed/samples);
            verify(false);
        }
        Require(probe.parameterPreview(&base,MMS_UI_CURVE_FIRST,&requested,&fitted)==MMS_OK&&
                fitted.x==x&&fitted.y==y,"preview the signed handle without moving the playhead");
        verify(false);
        const auto submit=[&](DraftPlan plan,MmsResult wanted){
            const auto rc=probe.parameterCommand(&base,MMS_UI_CURVE_FIRST,&requested,plan);
            if(rc!=wanted)std::printf("Signed bone command channel=%u rc=%d expected=%d\n",channel,rc,wanted);
            Require(rc==wanted,"report the signed handle command result");
            Settle(app);
        };
        submit(DraftPlan::FailAfterSubmit,MMS_E_CANCELLED);
        verify(false);
        Require(history->RedoCount()==redo,"a cancelled signed request keeps the existing redo branch");
        submit(DraftPlan::Submit,MMS_OK);
        verify(true);
        submit(DraftPlan::Submit,MMS_E_STALE);
        verify(true);
        for(unsigned id:{400u,401u,400u}){
            command(id);
            verify(id==401);
            Require(history->RedoCount()==size_t(id==400),"one undo and redo cover both signs and the linked arm");
        }
        if(linked){
            MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
            {
                Snapshot catalog(probe);
                const auto& entry=Entry(catalog.value,geometryIds[1]);
                Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"lease the signed interpolation component");
            }
            const auto window=app.MainWindow();
            const PointerFixture f{window,probe,g};
            const auto region=f.Add(f.Region(g));
            const POINT pixel{MulDiv(x,int(std::lround(g.widthDip*g.targetDpi/96.))-1,127),
                              MulDiv(127-y,int(std::lround(g.heightDip*g.targetDpi/96.))-1,127)};
            for(bool cancel:{true,false}){
                MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
                Require(probe.curveRead(&g.target,g.geometryRevision,&view)==MMS_OK&&
                        view.curveRevision==read().curveRevision&&view.selectedCount==1&&
                        (view.flags&MMS_UI_CURVE_SECOND_BLOCKED)&&!(view.flags&MMS_UI_CURVE_FIRST_BLOCKED),
                        "published geometry and parameter snapshots agree on the available side");
                MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
                Require(probe.curveHit(&view,&view.controls[1].localDip,&hit)==MMS_OK&&hit.handle==MMS_UI_CURVE_SECOND,
                        "the disabled side retains its exact hit location");
                Require(probe.curveRegion(region,MMS_UI_CURVE_FIRST)==MMS_OK&&probe.draftPlan(DraftPlan::Submit)==MMS_OK,
                        "use the unblocked side with the ordinary DLL pointer editor");
                probe.Plan(region,true);
                const auto down=CurvePixel(f,view.controls[0].localDip);
                f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
                const auto token=probe.draftId();
                f.Send(WM_MOUSEMOVE,pixel.x,pixel.y,MK_LBUTTON);
                Require(GetCapture()==window&&token&&probe.draftRead(token,&fitted)==MMS_OK&&fitted.x==x&&fitted.y==y&&
                        history->UndoCount()==undo+1,"a signed drag previews without publishing");
                expectRows(baseline);
                if(cancel)SendMessageW(window,WM_KEYDOWN,VK_ESCAPE,0);
                f.Send(WM_LBUTTONUP,pixel.x,pixel.y);
                Settle(app);
                MmsResult outcome=91;
                Require(!GetCapture()&&probe.draftResult(token,&outcome)==MMS_OK&&
                        outcome==(cancel?MMS_E_CANCELLED:MMS_OK),"signed drag has one terminal result");
                verify(!cancel);
            }
            Require(probe.draftPlan(DraftPlan::Off)==MMS_OK&&probe.curveRegion(0,0)==MMS_OK&&
                    probe.inputRemove(region)==MMS_OK&&probe.geometryRelease(g.handle)==MMS_OK,
                    "release the signed curve editor");
            command(400);
            verify(false);
            std::puts("Curve DLL signed gesture PASS: blocked hit, active preview, Escape, release, undo");
        }
    }
    configure({MMS_UI_CURVE_RATE,MMS_UI_CURVE_CHANNEL_Y,MMS_UI_CURVE_AXIS_AUTO,MMS_UI_CURVE_LINKED});
    select({identity(-24),right});
    MmsUiCurveParametersV1 both{H<MmsUiCurveParametersV1>()};
    Require(probe.curveParameters(&both)==MMS_OK&&both.selectedCount==2&&
            (both.flags&MMS_UI_CURVE_SECOND_BLOCKED)&&!(both.flags&MMS_UI_CURVE_FIRST_BLOCKED),
            "a blocked neighboring interval protects every member of a multi-selection");
    select({identity(-24)});
    Require(probe.curveParameters(&both)==MMS_OK&&
            !(both.flags&(MMS_UI_CURVE_FIRST_BLOCKED|MMS_UI_CURVE_SECOND_BLOCKED)),
            "new marks on the same ordered keys recompute availability");
    CheckSignedBoneValue(app,probe,bone,configure,select,rows,expectRows);
    stage="curve-signed-bone-rate";
    select({identity(12)});
    configure(initial);
    command(400);
    expectRows(original);
    ExpectTimelineKeys(app,probe,{identity(12)});
    Require(history->UndoCount()==undo&&app.CurrentFrame()==12&&model.selectedBone==int(bone)&&
            !std::memcmp(model.boneKeys+tail,&positive,sizeof(positive))&&bone_scale::KeyCurve(raw,int(tail))==scale,
            "undo the fixture range and preserve the positive bone test source");
    std::puts("Curve DLL native signed bone PASS: linked X, mixed Y and scale, frozen sample, cancel, undo and redo");
}
