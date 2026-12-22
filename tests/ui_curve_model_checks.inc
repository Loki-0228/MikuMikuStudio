// Included in the private desktop host after the curve probe helpers.
void CheckPluginBoneCurve(MMDApp& app,const wchar_t* modelPath){
    stage="curve-plugin-bone-setup";
    constexpr unsigned bone=1;
    constexpr int endFrame=12;
    constexpr float endX=3.25f;
    const HWND main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);
    Settle(app);
    const Probe probe;
    const auto command=[&](unsigned id){SendMessageW(main,WM_COMMAND,id,0);Settle(app);};
    const auto choose=[&](int id,int index){
        const auto combo=GetDlgItem(main,id);
        Require(combo&&SendMessageW(combo,CB_SETCURSEL,index,0)==index,"choose the native bone fixture entry");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(id,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
        Settle(app);
    };
    LoadModelFile(&app,modelPath,false);
    Settle(app);
    auto* raw=app.ModelSlot(0);
    Require(raw&&mdl::Mdl(raw)->boneCount>bone,"load the two-bone or larger PMX/PMD fixture");
    auto& model=*mdl::Mdl(raw);
    choose(panel::kMainComboModel,model.comboSelIndex);
    Require(probe.modelRows(model.comboSelIndex,model.comboSelIndex)==MMS_OK,
            "the public selector exposes active and remembered model rows as read-only properties");
    Require(!app.CameraMode()&&app.SelectedModel()==raw&&model.boneTable&&model.boneSelection&&
            model.bonePhysicsState&&model.boneKeys,"the fixture has an active model timeline");
    const auto history=plugins::NativeHistory(&app);
    Require(history&&!plugins::BoundNativePoseHistory(&app),"bone curve edits use the ordinary journal");
    if(model.physicsMode!=2)CheckPmdBaseMorph(app,probe,*history);
    {
        SelectionNotifications observer{app,probe};
        observer.Start();
        choose(panel::kMainComboModel,0);
        observer.Changed();
        Require(probe.modelRows(0,model.comboSelIndex)==MMS_OK,"camera mode remembers the model without selecting it");
        Require(ReadTimelineSelection(app,probe).modelSlot==UINT32_MAX,"selection switches to the camera timeline");
        choose(panel::kMainComboModel,model.comboSelIndex);
        observer.Changed();
        Require(probe.modelRows(model.comboSelIndex,model.comboSelIndex)==MMS_OK,"return to the remembered model row");
        std::puts("UI model selector DLL PASS");
        Require(ReadTimelineSelection(app,probe).modelSlot==0,"selection follows the original model on return");
        PanelPaint(&app);
        SelectionReeval(&app);
        observer.Silent();
        observer.Stop();
        std::puts("Timeline DLL mode notification PASS: model, camera, model, silent repaint");
    }

    // Supply a pose on the movable bone and register it through the editor.
    std::fill_n(model.boneSelection,model.boneCount,0);
    model.boneSelection[bone]=1;
    model.selectedBone=bone;
    app.CurrentFrame()=endFrame;
    model.boneTable[bone].trans[0]=endX;
    model.bonePhysicsState[bone]=1;
    command(500);
    const auto selectedKey=[&]() -> mdl::BoneKey& {
        const auto index=model.boneKeys[bone].next;
        Require(index>=model.boneCount&&index<mdl::BoneKeyCapacity(model)&&
                model.boneKeys[index].frame==endFrame&&!model.boneKeys[index].next&&
                model.boneKeys[index].position[0]==endX,"the registered translation keeps its frame and value");
        return model.boneKeys[index];
    };
    for(unsigned i=0;i<model.boneCount;++i)model.boneKeys[i].allocated=0;
    selectedKey().allocated=1;
    choose(panel::kInterpCurveCombo,0);
    SelectionReeval(&app);
    Settle(app);
    {
        auto& tail=selectedKey();
        CheckCurveSettings(app,probe,model.boneKeys[bone],tail,tail.allocated,bone);
    }
    CheckPluginModelMove(app,bone);
    Require(!probe.displayPanel(2),"mount the independent bone curve panel");
    Settle(app);
    {
        // Use the root and the next key of one bone. A linear mapping may
        // still carry two user-authored, non-default diagonal handles.
        stage="curve-parameter-scale";
        const auto priorLink=IsDlgButtonChecked(main,panel::kPhysicsFrameCheckbox);
        const auto setLink=[&](UINT enabled) {
            Require(CheckDlgButton(main,panel::kPhysicsFrameCheckbox,enabled)&&
                    IsDlgButtonChecked(main,panel::kPhysicsFrameCheckbox)==enabled,
                    "set the native adjacent-curve option");
        };
        setLink(BST_UNCHECKED);
        command(curve_host::kMainRateInterpolationCommand);
        choose(panel::kInterpCurveCombo,bone_scale::kInterpScaleChannel);
        const auto before=history->UndoCount();
        const auto initial=bone_scale::LinearCurve();
        const auto twoScales=[&]{
            std::array<uint8_t,8> bytes{};
            const auto a=bone_scale::KeyCurve(raw,int(bone));
            const auto b=bone_scale::KeyCurve(raw,int(model.boneKeys[bone].next));
            std::copy(a.begin(),a.end(),bytes.begin());
            std::copy(b.begin(),b.end(),bytes.begin()+4);
            return bytes;
        };
        const bone_scale::Curve custom{40,40,107,107}, mirrored{20,20,87,87};
        const auto check=[&](bone_scale::Curve a,bone_scale::Curve b,unsigned count) {
            const auto index=model.boneKeys[bone].next;
            Require(bone_scale::KeyCurve(raw,int(bone))==a&&bone_scale::KeyCurve(raw,int(index))==b&&
                    history->UndoCount()==before+count&&app.CurrentFrame()==endFrame&&!GetCapture(),
                    "preserve both exact scale handles and one shared undo per command");
        };
        const auto read=[&](unsigned count) {
            MmsUiCurveParametersV1 source{H<MmsUiCurveParametersV1>()};
            const auto rc=probe.curveParameters(&source);
            if(rc||source.selectedCount!=count)
                std::printf("Scale parameters status=%d count=%u expected=%u\n",rc,source.selectedCount,count);
            Require(rc==MMS_OK&&source.channel==bone_scale::kInterpScaleChannel&&
                    source.mode==MMS_UI_CURVE_RATE&&source.selectedCount==count&&source.kind==MMS_TIMELINE_BONE,
                    "read a uniform scale selection without a geometry lease");
            return source;
        };
        const auto apply=[&](const MmsUiCurveParametersV1& source,unsigned handle,double n,MmsResult expected) {
            const MmsUiGeometryPointV1 target{n,n};
            const auto rc=probe.parameterCommand(&source,handle,&target,DraftPlan::Submit);
            if(rc!=expected)std::printf("Scale parameter result %d expected %d\n",rc,expected);
            Require(rc==expected,"publish the scale command only for the original selection");
            Settle(app);
        };
        check(initial,initial,0);
        const auto unlinked=read(1);
        setLink(BST_CHECKED);
        setLink(BST_UNCHECKED);
        const auto toggled=read(1);
        Require(!(toggled.flags&MMS_UI_CURVE_LINKED)&&toggled.curveRevision!=unlinked.curveRevision,
                "toggling the link twice retires a pending rate edit");
        apply(unlinked,MMS_UI_CURVE_FIRST,40,MMS_E_STALE);
        check(initial,initial,0);
        {
            stage="curve-parameter-detached-scale";
            DetachedCurvePanel panel(app);
            panel.Hide();
            const auto tail=read(1);
            selectedKey().allocated=0;
            model.boneKeys[bone].allocated=1;
            const auto root=read(1);
            Require(root.curveRevision!=tail.curveRevision&&root.sceneRevision==tail.sceneRevision&&
                    !std::memcmp(root.controls,tail.controls,sizeof(root.controls)),
                    "an equal-count, equal-handle scale replacement is visible before the next paint");
            const MmsUiGeometryPointV1 point{40,40};
            MmsUiGeometryPointV1 effective{-19,39};
            Require(probe.parameterPreview(&tail,MMS_UI_CURVE_FIRST,&point,&effective)==MMS_E_STALE&&
                    effective.x==-19&&effective.y==39&&!panel.queries,
                    "a retired scale preview changes no output and needs no widget queries");
            Require(probe.parameterCommand(&tail,MMS_UI_CURVE_FIRST,&point,DraftPlan::Submit)==MMS_E_STALE,
                    "reject the stale scale command before writing to the replacement selection");
            check(initial,initial,0);
            model.boneKeys[bone].allocated=0;
            auto empty=root;
            const auto queries=panel.queries;
            Require(probe.curveParameters(&empty)==MMS_E_NOT_READY&&!std::memcmp(&empty,&root,sizeof(empty)),
                    "no Rate snapshot or output mutation after clearing the selection without a repaint");
            selectedKey().allocated=1;
            const auto restored=read(1);
            Require(restored.curveRevision!=root.curveRevision&&restored.curveRevision!=tail.curveRevision&&
                    !app.CurveDC()&&queries==panel.queries,"restore a fresh scale selection without the native panel");
            check(initial,initial,0);
            std::puts("Curve DLL detached scale PASS: selection replacement, stale rejection, empty and restored selection");
        }
        stage="curve-parameter-scale";
        const auto old=read(1);
        // The cached plot is unchanged. Swapping which key is marked must
        // still invalidate the command before either key can be modified.
        selectedKey().allocated=0;
        model.boneKeys[bone].allocated=1;
        apply(old,MMS_UI_CURVE_FIRST,40,MMS_E_STALE);
        check(initial,initial,0);
        selectedKey().allocated=1;
        SelectionReeval(&app);
        Settle(app);
        const auto source=read(2);
        Require(!(source.flags&MMS_UI_CURVE_LINKED),"separate selected scale keys");
        apply(source,MMS_UI_CURVE_FIRST,40,MMS_OK);
        check(custom,custom,1);
        const auto changed=read(2);
        Require(changed.controls[0].x==40&&changed.controls[0].y==40&&changed.controls[1].x==107,
                "non-default linear handles survive the semantic read");
        command(400);check(initial,initial,0);
        command(401);check(custom,custom,1);
        command(400);check(initial,initial,0);
        CheckPanelCurve(app,probe,read(2),MMS_UI_CURVE_FIRST,twoScales,command);
        check(initial,initial,0);
        selectedKey().allocated=0;
        SelectionReeval(&app);
        Settle(app);
        const auto separate=read(1);
        setLink(BST_CHECKED);
        apply(separate,MMS_UI_CURVE_SECOND,87,MMS_E_STALE);
        const auto linked=read(1);
        Require(linked.flags&MMS_UI_CURVE_LINKED,"read the updated link preference");
        apply(linked,MMS_UI_CURVE_SECOND,87,MMS_OK);
        check(mirrored,custom,1);
        command(400);check(initial,initial,0);
        command(401);check(mirrored,custom,1);
        command(400);check(initial,initial,0);
        CheckPanelCurve(app,probe,read(1),MMS_UI_CURVE_SECOND,twoScales,command);
        check(initial,initial,0);
        setLink(priorLink);
        model.boneKeys[bone].allocated=0;
        selectedKey().allocated=1;
        stage="curve-parameter-scale-domain";
        command(curve_host::kMainValueInterpolationCommand);
        MmsUiCurveParametersV1 scale{H<MmsUiCurveParametersV1>()};
        Require(probe.curveParameters(&scale)==MMS_OK&&scale.mode==MMS_UI_CURVE_VALUE&&scale.axis==6&&
                scale.channel==bone_scale::kInterpScaleChannel,"read the actual scale X interval");
        for(unsigned handle:{MMS_UI_CURVE_FIRST,MMS_UI_CURVE_SECOND}){
            const auto point=scale.controls[handle-1];
            for(double y:{-0.25,0.,1001.}){
                MmsUiGeometryPointV1 request{point.x,y}, effective{-19,39};
                const auto rc=probe.parameterPreview(&scale,handle,&request,&effective);
                if(rc!=MMS_E_ARGUMENT)
                    std::printf("Scale domain handle=%u y=%.6g preview=%d effective=%.8g\n",handle,y,rc,effective.y);
                Require(rc==MMS_E_ARGUMENT&&effective.x==-19&&effective.y==39&&
                        probe.parameterCommand(&scale,handle,&request,DraftPlan::Submit)==MMS_E_ARGUMENT,
                        "preview and command reject an invalid scale hull before the writer");
                check(initial,initial,0);
            }
            MmsUiGeometryPointV1 valid{point.x,1.25}, effective{};
            Require(probe.parameterPreview(&scale,handle,&valid,&effective)==MMS_OK&&
                    std::abs(effective.y-valid.y)<1e-9,"allow a valid scale overshoot beyond the displayed range");
        }
        std::puts("Curve DLL scale domain PASS: both handles, invalid hull, valid overshoot, unchanged history");
        command(curve_host::kMainRateInterpolationCommand);
        choose(panel::kInterpCurveCombo,0);
        SelectionReeval(&app);
        Settle(app);
        std::puts("Curve DLL parameter scale PASS: stale replacement, two marked keys, linked neighbor, exact diagonal, undo and redo");
    }
    const auto controls=[&]{
        std::array<uint8_t,16> bytes{};
        const auto& key=selectedKey();
        Require(key.allocated!=0,"the bone curve still targets the selected interval");
        std::memcpy(bytes.data(),key.interpolation,bytes.size());
        return bytes;
    };
    const auto same=[](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b){
        return std::abs(a.x-b.x)<1e-7&&std::abs(a.y-b.y)<1e-7;
    };
    for(const bool rate:{true,false}){
        stage=rate?"curve-plugin-bone-rate":"curve-plugin-bone-value";
        command(rate?curve_host::kMainRateInterpolationCommand:curve_host::kMainValueInterpolationCommand);
        MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
        {
            Snapshot snapshot(probe);
            const auto& entry=Entry(snapshot.value,geometryIds[1]);
            Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"lease the model interpolation geometry");
        }
        const PointerFixture f{main,probe,g};
        const auto view=[&]{
            MmsUiCurveViewV1 v{H<MmsUiCurveViewV1>()};
            const auto rc=probe.curveRead(&g.target,g.geometryRevision,&v);
            const auto required=MMS_UI_CURVE_CONTROLS|MMS_UI_CURVE_EDITABLE;
            if(rc||v.selectedCount!=1)
                std::printf("Bone curve read rc=%d selected=%d count=%u\n",rc,model.selectedBone,v.selectedCount);
            Require(rc==MMS_OK&&SameTarget(v.target,g.target)&&v.geometryRevision==g.geometryRevision&&
                    v.mode==(rate?MMS_UI_CURVE_RATE:MMS_UI_CURVE_VALUE)&&v.kind==MMS_TIMELINE_BONE&&
                    v.ownerSlot==0&&v.channel==0&&v.selectedCount==1&&(v.flags&required)==required&&
                    !(v.flags&MMS_UI_CURVE_PREVIEW)&&
                    (rate?(v.boneIndex==UINT32_MAX&&v.axis==UINT32_MAX):
                          (v.boneIndex==bone&&v.axis==0&&v.xMin==0&&v.xMax==endFrame)),
                    "DLL distinguishes a selected bone Rate lane from the concrete Value axis");
            return v;
        };
        const auto base=view();
        const auto before=controls();
        const auto authored=bone_curve::HasAuthoredTrack(raw,bone);
        const auto undo=history->UndoCount(),redo=history->RedoCount();
        const auto scene=app.SceneRevision();
        const auto dirty=app.state.sceneModified;
        const unsigned grip=rate?MMS_UI_CURVE_FIRST:MMS_UI_CURVE_SECOND;
        const auto original=base.controls[grip-1].value;
        const auto region=f.Add(f.Region(g));
        // Independent expectations for the probe's four-grid and quarter-unit
        // snaps. The incoming Value grip stays to the right of the first grip.
        const auto sample=[&](int x,int y){
            const POINT px{MulDiv(x,int(std::lround(g.widthDip*g.targetDpi/96.))-1,127),
                           MulDiv(y,int(std::lround(g.heightDip*g.targetDpi/96.))-1,127)};
            const auto quarter=[](double n){return std::round(n*4.)/4.;};
            const MmsUiGeometryPointV1 expected=rate?
                MmsUiGeometryPointV1{4.*std::round(x/4.),4.*std::round((127-y)/4.)}:
                MmsUiGeometryPointV1{quarter((x-8)*endFrame/111.),
                                     quarter(base.yMin+(116-y)*(base.yMax-base.yMin)/95.)};
            return std::make_pair(px,expected);
        };
        const auto motion=rate?sample(25,74):sample(97,59);
        const auto release=rate?sample(41,54):sample(77,49);
        const auto unchanged=[&]{
            Require(controls()==before&&app.SceneRevision()==scene&&app.state.sceneModified==dirty&&
                    app.CurrentFrame()==endFrame&&history->UndoCount()==undo&&history->RedoCount()==redo&&
                    bone_curve::HasAuthoredTrack(raw,bone)==authored&&same(view().controls[grip-1].value,original),
                    "preview and cancellation preserve bone handles, authoring, scene and history");
        };
        for(const bool cancel:{true,false}){
            Require(probe.curveRegion(region,grip)==MMS_OK&&probe.draftPlan(DraftPlan::Submit)==MMS_OK,
                    "arm the probe's bone curve draft");
            probe.Plan(region,true);
            const auto down=CurvePixel(f,view().controls[grip-1].localDip);
            f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
            const auto token=probe.draftId();
            Require(token&&GetCapture()==main&&probe.Trace(1).capture==MMS_OK&&plugins::UiPointerActive(&app)&&
                    app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"only the DLL owns the bone drag");
            f.Send(WM_MOUSEMOVE,motion.first.x,motion.first.y,MK_LBUTTON);
            MmsUiGeometryPointV1 effective{};
            Require(probe.draftRead(token,&effective)==MMS_OK&&same(effective,motion.second),
                    "the DLL reads its snapped bone preview");
            unchanged();
            if(cancel)SendMessageW(main,WM_KEYDOWN,VK_ESCAPE,0);
            f.Send(WM_LBUTTONUP,release.first.x,release.first.y);
            Settle(app);
            const auto trace=probe.Trace(3);
            MmsResult outcome=11;
            const auto rc=probe.draftResult(token,&outcome);
            if(rc||outcome!=(cancel?MMS_E_CANCELLED:MMS_OK))
                std::printf("Bone draft outcome rc=%d status=%d cancel=%d\n",rc,outcome,int(cancel));
            Require(!GetCapture()&&!plugins::UiPointerActive(&app)&&rc==MMS_OK&&
                    outcome==(cancel?MMS_E_CANCELLED:MMS_OK)&&
                    trace.events[2].kind==(cancel?MMS_UI_POINTER_CANCEL:MMS_UI_POINTER_UP),
                    "exactly one terminal bone event and outcome");
            if(cancel)unchanged();
        }
        const auto after=controls();
        Require(same(view().controls[grip-1].value,release.second)&&history->UndoCount()==undo+1&&
                !history->RedoCount()&&history->NextKind(false)==plugins::HistoryKind::ModelKeys,
                "the final snapped position commits one ordinary model history entry");
        if(rate){
            auto expected=before;
            expected[0]=uint8_t(release.second.x);
            expected[4]=uint8_t(release.second.y);
            Require(after==expected,"only the selected bone's outgoing X timing changed");
        }else{
            bone_curve::Tracks tracks;
            Require(bone_curve::HasAuthoredTrack(raw,bone)&&bone_curve::ReadDetached(raw,bone,tracks)&&
                    tracks[0].keys.size()==2,"read the committed bone author independently");
            const auto& end=tracks[0].keys.back();
            const double dt=end.inWeight*endFrame;
            Require(same({end.frame-dt,end.value-dt*end.inSlope},release.second),
                    "the authored bone interval retains the incoming fractional frame and value");
        }
        command(400);
        Require(controls()==before&&bone_curve::HasAuthoredTrack(raw,bone)==authored&&
                same(view().controls[grip-1].value,original)&&history->UndoCount()==undo&&history->RedoCount()==1,
                "one undo restores the original bone interval and authoring");
        command(401);
        Require(controls()==after&&same(view().controls[grip-1].value,release.second)&&
                history->UndoCount()==undo+1&&!history->RedoCount(),"one redo restores the DLL's bone edit");
        Require(probe.draftPlan(DraftPlan::Off)==MMS_OK&&probe.curveRegion(0,0)==MMS_OK&&
                probe.inputRemove(region)==MMS_OK,"release the bone pointer draft and region");
        const auto hasAuthor=bone_curve::HasAuthoredTrack(raw,bone);
        CheckCurveParameterCommand(app,probe,view,controls,command);
        Require(controls()==after&&bone_curve::HasAuthoredTrack(raw,bone)==hasAuthor&&
                probe.geometryRelease(g.handle)==MMS_OK,"restore the bone author and release the geometry");
        std::printf("Curve DLL bone %s PASS: preview, Escape, final (%.3f,%.3f), one undo/redo\n",
                    rate?"Rate":"Value",release.second.x,release.second.y);
    }
    command(curve_host::kMainRateInterpolationCommand);
    Require(!probe.displayPanel(0),"retire the bone curve panel before the shutdown test");
    Settle(app);
    // Leave a real, nonempty business preview alive for host shutdown. The
    // DLL checks both the cancel event and the draft result before unloading.
    {
        stage="curve-plugin-bone-shutdown";
        Snapshot snapshot(probe);
        MmsUiGeometrySnapshotV1 geometry{H<MmsUiGeometrySnapshotV1>()};
        const auto& entry=Entry(snapshot.value,geometryIds[1]);
        Require(probe.geometryAcquire(&entry.target,0,&geometry)==MMS_OK,"lease the shutdown curve");
        const PointerFixture f{main,probe,geometry};
        const auto region=f.Add(f.Region(geometry));
        MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
        Require(probe.curveRead(&geometry.target,geometry.geometryRevision,&view)==MMS_OK&&
                probe.curveRegion(region,MMS_UI_CURVE_FIRST)==MMS_OK&&
                probe.draftPlan(DraftPlan::Submit)==MMS_OK,"arm a live curve draft before unloading");
        const auto down=CurvePixel(f,view.controls[0].localDip);
        Require(probe.geometryRelease(geometry.handle)==MMS_OK,"lease lifetime is independent of the draft");
        probe.Plan(region,true,false,false,0,true);
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        f.Send(WM_MOUSEMOVE,26,54,MK_LBUTTON);
        MmsUiGeometryPointV1 effective{};
        Require(probe.Trace(2).capture==MMS_OK&&GetCapture()==main&&
                probe.draftRead(probe.draftId(),&effective)==MMS_OK&&
                (effective.x!=view.controls[0].value.x||effective.y!=view.controls[0].value.y),
                "a changed curve draft survives until the host shuts down");
    }
    std::puts("Curve DLL Bone PASS: Rate and Value preview, cancellation, final position, undo and redo");
}
