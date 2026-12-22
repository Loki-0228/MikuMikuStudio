// The host fixture can take its plot out of service between two paints.
// Do not pump messages until the DC and child visibility have been restored.
class DetachedCurvePanel {
    MMDApp& app_;
    const HDC dc_;
    const HWND controls_[2];
    bool visible_[2]{};
    static LRESULT CALLBACK Observe(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
        if(msg==CB_GETCURSEL||msg==BM_GETCHECK)
            ++reinterpret_cast<DetachedCurvePanel*>(data)->queries;
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
public:
    unsigned queries=0;
    explicit DetachedCurvePanel(MMDApp& app):app_(app),dc_(app.CurveDC()),
        controls_{GetDlgItem(app.MainWindow(),panel::kInterpCurveCombo),
                  GetDlgItem(app.MainWindow(),panel::kPhysicsFrameCheckbox)}{
        Require(dc_&&controls_[0]&&controls_[1],"save the original plot and channel/link controls");
        for(unsigned i=0;i<2;++i)visible_[i]=(GetWindowLongPtrW(controls_[i],GWL_STYLE)&WS_VISIBLE)!=0;
    }
    DetachedCurvePanel(const DetachedCurvePanel&)=delete;
    void Hide(){
        for(const auto child:controls_){
            ShowWindow(child,SW_HIDE);
            Require(!IsWindowVisible(child)&&SetWindowSubclass(child,Observe,1,reinterpret_cast<DWORD_PTR>(this)),
                    "observe native selector reads while the controls are hidden");
        }
        app_.CurveDC()=nullptr;
        queries=0;
    }
    ~DetachedCurvePanel(){
        app_.CurveDC()=dc_;
        for(const auto child:controls_)RemoveWindowSubclass(child,Observe,1);
        for(unsigned i=0;i<2;++i)ShowWindow(controls_[i],visible_[i]?SW_SHOWNA:SW_HIDE);
    }
};

// Keep the native editor on another axis and mark a different bone. Only
// the evaluation source and the authored endpoints identify this edit.
template<class Command>
void CheckTargetBoneCurve(MMDApp& app,const Probe& probe,const MmsUiCurveParametersV1& base,
                          const MmsBoneCurvePageV1& baseline,const Command& command){
    stage="curve-independent-target";
    auto* history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto frame=app.CurrentFrame();
    const auto settings=[&]{
        MmsUiCurveSettingsV1 state{H<MmsUiCurveSettingsV1>()};
        Require(probe.curveSettings(&state)==MMS_OK,"read the independent editor's active axis");
        return state;
    };
    const auto original=settings();
    SelectedTimelineKeys saved;
    const auto selection=ReadTimelineSelection(app,probe,&saved);
    const SelectedTimelineKeys other{{MMS_TIMELINE_BONE,base.ownerSlot,0,0,0}};
    Require(base.boneIndex==1&&base.axis==0&&baseline.keyCount==2&&baseline.totalKeys==2,
            "use the previously authored two-key X channel of the movable bone");
    ChooseTimelineKeys(app,probe,selection,MMS_SELECTION_REPLACE,other);
    Settle(app);
    const auto selected=settings();
    const MmsUiCurveOptionsV1 y{MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_Y,1,selected.options.flags};
    Require(probe.settingsCommand(&selected,&y,DraftPlan::Submit)==MMS_OK,"move the active editor to Y");
    Settle(app);
    const auto scene=app.SceneRevision();
    const auto dirty=app.state.sceneModified;
    const auto read=[&](uint32_t axis){
        MmsBoneCurveInfoV1 info{};
        MmsBoneCurvePageV1 page{};
        Require(probe.boneCurveAxis(base.boneIndex,axis,&info,&page)==MMS_OK,
                "read authored data through a new evaluation lease");
        return page;
    };
    const auto sibling=read(1);
    const auto check=[&](const MmsBoneCurvePageV1& expected,auto nUndo,auto nRedo){
        const auto actual=read(0),otherAxis=read(1);
        const auto active=settings();
        ExpectTimelineKeys(app,probe,other);
        Require(!std::memcmp(&actual,&expected,sizeof(actual))&&!std::memcmp(&otherAxis,&sibling,sizeof(otherAxis))&&
                !std::memcmp(&active.options,&y,sizeof(y))&&app.CurrentFrame()==frame&&!GetCapture()&&
                !plugins::UiPointerActive(&app)&&history->UndoCount()==nUndo&&history->RedoCount()==nRedo,
                "only the addressed X handle changes, preserving Y, marks, playhead and both history branches");
    };
    check(baseline,undo,redo);
    MmsBoneCurveHandleV1 request{};
    const auto captured=probe.targetCapture(base.boneIndex,0,&request);
    if(captured)std::printf("Independent capture rc=%d\n",captured);
    Require(captured==MMS_OK&&request.bone.lo==baseline.bone.lo&&request.bone.hi==baseline.bone.hi&&
            request.firstFrame==baseline.keys[0].frame&&request.lastFrame==baseline.keys[1].frame,
            "resolve the stable unmarked target and reject cross-thread and out-of-command writes");
    stage="curve-independent-preview";
    MmsBoneCurvePreviewV1 preview{H<MmsBoneCurvePreviewV1>()};
    const auto reject=[&](const MmsBoneCurveHandleV1& invalid,MmsResult expected){
        preview.value=-71.;
        const auto savedOutput=preview;
        Require(probe.targetPreview(&invalid,&preview)==expected&&!std::memcmp(&savedOutput,&preview,sizeof(preview)),
                "a rejected preview preserves all caller bytes");
    };
    auto invalid=request;
    ++invalid.model.generation;
    reject(invalid,MMS_E_STALE);
    invalid=request;
    invalid.axis=MMS_BONE_CURVE_AXIS_COUNT;
    reject(invalid,MMS_E_ARGUMENT);
    request.frame=base.controls[0].x;
    request.value=base.controls[0].y;
    Require(probe.targetPreview(&request,&preview)==MMS_OK&&!preview.changed&&
            !std::memcmp(&preview.first,&baseline.keys[0],sizeof(preview.first))&&
            !std::memcmp(&preview.last,&baseline.keys[1],sizeof(preview.last)),
            "resubmitting the precise outgoing position preserves the authored interval");
    request.frame=1.875;
    const auto start=std::chrono::steady_clock::now();
    constexpr unsigned count=1024;
    for(unsigned i=0;i<count;++i){
        request.value=5.21875-double(count-1-i)/1024.;
        Require(probe.targetPreview(&request,&preview)==MMS_OK&&preview.changed==1&&
                std::abs(preview.frame-request.frame)<1e-9&&std::abs(preview.value-request.value)<1e-9,
                "preview an unsnapped value with no active X panel or pointer");
    }
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    auto expected=baseline;
    auto& first=expected.keys[0];
    first.outWeight=preview.first.outWeight;
    first.outSlope=preview.first.outSlope;
    first.tangent=MMS_BONE_TANGENT_FREE;
    const double dt=first.outWeight*(request.lastFrame-request.firstFrame);
    Require(!std::memcmp(&first,&preview.first,sizeof(first))&&
            !std::memcmp(&expected.keys[1],&preview.last,sizeof(preview.last))&&
            std::abs(first.frame+dt-request.frame)<1e-9&&std::abs(first.value+dt*first.outSlope-request.value)<1e-9,
            "the exact preview preserves both keys except the requested outgoing control");
    const auto invoke=[&](DraftPlan plan,MmsResult wanted){
        const auto calls=probe.State().invokes;
        const auto rc=probe.targetCommand(&request,plan);
        if(rc!=wanted)std::printf("Independent command rc=%d expected=%d\n",rc,wanted);
        Require(rc==wanted&&probe.State().invokes==calls+1,"submit a target through one real command callback");
        Settle(app);
    };
    check(baseline,undo,redo);
    stage="curve-independent-cancel";
    invoke(DraftPlan::Cancel,MMS_E_CANCELLED);
    check(baseline,undo,redo);
    Require(app.SceneRevision()==scene&&app.state.sceneModified==dirty,
            "preview and prepared cancellation leave the scene unchanged");
    stage="curve-independent-commit";
    invoke(DraftPlan::Submit,MMS_OK);
    check(expected,undo+1,0);
    Require(history->NextKind(false)==plugins::HistoryKind::PluginMotion,"the transaction uses shared motion history");
    stage="curve-independent-stale";
    reject(request,MMS_E_STALE);
    invoke(DraftPlan::Submit,MMS_E_STALE);
    check(expected,undo+1,0);
    Require(probe.targetRelease()==MMS_OK,"release the retired evaluation source before undo");
    stage="curve-independent-history";
    command(400);check(baseline,undo,1);
    command(401);check(expected,undo+1,0);
    stage="curve-independent-signed-replay";
    const auto seek=[&](int position){
        const HWND field=GetDlgItem(app.MainWindow(),panel::kCurrentFrameEdit);
        Require(field&&SetWindowTextW(field,std::to_wstring(position).c_str()),"enter the signed playhead frame");
        SendMessageW(field,WM_KEYDOWN,VK_RETURN,0);
        Settle(app);
        Require(app.CurrentFrame()==position,"seek through the current-frame control");
    };
    seek(-5);
    const auto& bone=mdl::Mdl(app.ModelSlot(base.ownerSlot))->boneTable[base.boneIndex];
    const auto beforeX=bone.trans[0];
    for(bool redoStep:{false,true}){
        command(redoStep?401:400);
        const auto page=read(0);
        Require(app.CurrentFrame()==-5&&bone.trans[0]==beforeX&&
                !std::memcmp(&page,redoStep?&expected:&baseline,sizeof(page))&&
                history->UndoCount()==undo+unsigned(redoStep)&&history->RedoCount()==unsigned(!redoStep),
                "signed seek permits undo and redo without replacing the negative pose");
    }
    seek(frame);
    command(400);check(baseline,undo,1);
    std::puts("Curve DLL independent signed replay PASS");
    ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_REPLACE,saved);
    Settle(app);
    const auto current=settings();
    Require(probe.settingsCommand(&current,&original.options,DraftPlan::Submit)==MMS_OK,"restore the original axis");
    Settle(app);
    ExpectTimelineKeys(app,probe,saved);
    std::printf("Curve DLL independent bone edit PASS: %u previews %.3f us/call, cancel, stale, undo, redo\n",
                count,elapsed/count);
}

