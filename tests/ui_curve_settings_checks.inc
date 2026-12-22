// The host prepares a two-key track and independently observes native state.
// The DLL changes modes, lanes and preferences only through negotiated tables.
template<class Key>
void CheckCurveSettings(MMDApp& app,const Probe& probe,const Key& root,const Key& tail,
                        uint8_t& selected,unsigned bone){
    using Settings=MmsUiCurveSettingsV1;
    using Options=MmsUiCurveOptionsV1;
    constexpr auto automatic=MMS_UI_CURVE_AXIS_AUTO;
    const bool camera=bone==UINT32_MAX;
    stage=camera?"curve-settings-camera":"curve-settings-bone";
    const auto main=app.MainWindow();
    const auto history=plugins::NativeHistory(&app);
    Require(history&&selected&&!GetCapture()&&bool(app.CameraMode())==camera,
            "ordinary curve settings start on one marked key with no captured pointer");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto rootBefore=root,tailBefore=tail;
    const auto author=curve_host::CameraAuthoringStamp(app);
    const bool authored=!camera&&bone_curve::HasAuthoredTrack(app.SelectedModel(),int(bone));
    const auto unchanged=[&]{
        Require(!GetCapture()&&app.SceneRevision()==scene&&app.SceneGeneration()==generation&&
                app.CurrentFrame()==frame&&app.state.sceneModified==dirty&&plugins::NativeHistory(&app)==history&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "settings changes leave the scene, playhead, dirty flag and both journal branches untouched");
        Require(!std::memcmp(&root,&rootBefore,sizeof(Key))&&!std::memcmp(&tail,&tailBefore,sizeof(Key))&&
                curve_host::CameraAuthoringStamp(app)==author&&
                (camera||bone_curve::HasAuthoredTrack(app.SelectedModel(),int(bone))==authored),
                "settings changes preserve both native records, authoring and key selection");
    };
    const auto read=[&]{
        Settings s{H<Settings>()};
        const auto rc=probe.curveSettings(&s);
        if(rc)std::printf("Settings read rc=%d camera=%d\n",rc,int(camera));
        Require(rc==MMS_OK&&s.h.size==sizeof(s)&&s.h.major==1&&!s.h.minor&&s.projectEpoch&&
                s.sceneRevision==scene&&s.settingsRevision&&s.kind==(camera?MMS_TIMELINE_CAMERA:MMS_TIMELINE_BONE)&&
                s.ownerSlot==(camera?UINT32_MAX:0u)&&s.boneIndex==bone,
                "identify the active editor independently of the current segment");
        constexpr uint32_t cameraMasks[]{1,2,4,0x38,0x40,0x80,0xff};
        constexpr uint32_t boneMasks[]{1,2,4,0x38,0x1c0,0x1ff};
        const auto& o=s.options;
        Require(o.channel<(camera?7u:6u)&&s.axisMask==(camera?cameraMasks[o.channel]:boneMasks[o.channel])&&
                !(o.flags&~MMS_UI_CURVE_LINKED)&&(o.mode==MMS_UI_CURVE_RATE||o.mode==MMS_UI_CURVE_VALUE)&&
                (o.axis==automatic||(o.mode==MMS_UI_CURVE_VALUE&&o.axis<9&&(s.axisMask&(1u<<o.axis)))),
                "the active group's mask uses the correct camera or bone axis domain");
        return s;
    };
    const auto original=read();
    auto invalid=original;
    invalid.h.minor=1;
    const auto invalidBefore=invalid;
    Require(probe.curveSettings(&invalid)==MMS_E_ARGUMENT&&!std::memcmp(&invalid,&invalidBefore,sizeof(invalid)),
            "an invalid settings output version preserves all caller bytes");
    const auto linked=original.options.flags^MMS_UI_CURVE_LINKED;
    const auto invoke=[&](const Settings& s,Options request,DraftPlan plan,MmsResult expected){
        const auto count=probe.State().invokes;
        const auto prior=app.MessageSeen();
        app.MessageSeen()=0;
        const auto rc=probe.settingsCommand(&s,&request,plan);
        const auto evaluation=app.MessageSeen();
        app.MessageSeen()=prior;
        if(rc!=expected||evaluation)
            std::printf("Settings mode=%u channel=%u axis=%u flags=%u result=%d expected=%d eval=%u\n",
                        request.mode,request.channel,request.axis,request.flags,rc,expected,evaluation);
        Require(rc==expected&&probe.State().invokes==count+(plan==DraftPlan::Off?0:1)&&!evaluation,
                "a direct settings command reports completion without arming scene evaluation");
    };
    const auto apply=[&](const Settings& source,Options request){
        invoke(source,request,DraftPlan::Submit,MMS_OK);
        const auto result=read();
        const bool changed=std::memcmp(&source.options,&request,sizeof(request))!=0;
        Require(result.projectEpoch==source.projectEpoch&&!std::memcmp(&result.options,&request,sizeof(request))&&
                (result.settingsRevision!=source.settingsRevision)==changed,
                "publish the entire choice at command exit and preserve the revision on a no-op");
        return result;
    };
    const auto parameters=[&](const Settings& s,unsigned expectedAxis,unsigned count){
        MmsUiCurveParametersV1 p{H<MmsUiCurveParametersV1>()};
        const auto rc=probe.curveParameters(&p);
        if(rc||p.axis!=expectedAxis||p.selectedCount!=count)
            std::printf("Settings parameters result=%d channel=%u axis=%u count=%u\n",rc,p.channel,p.axis,p.selectedCount);
        Require(rc==MMS_OK&&p.projectEpoch==s.projectEpoch&&p.sceneRevision==s.sceneRevision&&
                p.kind==s.kind&&p.ownerSlot==s.ownerSlot&&p.mode==s.options.mode&&p.channel==s.options.channel&&
                p.axis==expectedAxis&&p.selectedCount==count&&p.boneIndex==(p.mode==MMS_UI_CURVE_VALUE?bone:UINT32_MAX)&&
                (p.flags&MMS_UI_CURVE_LINKED)==(p.mode==MMS_UI_CURVE_RATE?s.options.flags:0u),
                "the parameter service follows the selected mode, lane, concrete axis and link preference");
        return p;
    };
    const auto geometry=[&]{
        Snapshot snapshot(probe);
        MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
        Require(probe.geometryAcquire(&Entry(snapshot.value,geometryIds[1]).target,0,&g)==MMS_OK&&
                probe.geometryRelease(g.handle)==MMS_OK,"sample and release the interpolation geometry");
        return g;
    };
    const auto native=[&](const Settings& s){
        Require(SendDlgItemMessageW(main,panel::kInterpCurveCombo,CB_GETCURSEL,0,0)==s.options.channel&&
                (IsDlgButtonChecked(main,panel::kPhysicsFrameCheckbox)==BST_CHECKED)==bool(s.options.flags&MMS_UI_CURVE_LINKED),
                "native channel and shared automatic-interpolation option reflect the DLL choice");
    };
    native(original);
    const auto before=geometry();
    const Options rotation{MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_ROTATION,4,linked};
    invoke(original,rotation,DraftPlan::Off,MMS_E_NOT_READY);
    invoke(original,rotation,DraftPlan::FailAfterSubmit,MMS_E_CANCELLED);
    invoke(original,{MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_ROTATION,6,0},DraftPlan::Submit,MMS_E_ARGUMENT);
    invoke(original,{MMS_UI_CURVE_RATE,0,0,0},DraftPlan::Submit,MMS_E_ARGUMENT);
    invoke(original,{MMS_UI_CURVE_RATE,camera?7u:6u,automatic,0},DraftPlan::Submit,MMS_E_ARGUMENT);
    invoke(original,{MMS_UI_CURVE_VALUE,0,0,MMS_UI_CURVE_PREVIEW},DraftPlan::Submit,MMS_E_ARGUMENT);
    const auto intact=read();
    Require(!std::memcmp(&intact,&original,sizeof(original)),"failure, missing command and invalid options preserve all settings");
    native(original);
    unchanged();
    const auto active=apply(original,rotation);
    const auto value=parameters(active,4,1);
    apply(active,rotation);
    PumpOwn();
    native(active);
    const auto after=geometry();
    MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
    Require(SameTarget(after.target,before.target)&&after.geometryRevision==before.geometryRevision&&
            probe.curveRead(&after.target,after.geometryRevision,&view)==MMS_OK&&view.mode==rotation.mode&&
            view.channel==rotation.channel&&view.axis==rotation.axis&&view.curveRevision==value.curveRevision,
            "the new axis reaches the painted view without a geometry change");
    unchanged();

    // Temporary host-only setup. No message pump or geometry lease is
    // available to the DLL until the bitmap and control visibility return.
    {
        DetachedCurvePanel panel(app);
        panel.Hide();
        const auto mark=selected;
        selected=0;
        const auto rate=apply(read(),{MMS_UI_CURVE_RATE,MMS_UI_CURVE_CHANNEL_X,automatic,linked});
        MmsUiCurveParametersV1 empty{H<MmsUiCurveParametersV1>()};
        empty.channel=998;
        const auto saved=empty;
        Require(probe.curveParameters(&empty)==MMS_E_NOT_READY&&!std::memcmp(&empty,&saved,sizeof(saved)),
                "rate handles can be absent while the editor choices remain available");
        auto toggle=rate.options;
        toggle.flags^=MMS_UI_CURVE_LINKED;
        const auto altered=apply(rate,toggle);
        const auto back=apply(altered,rate.options);
        Require(rate.settingsRevision!=back.settingsRevision,"the old link revision cannot revive on a round trip");
        invoke(rate,rotation,DraftPlan::Submit,MMS_E_STALE);
        const auto all=camera?MMS_UI_CURVE_CHANNEL_CAMERA_ALL:MMS_UI_CURVE_CHANNEL_BONE_ALL;
        const auto last=camera?7u:8u;
        const auto multi=apply(back,{MMS_UI_CURVE_VALUE,all,last,linked});
        parameters(multi,last,0);
        const auto lane=camera?MMS_UI_CURVE_CHANNEL_CAMERA_DISTANCE:MMS_UI_CURVE_CHANNEL_BONE_SCALE;
        const auto implicit=apply(multi,{MMS_UI_CURVE_VALUE,MMS_UI_CURVE_CHANNEL_Y,automatic,linked});
        parameters(implicit,1,0);
        const auto component=apply(implicit,{MMS_UI_CURVE_VALUE,lane,6,linked});
        parameters(component,6,0);
        const auto priorQueries=panel.queries;
        constexpr unsigned samples=1024;
        const auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<samples;++i){
            Settings current{H<Settings>()};
            if(probe.curveSettings(&current)||std::memcmp(&current,&component,sizeof(current)))
                throw std::runtime_error("a detached settings sample changed without an editor action");
        }
        const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
        Require(!app.CurveDC()&&panel.queries==priorQueries&&!selected,
                "settings reads neither query the hidden controls nor select a key");
        selected=mark;
        const auto restored=apply(read(),original.options);
        Require(restored.settingsRevision!=original.settingsRevision&&restored.options.mode==MMS_UI_CURVE_RATE,
                "restore the initial Rate channel and native link choice with no plot");
        parameters(restored,automatic,1);
        std::printf("Curve DLL settings %s: %u detached reads, %.3f ns/call, read queries=0\n",
                    camera?"camera":"bone",samples,elapsed/samples);
    }
    PumpOwn();
    native(original);
    unchanged();
    std::printf("Curve DLL settings %s PASS: native echo, no layout change, empty selection, stale link, restored history\n",
                camera?"camera":"bone");
}