#include "ui_panel_curve_checks.inc"

// The probe's parameter command has no region, geometry lease or simulated
// pointer. Compare its result to the separate plot and native track readers.
template<class View,class Raw,class Command>
void CheckCurveParameterCommand(MMDApp& app,const Probe& probe,const View& view,const Raw& raw,const Command& command){
    stage="curve-parameter-baseline";
    const auto original=view();
    const bool camera=original.kind==MMS_TIMELINE_CAMERA;
    const bool rate=original.mode==MMS_UI_CURVE_RATE;
    const unsigned grip=rate?MMS_UI_CURVE_FIRST:MMS_UI_CURVE_SECOND;
    const unsigned index=grip-1,opposite=1-index;
    const auto close=[](double a,double b){return std::abs(a-b)<1e-8;};
    const auto same=[&](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b){return close(a.x,b.x)&&close(a.y,b.y);};
    const auto read=[&]{
        MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
        const auto result=probe.curveParameters(&p);
        if(result)std::printf("Parameter read camera=%d rate=%d result=%d\n",int(camera),int(rate),result);
        const auto plot=view();
        constexpr unsigned editable=MMS_UI_CURVE_CONTROLS|MMS_UI_CURVE_EDITABLE;
        Require(result==MMS_OK&&p.projectEpoch==plot.target.projectEpoch&&p.sceneRevision==app.SceneRevision()&&
                p.curveRevision==plot.curveRevision&&p.kind==plot.kind&&p.mode==plot.mode&&
                (p.flags&editable)==editable&&p.ownerSlot==plot.ownerSlot&&p.channel==0&&
                p.selectedCount==1&&p.axis==plot.axis&&p.boneIndex==plot.boneIndex&&
                p.xMin==plot.xMin&&p.xMax==plot.xMax&&p.yMin==plot.yMin&&p.yMax==plot.yMax,
                "parameter snapshot identifies the same active interval as the independently queried plot");
        for(unsigned i=0;i<2;++i){
            const auto dt=i?p.xMax-p.controls[i].x:p.controls[i].x-p.xMin;
            Require(same(p.controls[i],plot.controls[i].value)&&std::isfinite(p.weights[i])&&p.weights[i]>=0&&
                    close(dt,p.weights[i]*(p.xMax-p.xMin)),"read both precise controls and normalized time weights");
        }
        Require(!GetCapture()&&!plugins::UiPointerActive(&app),"parameter editing never owns a pointer");
        return p;
    };
    SelectionNotifications events{app,probe};
    events.Start();
    const auto base=events.Curve();
    const auto direct=read();
    Require(!std::memcmp(&base,&direct,sizeof(base)),"edit the exact source sampled in the public selection callback");
    Require(rate?(base.startValue==0&&base.endValue==127):
                 (base.endValue==(camera?12.125:3.25)&&base.startValue==(camera?app.CameraKeys()[0].eye[0]:0.0)),
            "parameter endpoints are the animation values, distinct from the padded display range");
    const auto before=raw();
    struct AxisRead {MmsBoneCurveInfoV1 info{};MmsBoneCurvePageV1 page{};};
    const auto snapshotAxis=[&]{
        AxisRead snapshot;
        if(!camera&&!rate)Require(probe.boneCurveAxis(base.boneIndex,0,&snapshot.info,&snapshot.page)==MMS_OK,
            "query a selector-dependent bone independently of local-only sampling");
        return snapshot;
    };
    const auto originalAxis=snapshotAxis();
    const auto expectAxis=[&](const AxisRead& expected){
        if(camera||rate)return;
        const auto actual=snapshotAxis();
        Require(!std::memcmp(&actual.info,&expected.info,sizeof(actual.info))&&
                !std::memcmp(&actual.page,&expected.page,sizeof(actual.page)),
                "the frozen axis, rotation mode and exact handles match the current history branch");
    };
    auto* history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto frame=app.CurrentFrame();
    const auto dirty=app.state.sceneModified;
    const auto unchanged=[&]{
        const auto p=read();
        Require(!std::memcmp(&p,&base,sizeof(base))&&raw()==before&&history->UndoCount()==undo&&
                history->RedoCount()==redo&&app.CurrentFrame()==frame&&app.state.sceneModified==dirty,
                "local preview, cancellation and rejection preserve the entire curve and journal");
    };
    // The Value coordinates cannot be reproduced by quantizing to a pixel
    // or the quarter-unit grid used by the ordinary pointer probe.
    const MmsUiGeometryPointV1 point=rate?MmsUiGeometryPointV1{31,83}:
        (camera?MmsUiGeometryPointV1{21.543212890625,10.288818359375}:MmsUiGeometryPointV1{8.648193359375,2.373046875});
    const auto invoke=[&](const MmsUiCurveParametersV1& source,MmsUiGeometryPointV1 value,
                          DraftPlan plan,MmsResult expected){
        const auto count=probe.State().invokes;
        const auto result=probe.parameterCommand(&source,grip,&value,plan);
        if(result!=expected)std::printf("Parameter command plan=%u got=%d expected=%d\n",unsigned(plan),result,expected);
        Require(result==expected&&probe.State().invokes==count+(plan==DraftPlan::Off?0:1),
                "the command executes exactly once and reports its final status through mms.ui.invoke");
        Settle(app);
    };
    stage="curve-parameter-preview";
    invoke(base,point,DraftPlan::Off,MMS_E_NOT_READY);
    unchanged();
    MmsUiGeometryPointV1 effective{};
    if(!rate){
        if(!camera){
            MmsUiGeometryPointV1 steep{base.xMax,1e15}, untouched{-7,42};
            Require(probe.parameterPreview(&base,grip,&steep,&untouched)==MMS_E_ARGUMENT&&
                    untouched.x==-7&&untouched.y==42,"reject a slope outside the bone writer's supported domain");
            invoke(base,steep,DraftPlan::Submit,MMS_E_ARGUMENT);
            unchanged();
        }
        const MmsUiGeometryPointV1 crossing{base.xMin,point.y};
        Require(probe.parameterPreview(&base,grip,&crossing,&effective)==MMS_OK&&
                effective.x>base.controls[0].x&&effective.x<base.controls[1].x&&close(effective.y,crossing.y),
                "a crossing incoming grip is constrained by the actual neighboring grip");
    }
    constexpr unsigned samples=1024;
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<samples;++i){
        const auto& request=(i&1)?point:base.controls[index];
        if(probe.parameterPreview(&base,grip,&request,&effective)!=MMS_OK||!same(effective,request))
            throw std::runtime_error("loss of precision during continuous parameter previews");
    }
    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    // Discard the local preview. There is no transaction to keep alive.
    unchanged();
    stage="curve-parameter-rejection";
    invoke(base,point,DraftPlan::FailAfterSubmit,MMS_E_CANCELLED);
    unchanged();
    expectAxis(originalAxis);
    invoke(base,base.controls[index],DraftPlan::Submit,MMS_OK);
    unchanged();
    stage="curve-parameter-commit";
    invoke(base,point,DraftPlan::Submit,MMS_OK);
    const auto changed=read();
    const auto after=raw();
    const auto editedAxis=snapshotAxis();
    Require(same(changed.controls[index],point)&&same(changed.controls[opposite],base.controls[opposite])&&
            close(changed.weights[opposite],base.weights[opposite])&&app.CurrentFrame()==frame&&
            history->UndoCount()==undo+1&&!history->RedoCount()&&
            history->NextKind(false)==(camera?plugins::HistoryKind::GlobalKeys:plugins::HistoryKind::ModelKeys),
            "one parameter edit preserves the other control and adds just one history entry");
    if(rate){
        auto expected=before;
        expected[0]=uint8_t(point.x);
        expected[camera?6:4]=uint8_t(point.y);
        Require(after==expected,"the parameter edit touches exactly two native interpolation bytes");
    }else{
        const auto verify=[&](const auto& keys){
            Require(keys.size()==2,"two authored keys define the parameter interval");
            const auto& a=keys.front();
            const auto& b=keys.back();
            const double span=double(b.frame)-a.frame,out=a.outWeight*span,in=b.inWeight*span;
            Require(same({b.frame-in,b.value-in*b.inSlope},point)&&
                    same({a.frame+out,a.value+out*a.outSlope},base.controls[0]),
                    "independent authoring data retains the fractional edit and unmodified outgoing control");
        };
        if(camera){
            std::vector<curve_editor::Channel> channels;
            std::wstring error;
            Require(curve_host::Read(app,curve_host::Kind::Camera,0,channels,error)&&!channels.empty(),
                    "read actual camera data after the parameter command");
            verify(channels.front().track.keys);
        }else{
            bone_curve::Tracks tracks;
            Require(bone_curve::ReadDetached(app.SelectedModel(),int(base.boneIndex),tracks),
                    "read actual bone data after the parameter command");
            verify(tracks[0].keys);
            const auto& page=editedAxis.page;
            Require((editedAxis.info.flags&MMS_BONE_CURVE_AUTHORED)&&editedAxis.info.keyCounts[0]==2&&
                    page.totalKeys==2&&page.keyCount==2,"read the edited positive X axis through the ordinary DLL");
            for(unsigned i=0;i<2;++i){
                const auto& k=page.keys[i];const auto& exact=tracks[0].keys[i];
                Require(k.frame==exact.frame&&k.value==exact.value&&k.inSlope==exact.inSlope&&
                        k.outSlope==exact.outSlope&&k.inWeight==exact.inWeight&&k.outWeight==exact.outWeight,
                        "DLL curve page retains both double-precision controls after the command");
            }
        }
    }
    stage="curve-parameter-stale";
    effective={-19,39};
    Require(probe.parameterPreview(&base,grip,&point,&effective)==MMS_E_STALE&&effective.x==-19&&effective.y==39,
            "an old parameter snapshot cannot project a new control or alter the output");
    invoke(base,base.controls[index],DraftPlan::Submit,MMS_E_STALE);
    Require(history->UndoCount()==undo+1&&raw()==after&&same(read().controls[index],point),
            "the retired parameter snapshot cannot write over a newer edit");
    stage="curve-parameter-history";
    for(const auto id:{400u,401u,400u}){
        command(id);
        const auto p=read();
        const bool restored=id==400;
        expectAxis(restored?originalAxis:editedAxis);
        Require(raw()==(restored?before:after)&&same(p.controls[index],restored?base.controls[index]:point)&&
                same(p.controls[opposite],base.controls[opposite])&&history->UndoCount()==undo+(restored?0:1)&&
                history->RedoCount()==(restored?1:0),"single undo and redo round-trip the parameter edit");
    }
    if(!camera&&!rate)std::puts("Curve DLL positive bone snapshot PASS: external parent, cancel, commit, undo, redo");
    events.Silent();
    events.Stop();
    std::printf("Curve DLL event %s %s PASS: preview, reject, commit, undo, redo, no selection churn\n",
                camera?"camera":"bone",rate?"Rate":"Value");
    if(!camera&&!rate){
        CheckTargetBoneCurve(app,probe,base,originalAxis.page,command);
        expectAxis(originalAxis);
        Require(raw()==before&&history->UndoCount()==undo&&history->RedoCount()==1,
                "restore the original native controls and selection before detached-panel tests");
    }
    stage="curve-parameter-detached";
    auto source=read();
    {
        DetachedCurvePanel panel(app);
        panel.Hide();
        const auto snapshot=[&]{
            MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
            const auto reads=panel.queries;
            const auto rc=probe.curveParameters(&p);
            if(rc||panel.queries!=reads)
                std::printf("Detached read camera=%d rate=%d result=%d queries=%u\n",
                            int(camera),int(rate),rc,panel.queries-reads);
            Require(rc==MMS_OK&&p.sceneRevision==app.SceneRevision()&&p.curveRevision&&
                    p.kind==base.kind&&p.mode==base.mode&&p.channel==base.channel&&p.axis==base.axis&&
                    p.ownerSlot==base.ownerSlot&&p.boneIndex==base.boneIndex&&p.selectedCount==1&&
                    panel.queries==reads&&!app.CurveDC(),"read current business state without querying the plot controls");
            return p;
        };
        const auto first=snapshot();
        Require(!std::memcmp(&source,&first,sizeof(source)),"hiding a panel preserves its exact business snapshot");
        if(!rate){
            // Both selected frames resolve to the same interval. A count or
            // control comparison alone cannot detect this selection change.
            const auto swapMarks=[&]{
                if(camera){
                    auto* keys=app.CameraKeys();
                    std::swap(keys[0].selected,keys[keys[0].next].selected);
                }else{
                    auto* keys=mdl::Mdl(app.SelectedModel())->boneKeys;
                    const auto i=base.boneIndex;
                    std::swap(keys[i].allocated,keys[keys[i].next].allocated);
                }
            };
            swapMarks();
            const auto replacement=snapshot();
            swapMarks();
            source=snapshot();
            Require(replacement.curveRevision!=first.curveRevision&&source.curveRevision!=first.curveRevision&&
                    source.curveRevision!=replacement.curveRevision&&replacement.xMin==first.xMin&&
                    replacement.xMax==first.xMax&&same(replacement.controls[0],first.controls[0])&&
                    same(replacement.controls[1],first.controls[1]),"a silent Value selection change retires both old snapshots");
            effective={-19,39};
            Require(probe.parameterPreview(&first,grip,&point,&effective)==MMS_E_STALE&&
                    effective.x==-19&&effective.y==39,"reselecting the same Value frame cannot revive its old snapshot");
        }
        Require(probe.parameterPreview(&source,grip,&point,&effective)==MMS_OK&&same(effective,point)&&
                !panel.queries&&raw()==before&&history->UndoCount()==undo&&history->RedoCount()==1,
                "preview without a DC, widget reads, host mutation or history");
        const auto rc=probe.parameterCommand(&source,grip,&point,DraftPlan::Submit);
        const auto queries=panel.queries;
        if(rc)std::printf("Detached submit camera=%d rate=%d result=%d\n",int(camera),int(rate),rc);
        Require(rc==MMS_OK&&!app.CurveDC()&&!GetCapture()&&raw()==after&&
                history->UndoCount()==undo+1&&!history->RedoCount(),"submit the same edit with the plot detached");
        const auto live=snapshot();
        Require(live.curveRevision!=source.curveRevision&&same(live.controls[index],point)&&
                same(live.controls[opposite],base.controls[opposite])&&close(live.weights[opposite],base.weights[opposite]),
                "the DLL reads the committed edit before any paint or message pump");
        std::printf("Curve DLL detached %s %s PASS: no DC, read/preview queries=0, submit queries=%u\n",
                    camera?"camera":"bone",rate?"Rate":"Value",queries);
    }
    command(400);
    const auto restored=read();
    Require(raw()==before&&same(restored.controls[index],base.controls[index])&&history->UndoCount()==undo&&
            history->RedoCount()==1,"one undo restores the detached edit and the native plot agrees");
    CheckPanelCurve(app,probe,restored,grip,raw,command);
    std::printf("Curve DLL parameter %s %s PASS: %u previews %.3f us/call, (%.12f,%.12f), failure, stale, undo and redo\n",
                camera?"camera":"bone",rate?"Rate":"Value",samples,us/samples,point.x,point.y);
}
