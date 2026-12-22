// Drive controlled native timeline viewport scrolling through the ordinary probe DLL.
// Scroll commands change only viewport offsets and never mutate history or trigger eval.
namespace {
MmsUiTimelineViewV1 ReadTimelinePart(const Probe& probe,const char* id){
    Snapshot catalog(probe);
    const auto& entry=Entry(catalog.value,id);
    MmsUiGeometrySnapshotV1 geometry{H<MmsUiGeometrySnapshotV1>()};
    MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
    Require(probe.geometryAcquire(&entry.target,0,&geometry)==MMS_OK,"acquire timeline part geometry");
    const auto rc=probe.timelineRead(&geometry.target,geometry.geometryRevision,&view);
    Require(probe.geometryRelease(geometry.handle)==MMS_OK,"release timeline part geometry");
    Require(rc==MMS_OK,"read live timeline part view");
    return view;
}
void RunTimelineScroll(MMDApp& app,const Probe& probe,const MmsUiTimelineViewV1& expected,
                       const MmsUiTimelineScrollV1& request,MmsResult wanted=MMS_OK,
                       DraftPlan plan=DraftPlan::Submit){
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"scroll commands check the normal shared history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto calls=probe.State().invokes;
    const auto prior=app.MessageSeen();
    app.MessageSeen()=0;
    const auto rc=probe.timelineScroll(&expected,&request,plan);
    const auto evaluation=app.MessageSeen();
    app.MessageSeen()=prior;
    if(rc!=wanted||evaluation)
        std::printf("Scroll part=%u mask=%u rc=%d expected=%d eval=%u\n",
                    expected.part,request.mask,rc,wanted,unsigned(evaluation));
    Require(rc==wanted&&!evaluation&&probe.State().invokes==calls+unsigned(plan!=DraftPlan::Off),
            "timeline scroll commands execute only in authorized direct commands without scene evaluation");
    Require(history->UndoCount()==undo&&history->RedoCount()==redo&&scene==app.SceneRevision()&&
            generation==app.SceneGeneration()&&dirty==app.state.sceneModified&&frame==app.CurrentFrame()&&
            !GetCapture(),"scrolling preserves history, playhead, project and capture");
}
}

void CheckTimelineScrollAccess(MMDApp& app,const Probe& probe,CurveAccess access){
    Require(probe.timelineScrollWorker()==MMS_OK,"worker thread cannot stage timeline scroll changes");
    Require(probe.timelineSeekWorker()==MMS_OK,"worker thread cannot stage timeline seek changes");
    if(access!=CurveAccess::Full){
        MmsUiTimelineViewV1 denied{H<MmsUiTimelineViewV1>()};
        denied.target.h=H<MmsUiTargetRefV1>();
        denied.target.element=1;
        denied.target.instanceGeneration=1;
        denied.target.projectEpoch=1;
        denied.geometryRevision=1;
        denied.scrollRevision=1;
        denied.rowsRevision=1;
        denied.part=MMS_UI_TIMELINE_GRID;
        denied.modelSlot=UINT32_MAX;
        const MmsUiTimelineScrollV1 req{H<MmsUiTimelineScrollV1>(),MMS_UI_TIMELINE_SCROLL_FRAME,0,5,0};
        Require(probe.timelineScroll(&denied,&req,DraftPlan::Off)==MMS_E_UNSUPPORTED,
                "unauthorized scroll clients fail permission check before command state");
        const auto calls=probe.State().invokes;
        Require(probe.timelineScroll(&denied,&req,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+1,"timeline scroll requires ui.timeline.scroll and ui.command");
        Require(probe.timelineSeek(&denied,5,0,DraftPlan::Off)==MMS_E_UNSUPPORTED,
                "unauthorized seek clients fail permission check before command state");
        Require(probe.timelineSeek(&denied,5,0,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+2,"timeline seek requires ui.timeline.seek and ui.command");
        Require(probe.timelineSetEditMode(&denied,MMS_EDIT_MODE_NONE,DraftPlan::Off)==MMS_E_UNSUPPORTED&&
                probe.timelineSelectModel(&denied,nullptr,DraftPlan::Off)==MMS_E_UNSUPPORTED,
                "unauthorized mode clients fail permission check before command state");
        Require(probe.timelineSetEditMode(&denied,MMS_EDIT_MODE_NONE,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.timelineSelectModel(&denied,nullptr,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+4,"timeline mode requires ui.timeline.mode and ui.command");
        std::puts("Timeline DLL scroll access PASS");
        return;
    }
    const auto grid=ReadTimelinePart(probe,geometryIds[0]);
    const MmsUiTimelineScrollV1 req{H<MmsUiTimelineScrollV1>(),MMS_UI_TIMELINE_SCROLL_FRAME,0,grid.firstFrame+5,0};
    Require(probe.timelineScroll(&grid,&req,DraftPlan::Off)==MMS_E_NOT_READY,
            "authorized timeline scroll still enforces the direct command gate");
    const MmsUiTimelineScrollV1 zeroMask{H<MmsUiTimelineScrollV1>(),0,0,0,0};
    const MmsUiTimelineScrollV1 badMask{H<MmsUiTimelineScrollV1>(),4,0,0,0};
    const MmsUiTimelineScrollV1 badReserved{H<MmsUiTimelineScrollV1>(),MMS_UI_TIMELINE_SCROLL_FRAME,1,0,0};
    RunTimelineScroll(app,probe,grid,zeroMask,MMS_E_ARGUMENT);
    RunTimelineScroll(app,probe,grid,badMask,MMS_E_ARGUMENT);
    RunTimelineScroll(app,probe,grid,badReserved,MMS_E_ARGUMENT);
    const auto after=ReadTimelinePart(probe,geometryIds[0]);
    Require(after.scrollRevision==grid.scrollRevision&&after.rowsRevision==grid.rowsRevision&&
            after.firstFrame==grid.firstFrame&&after.listScroll==grid.listScroll,
            "rejected scroll commands leave timeline view revisions untouched");
    std::puts("Timeline DLL scroll access PASS");
}

void CheckTimelineScrollCommands(MMDApp& app){
    stage="timeline-scroll-commands";
    const Probe probe;
    const auto grid0=ReadTimelinePart(probe,geometryIds[0]);
    const auto ruler0=ReadTimelinePart(probe,"mms.catalog.main.hotspot.timeline.ruler");
    const auto tracks0=ReadTimelinePart(probe,"mms.catalog.main.hotspot.timeline.tracks");
    Require(grid0.part==MMS_UI_TIMELINE_GRID&&ruler0.part==MMS_UI_TIMELINE_RULER&&
            tracks0.part==MMS_UI_TIMELINE_TRACKS,"resolve distinct timeline parts");
    const int32_t origFrame=grid0.firstFrame;
    const int32_t origRow=grid0.listScroll;
    const uint64_t origScrollRev=grid0.scrollRevision;
    const uint64_t origRowsRev=grid0.rowsRevision;
    const int32_t maxRow=app.CameraMode()
        ?(std::max)(0,app.DisplayObjectListMatchCount()-2)
        :(std::max)(0,mdl::Mdl(app.SelectedModel())->boneListRows-2);
    const int32_t page=(std::max)(1,int32_t(app.state.timelineScrollNPage));
    const int32_t maxFrame=int32_t(int64_t(frame_limits::maximum)-page);

    const auto makeReq=[](uint32_t mask,int32_t f,int32_t r){
        return MmsUiTimelineScrollV1{H<MmsUiTimelineScrollV1>(),mask,0,f,r};
    };
    // Part axis enforcement.
    RunTimelineScroll(app,probe,ruler0,makeReq(MMS_UI_TIMELINE_SCROLL_ROW,0,1),MMS_E_UNSUPPORTED);
    RunTimelineScroll(app,probe,tracks0,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,5,0),MMS_E_UNSUPPORTED);
    // Idempotent no-op preserves revisions.
    RunTimelineScroll(app,probe,grid0,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME|MMS_UI_TIMELINE_SCROLL_ROW,origFrame,origRow));
    const auto noop=ReadTimelinePart(probe,geometryIds[0]);
    Require(noop.scrollRevision==origScrollRev&&noop.rowsRevision==origRowsRev&&
            noop.firstFrame==origFrame&&noop.listScroll==origRow,
            "idempotent timeline scroll preserves both revisions");
    // Rollback on command failure restores frame and scrollRevision without phantom bumps.
    RunTimelineScroll(app,probe,grid0,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME|MMS_UI_TIMELINE_SCROLL_ROW,origFrame+17,maxRow>0?1:0),
                      MMS_E_CANCELLED,DraftPlan::FailAfterSubmit);
    const auto rolled=ReadTimelinePart(probe,geometryIds[0]);
    Require(rolled.scrollRevision==origScrollRev&&rolled.rowsRevision==origRowsRev&&
            rolled.firstFrame==origFrame&&rolled.listScroll==origRow,
            "cancelled timeline scroll leaves viewport offsets and revisions untouched");
    // Ruler horizontal scroll (negative frame) + stale view retirement.
    const int32_t targetNeg=origFrame==-12?-13:-12;
    RunTimelineScroll(app,probe,ruler0,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,targetNeg,0));
    const auto gNeg=ReadTimelinePart(probe,geometryIds[0]);
    if(gNeg.firstFrame!=targetNeg||gNeg.scrollRevision==origScrollRev||gNeg.rowsRevision!=origRowsRev)
        std::printf("Scroll neg mismatch: orig=%d target=%d got=%d sRev=%llu->%llu rRev=%llu->%llu\n",
                    origFrame,targetNeg,gNeg.firstFrame,
                    static_cast<unsigned long long>(origScrollRev),static_cast<unsigned long long>(gNeg.scrollRevision),
                    static_cast<unsigned long long>(origRowsRev),static_cast<unsigned long long>(gNeg.rowsRevision));
    Require(gNeg.firstFrame==targetNeg&&gNeg.scrollRevision!=origScrollRev&&gNeg.rowsRevision==origRowsRev,
            "ruler horizontal scroll updates firstFrame and scrollRevision only");
    RunTimelineScroll(app,probe,grid0,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,0,0),MMS_E_STALE);
    // Horizontal clamping at extremes.
    RunTimelineScroll(app,probe,gNeg,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,(std::numeric_limits<int32_t>::max)(),0));
    const auto gMax=ReadTimelinePart(probe,geometryIds[0]);
    Require(gMax.firstFrame==maxFrame,"horizontal scroll clamps to frame_limits::maximum - page");
    RunTimelineScroll(app,probe,gMax,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,(std::numeric_limits<int32_t>::min)(),0));
    const auto gMin=ReadTimelinePart(probe,geometryIds[0]);
    Require(gMin.firstFrame==frame_limits::minimum,"horizontal scroll clamps to frame_limits::minimum");
    // Tracks vertical scroll & clamping.
    const auto tracks1=ReadTimelinePart(probe,"mms.catalog.main.hotspot.timeline.tracks");
    RunTimelineScroll(app,probe,tracks1,makeReq(MMS_UI_TIMELINE_SCROLL_ROW,0,999999));
    const auto gRowMax=ReadTimelinePart(probe,geometryIds[0]);
    Require(gRowMax.listScroll==maxRow,"vertical scroll clamps to native upper bound");
    if(maxRow>0){
        Require(gRowMax.rowsRevision!=origRowsRev,"changing listScroll advances rowsRevision");
        RunTimelineScroll(app,probe,tracks1,makeReq(MMS_UI_TIMELINE_SCROLL_ROW,0,0),MMS_E_STALE);
    }
    const auto tracks2=ReadTimelinePart(probe,"mms.catalog.main.hotspot.timeline.tracks");
    RunTimelineScroll(app,probe,tracks2,makeReq(MMS_UI_TIMELINE_SCROLL_ROW,0,-5));
    const auto gRowMin=ReadTimelinePart(probe,geometryIds[0]);
    Require(gRowMin.listScroll==0,"vertical scroll clamps negative rows to zero");
    // Atomic two-axis scroll on grid.
    const int32_t midRow=maxRow>0?1:0;
    RunTimelineScroll(app,probe,gRowMin,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME|MMS_UI_TIMELINE_SCROLL_ROW,origFrame+23,midRow));
    const auto gBoth=ReadTimelinePart(probe,geometryIds[0]);
    Require(gBoth.firstFrame==origFrame+23&&gBoth.listScroll==midRow,
            "grid scroll updates both frame and row atomically");
    // Restore original position.
    RunTimelineScroll(app,probe,gBoth,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME|MMS_UI_TIMELINE_SCROLL_ROW,origFrame,origRow));
    const auto restored=ReadTimelinePart(probe,geometryIds[0]);
    Require(restored.firstFrame==origFrame&&restored.listScroll==origRow,
            "timeline scroll restores original viewport offsets");
    std::printf("Timeline DLL timeline scroll PASS: mode=%s maxRow=%d\n",app.CameraMode()?"camera":"model",maxRow);

    // Controlled playhead seek & MmsTimelineViewV1::currentFrame / editMode readback.
    stage="timeline-seek-commands";
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"seek commands check shared history");
    const int32_t savedPlayhead=app.CurrentFrame();
    const auto seekBase=ReadTimelinePart(probe,geometryIds[0]);
    const auto checkMeta=[&](int32_t expectedFrame){
        MmsTimelineViewV1 meta{H<MmsTimelineViewV1>()};
        Require(probe.timelineSparse(&meta,nullptr,0)==MMS_OK&&
                meta.currentFrame==expectedFrame&&
                meta.editMode==static_cast<int32_t>(app.EditMode()),
                "mms.timeline exposes exact currentFrame and editMode");
    };
    const auto runSeek=[&](const MmsUiTimelineViewV1& v,int32_t frame,uint32_t flags,
                           MmsResult wanted=MMS_OK,DraftPlan plan=DraftPlan::Submit,bool expectNoEval=false){
        const auto undo=history->UndoCount(),redo=history->RedoCount();
        const auto scene=app.SceneRevision(),gen=app.SceneGeneration();
        const auto dirty=app.state.sceneModified;
        const auto calls=probe.State().invokes;
        const auto prior=app.MessageSeen();
        app.MessageSeen()=0;
        const auto rc=probe.timelineSeek(&v,frame,flags,plan);
        const auto ev=app.MessageSeen();
        app.MessageSeen()=prior;
        if(rc!=wanted||(expectNoEval&&ev))
            std::printf("Seek frame=%d flags=%u rc=%d expected=%d eval=%u\n",frame,flags,rc,wanted,unsigned(ev));
        Require(rc==wanted&&(!expectNoEval||!ev)&&probe.State().invokes==calls+unsigned(plan!=DraftPlan::Off),
                "timeline seek enforces authorization and expected evaluation");
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&
                scene==app.SceneRevision()&&gen==app.SceneGeneration()&&
                dirty==app.state.sceneModified&&!GetCapture(),
                "timeline seek preserves history, scene revision, dirty flag and capture");
    };
    checkMeta(savedPlayhead);
    runSeek(seekBase,savedPlayhead,0,MMS_E_NOT_READY,DraftPlan::Off,true);
    runSeek(seekBase,savedPlayhead,2u,MMS_E_ARGUMENT,DraftPlan::Submit,true);
    // Active playback guard.
    app.AutomaticFrameAdvanceEnabled()=1;
    runSeek(seekBase,savedPlayhead+1,0,MMS_E_BUSY,DraftPlan::Submit,true);
    app.AutomaticFrameAdvanceEnabled()=0;
    // Idempotent no-op.
    runSeek(seekBase,savedPlayhead,0,MMS_OK,DraftPlan::Submit,true);
    Require(ReadTimelinePart(probe,geometryIds[0]).scrollRevision==seekBase.scrollRevision,
            "idempotent seek preserves scrollRevision");
    // Cancel rollback.
    runSeek(seekBase,savedPlayhead+19,0,MMS_E_CANCELLED,DraftPlan::FailAfterSubmit,true);
    Require(app.CurrentFrame()==savedPlayhead,"cancelled seek leaves playhead unchanged");
    checkMeta(savedPlayhead);
    // Negative seek without SEEK_REVEAL preserves firstFrame and scrollRevision.
    const int32_t negPlay=savedPlayhead==-7?-8:-7;
    runSeek(seekBase,negPlay,0,MMS_OK,DraftPlan::Submit,false);
    const auto afterNeg=ReadTimelinePart(probe,geometryIds[0]);
    Require(app.CurrentFrame()==negPlay&&afterNeg.firstFrame==seekBase.firstFrame&&
            afterNeg.scrollRevision==seekBase.scrollRevision,
            "seek without SEEK_REVEAL preserves viewport firstFrame and scrollRevision");
    char editBuf[32]{};
    GetWindowTextA(GetDlgItem(app.MainWindow(),panel::kCurrentFrameEdit),editBuf,sizeof(editBuf));
    Require(std::atoi(editBuf)==negPlay,"seek updates native current frame edit box");
    checkMeta(negPlay);
    // Seek with SEEK_REVEAL to a distant frame reveals it.
    runSeek(afterNeg,savedPlayhead+120,MMS_UI_TIMELINE_SEEK_REVEAL,MMS_OK,DraftPlan::Submit,false);
    const auto afterReveal=ReadTimelinePart(probe,geometryIds[0]);
    Require(app.CurrentFrame()==savedPlayhead+120,"seek with SEEK_REVEAL updates playhead");
    checkMeta(savedPlayhead+120);
    // Restore original playhead and viewport scroll.
    runSeek(afterReveal,savedPlayhead,0,MMS_OK,DraftPlan::Submit,false);
    const auto afterRestore=ReadTimelinePart(probe,geometryIds[0]);
    if(afterRestore.firstFrame!=seekBase.firstFrame)
        RunTimelineScroll(app,probe,afterRestore,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,seekBase.firstFrame,0));
    Require(app.CurrentFrame()==savedPlayhead&&ReadTimelinePart(probe,geometryIds[0]).firstFrame==seekBase.firstFrame,
            "timeline seek test restores playhead and viewport");
    checkMeta(savedPlayhead);
    std::printf("Timeline DLL timeline seek PASS: mode=%s\n",app.CameraMode()?"camera":"model");

    {
        stage="timeline-editor-mode";
        const auto modeView=ReadTimelinePart(probe,geometryIds[0]);
        const auto origMode=app.EditMode();
        const auto undo0=history->UndoCount(),redo0=history->RedoCount();
        Require(probe.timelineSetEditMode(&modeView,static_cast<int32_t>(origMode),DraftPlan::Off)==MMS_E_NOT_READY,
                "setEditMode requires direct command");
        Require(probe.timelineSetEditMode(&modeView,MMS_EDIT_MODE_TOOL_DRAG,DraftPlan::Submit)==MMS_E_ARGUMENT&&
                probe.timelineSetEditMode(&modeView,99,DraftPlan::Submit)==MMS_E_ARGUMENT,
                "setEditMode rejects transient/unknown modes");
        Require(probe.timelineSetEditMode(&modeView,MMS_EDIT_MODE_BOX_SELECT,DraftPlan::Submit)==MMS_E_UNSUPPORTED,
                "setEditMode rejects BOX_SELECT in modern profile");
        app.AutomaticFrameAdvanceEnabled()=1;
        Require(probe.timelineSetEditMode(&modeView,MMS_EDIT_MODE_NONE,DraftPlan::Submit)==MMS_E_BUSY&&
                probe.timelineSelectModel(&modeView,nullptr,DraftPlan::Submit)==MMS_E_BUSY,
                "mode switches reject active playback");
        app.AutomaticFrameAdvanceEnabled()=0;
        const MmsObjectRef missingRef{{0xdeadbeefULL,0xcafebabeULL},1};
        Require(probe.timelineSelectModel(&modeView,&missingRef,DraftPlan::Submit)==MMS_E_NOT_FOUND,
                "selectActiveModel rejects unknown model ref");
        if(app.CameraMode()){
            Require(probe.timelineSetEditMode(&modeView,MMS_EDIT_MODE_ROTATE,DraftPlan::Submit)==MMS_E_CONFLICT&&
                    probe.timelineSetEditMode(&modeView,MMS_EDIT_MODE_NONE,DraftPlan::Submit)==MMS_OK,
                    "camera mode allows only NONE editMode");
            const MmsObjectRef zeroRef{};
            Require(probe.timelineSelectModel(&modeView,nullptr,DraftPlan::Submit)==MMS_OK&&
                    probe.timelineSelectModel(&modeView,&zeroRef,DraftPlan::Submit)==MMS_OK&&
                    app.CameraMode()!=0,"selectActiveModel(camera) is idempotent in camera mode");
        }else{
            const uint8_t origSlot=app.SelectedModelSlot();
            MmsObjectRef activeRef{};
            Require(plugins::FindSceneObjectIdentity(app.ModelSlot(origSlot),activeRef),"read active model ref");
            for(int32_t m:{MMS_EDIT_MODE_SELECT,MMS_EDIT_MODE_MOVE,MMS_EDIT_MODE_ROTATE,MMS_EDIT_MODE_SCALE,MMS_EDIT_MODE_NONE}){
                const auto cur=ReadTimelinePart(probe,geometryIds[0]);
                Require(probe.timelineSetEditMode(&cur,m,DraftPlan::Submit)==MMS_OK&&
                        static_cast<int32_t>(app.EditMode())==m,"setEditMode applies valid model mode");
                checkMeta(savedPlayhead);
            }
            const auto beforeCancel=ReadTimelinePart(probe,geometryIds[0]);
            Require(probe.timelineSetEditMode(&beforeCancel,MMS_EDIT_MODE_ROTATE,DraftPlan::FailAfterSubmit)==MMS_E_CANCELLED&&
                    app.EditMode()==ViewportEditMode::None,"cancelled setEditMode rolls back");
            // Stale generation check.
            MmsObjectRef staleRef=activeRef;
            staleRef.generation+=1;
            Require(probe.timelineSelectModel(&beforeCancel,&staleRef,DraftPlan::Submit)==MMS_E_STALE,
                    "selectActiveModel rejects stale generation");
            // Idempotent re-select preserves current editMode.
            Require(probe.timelineSelectModel(&beforeCancel,&activeRef,DraftPlan::Submit)==MMS_OK&&
                    !app.CameraMode()&&app.SelectedModelSlot()==origSlot&&app.EditMode()==ViewportEditMode::None,
                    "idempotent selectActiveModel preserves editMode");
            // Switch model -> camera -> model (save curve settings since mode switch resets interp channel).
            MmsUiCurveSettingsV1 origCurve{H<MmsUiCurveSettingsV1>()};
            const bool hadCurve=probe.curveSettings(&origCurve)==MMS_OK;
            Require(probe.timelineSelectModel(&beforeCancel,nullptr,DraftPlan::Submit)==MMS_OK&&
                    app.CameraMode()!=0&&app.EditMode()==ViewportEditMode::None,
                    "selectActiveModel(nullptr) switches to camera mode");
            const auto inCam=ReadTimelinePart(probe,geometryIds[0]);
            Require(inCam.modelSlot==UINT32_MAX&&
                    probe.timelineSelectModel(&inCam,&activeRef,DraftPlan::Submit)==MMS_OK&&
                    !app.CameraMode()&&app.SelectedModelSlot()==origSlot&&app.EditMode()==ViewportEditMode::Bone,
                    "selectActiveModel(activeRef) restores model mode and resets editMode to SELECT");
            const auto backInModel=ReadTimelinePart(probe,geometryIds[0]);
            Require(probe.timelineSetEditMode(&backInModel,static_cast<int32_t>(origMode),DraftPlan::Submit)==MMS_OK&&
                    app.EditMode()==origMode,"restore original editMode");
            if(hadCurve){
                MmsUiCurveSettingsV1 curCurve{H<MmsUiCurveSettingsV1>()};
                if(probe.curveSettings(&curCurve)==MMS_OK&&
                   std::memcmp(&curCurve.options,&origCurve.options,sizeof(curCurve.options))!=0)
                    Require(probe.settingsCommand(&curCurve,&origCurve.options,DraftPlan::Submit)==MMS_OK,
                            "restore curve settings after model->camera->model switch");
            }
        }
        Require(history->UndoCount()==undo0&&history->RedoCount()==redo0,"mode switches never record undo");
        std::printf("Timeline DLL editor mode PASS: mode=%s\n",app.CameraMode()?"camera":"model");
    }

    if(app.CameraMode()){
        stage="timeline-workspace-grid";
        Snapshot wsCat(probe);
        const auto& gridEntry=Entry(wsCat.value,geometryIds[0]);
        const auto& rulerEntry=Entry(wsCat.value,"mms.catalog.main.hotspot.timeline.ruler");
        const auto& tracksEntry=Entry(wsCat.value,"mms.catalog.main.hotspot.timeline.tracks");
        MmsUiGeometrySnapshotV1 gg{H<MmsUiGeometrySnapshotV1>()},rg{H<MmsUiGeometrySnapshotV1>()},tg{H<MmsUiGeometrySnapshotV1>()};
        Require(probe.geometryAcquire(&gridEntry.target,0,&gg)==MMS_OK&&
                probe.geometryAcquire(&rulerEntry.target,0,&rg)==MMS_OK&&
                probe.geometryAcquire(&tracksEntry.target,0,&tg)==MMS_OK,"acquire timeline trio geometry");
        MmsUiCanvasStateV1 st{H<MmsUiCanvasStateV1>()},rst{H<MmsUiCanvasStateV1>()},tst{H<MmsUiCanvasStateV1>()};
        Require(probe.canvasQuery(&gg.target,gg.geometryRevision,&st)==MMS_OK&&
                probe.canvasQuery(&rg.target,rg.geometryRevision,&rst)==MMS_OK&&
                probe.canvasQuery(&tg.target,tg.geometryRevision,&tst)==MMS_OK,"query timeline trio canvases");
        MmsUiPaintCommandV1 bg{MMS_UI_PAINT_FILL_RECT,0xff224466u,0,0,gg.widthDip,gg.heightDip};
        MmsUiPaintListV1 list{H<MmsUiPaintListV1>(),gg.target,gg.geometryRevision,&bg,1,0};
        MmsUiPaintCommandV1 rbg{MMS_UI_PAINT_FILL_RECT,0xff225577u,0,0,rg.widthDip,rg.heightDip};
        MmsUiPaintListV1 rlist{H<MmsUiPaintListV1>(),rg.target,rg.geometryRevision,&rbg,1,0};
        MmsUiPaintCommandV1 tbg{MMS_UI_PAINT_FILL_RECT,0xff226688u,0,0,tg.widthDip,tg.heightDip};
        MmsUiPaintListV1 tlist{H<MmsUiPaintListV1>(),tg.target,tg.geometryRevision,&tbg,1,0};
        MmsHandle ch=0,rh=0,th=0;
        if(st.status==MMS_UI_CANVAS_DISABLED){
            Require(rst.status==MMS_UI_CANVAS_DISABLED&&tst.status==MMS_UI_CANVAS_DISABLED&&
                    probe.canvasMount(&list,st.contentRevision,&ch)==MMS_E_UNSUPPORTED&&!ch&&
                    probe.canvasMount(&rlist,rst.contentRevision,&rh)==MMS_E_UNSUPPORTED&&!rh&&
                    probe.canvasMount(&tlist,tst.contentRevision,&th)==MMS_E_UNSUPPORTED&&!th,
                    "disabled workspace rejects all timeline trio mounts");
            std::puts("Timeline DLL workspace grid PASS: disabled");
        }else{
            Require(st.status==MMS_UI_CANVAS_AVAILABLE&&st.contentRevision!=0&&
                    rst.status==MMS_UI_CANVAS_AVAILABLE&&rst.contentRevision==st.contentRevision&&
                    tst.status==MMS_UI_CANVAS_AVAILABLE&&tst.contentRevision==st.contentRevision,
                    "timeline trio initially available");
            Require(probe.canvasMount(&list,st.contentRevision+1,&ch)==MMS_E_STALE&&!ch,
                    "stale contentRevision rejected on grid mount");
            Require(probe.canvasMount(&list,st.contentRevision,&ch)==MMS_OK&&ch!=0&&
                    probe.canvasMount(&rlist,rst.contentRevision,&rh)==MMS_OK&&rh!=0&&
                    probe.canvasMount(&tlist,tst.contentRevision,&th)==MMS_OK&&th!=0,
                    "mount all three timeline canvases simultaneously");
            MmsUiCanvasStateV1 og{H<MmsUiCanvasStateV1>()},or_{H<MmsUiCanvasStateV1>()},ot{H<MmsUiCanvasStateV1>()};
            Require(probe.canvasQuery(&gg.target,gg.geometryRevision,&og)==MMS_OK&&og.status==MMS_UI_CANVAS_OWNED&&og.region==ch&&
                    probe.canvasQuery(&rg.target,rg.geometryRevision,&or_)==MMS_OK&&or_.status==MMS_UI_CANVAS_OWNED&&or_.region==rh&&
                    probe.canvasQuery(&tg.target,tg.geometryRevision,&ot)==MMS_OK&&ot.status==MMS_UI_CANVAS_OWNED&&ot.region==th,
                    "all three timeline canvases report OWNED");
            if(GetModuleHandleW(L"ui_canvas_reader.dll")){
                const Probe reader(L"ui_canvas_reader.dll");
                MmsUiCanvasMapV1 gmap{H<MmsUiCanvasMapV1>()},rmap{H<MmsUiCanvasMapV1>()},tmap{H<MmsUiCanvasMapV1>()};
                Require(reader.canvasReadMap(&gg.target,gg.geometryRevision,st.contentRevision,&gmap)==MMS_OK&&gmap.partCount==0&&
                        reader.canvasReadMap(&rg.target,rg.geometryRevision,rst.contentRevision,&rmap)==MMS_OK&&rmap.partCount==0&&
                        reader.canvasReadMap(&tg.target,tg.geometryRevision,tst.contentRevision,&tmap)==MMS_OK&&tmap.partCount==0,
                        "timeline trio canvas maps start with zero parts");
                // Publish semantic parts on grid, ruler, and tracks; verify wrong-slot rejection and reader locate/hit.
                const MmsUiCanvasPartV1 gp{MMS_UI_TIMELINE_PART_GRID_PLAYHEAD,0,{4,4},0,0,8,8};
                const MmsUiCanvasPartV1 rp{MMS_UI_TIMELINE_PART_PLAYHEAD,0,{4,4},0,0,8,8};
                const MmsUiCanvasPartV1 tp{MMS_UI_TIMELINE_PART_ACTIVE_TRACK,0,{4,4},0,0,8,8};
                Require(probe.canvasPresentParts(ch,&list,st.contentRevision,&rp,1)==MMS_E_ARGUMENT&&
                        probe.canvasPresentParts(rh,&rlist,rst.contentRevision,&tp,1)==MMS_E_ARGUMENT&&
                        probe.canvasPresentParts(th,&tlist,tst.contentRevision,&gp,1)==MMS_E_ARGUMENT,
                        "timeline trio rejects cross-slot semantic part IDs");
                Require(probe.canvasPresentParts(ch,&list,st.contentRevision,&gp,1)==MMS_OK&&
                        probe.canvasPresentParts(rh,&rlist,rst.contentRevision,&rp,1)==MMS_OK&&
                        probe.canvasPresentParts(th,&tlist,tst.contentRevision,&tp,1)==MMS_OK,
                        "timeline trio publishes semantic parts");
                MmsUiCanvasPartV1 found{};
                const MmsUiGeometryPointV1 pt{4,4};
                Require(reader.canvasReadMap(&gg.target,gg.geometryRevision,st.contentRevision,&gmap)==MMS_OK&&gmap.partCount==1&&
                        reader.canvasLocate(&gmap,MMS_UI_TIMELINE_PART_GRID_PLAYHEAD,&found)==MMS_OK&&found.id==MMS_UI_TIMELINE_PART_GRID_PLAYHEAD&&
                        reader.canvasHit(&gmap,&pt,&found)==MMS_OK&&found.id==MMS_UI_TIMELINE_PART_GRID_PLAYHEAD&&
                        reader.canvasReadMap(&rg.target,rg.geometryRevision,rst.contentRevision,&rmap)==MMS_OK&&rmap.partCount==1&&
                        reader.canvasLocate(&rmap,MMS_UI_TIMELINE_PART_PLAYHEAD,&found)==MMS_OK&&found.id==MMS_UI_TIMELINE_PART_PLAYHEAD&&
                        reader.canvasReadMap(&tg.target,tg.geometryRevision,tst.contentRevision,&tmap)==MMS_OK&&tmap.partCount==1&&
                        reader.canvasLocate(&tmap,MMS_UI_TIMELINE_PART_ACTIVE_TRACK,&found)==MMS_OK&&found.id==MMS_UI_TIMELINE_PART_ACTIVE_TRACK,
                        "reader locates and hit-tests published timeline trio semantic parts");
            }
            bg.rgba=0xff335577u;
            Require(probe.canvasPresent(ch,&list,st.contentRevision)==MMS_OK,"present updated grid canvas");
            // Scrolling retires all three mounted timeline canvases and advances contentRevision.
            const auto preScroll=ReadTimelinePart(probe,geometryIds[0]);
            RunTimelineScroll(app,probe,preScroll,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,preScroll.firstFrame+5,0));
            MmsUiCanvasStateV1 ag{H<MmsUiCanvasStateV1>()},ar{H<MmsUiCanvasStateV1>()},at{H<MmsUiCanvasStateV1>()};
            Require(probe.canvasQuery(&gg.target,gg.geometryRevision,&ag)==MMS_OK&&ag.status==MMS_UI_CANVAS_AVAILABLE&&ag.contentRevision!=st.contentRevision&&
                    probe.canvasQuery(&rg.target,rg.geometryRevision,&ar)==MMS_OK&&ar.status==MMS_UI_CANVAS_AVAILABLE&&ar.contentRevision!=st.contentRevision&&
                    probe.canvasQuery(&tg.target,tg.geometryRevision,&at)==MMS_OK&&at.status==MMS_UI_CANVAS_AVAILABLE&&at.contentRevision!=st.contentRevision,
                    "scroll retires all three timeline canvases and updates contentRevision");
            const auto postScroll=ReadTimelinePart(probe,geometryIds[0]);
            RunTimelineScroll(app,probe,postScroll,makeReq(MMS_UI_TIMELINE_SCROLL_FRAME,preScroll.firstFrame,0));
            // Fresh mount and clean release for all three.
            Require(probe.canvasQuery(&gg.target,gg.geometryRevision,&ag)==MMS_OK&&ag.status==MMS_UI_CANVAS_AVAILABLE&&
                    probe.canvasQuery(&rg.target,rg.geometryRevision,&ar)==MMS_OK&&ar.status==MMS_UI_CANVAS_AVAILABLE&&
                    probe.canvasQuery(&tg.target,tg.geometryRevision,&at)==MMS_OK&&at.status==MMS_UI_CANVAS_AVAILABLE,
                    "timeline trio available after scroll restore");
            MmsHandle ch2=0,rh2=0,th2=0;
            Require(probe.canvasMount(&list,ag.contentRevision,&ch2)==MMS_OK&&ch2!=0&&
                    probe.canvasMount(&rlist,ar.contentRevision,&rh2)==MMS_OK&&rh2!=0&&
                    probe.canvasMount(&tlist,at.contentRevision,&th2)==MMS_OK&&th2!=0&&
                    probe.canvasRelease(ch2)==MMS_OK&&probe.canvasRelease(rh2)==MMS_OK&&probe.canvasRelease(th2)==MMS_OK,
                    "mount and cleanly release all three timeline canvases");
            std::puts("Timeline DLL workspace grid PASS: mounted trio");
        }
        Require(probe.geometryRelease(tg.handle)==MMS_OK&&probe.geometryRelease(rg.handle)==MMS_OK&&
                probe.geometryRelease(gg.handle)==MMS_OK,"release timeline trio geometry");
        // Verify MMS_UI_GEOMETRY_SCREEN_PX and L2 bottom region hide lease on live window.
        uint32_t sup=0,hid=0,own=0;
        Require(probe.workspaceQueryRegions(&sup,&hid,&own)==MMS_OK&&hid==0&&own==0,
                "live workspace queryRegions");
        if(st.status==MMS_UI_CANVAS_DISABLED){
            MmsHandle deniedLease=0;
            Require(sup==0&&probe.workspaceAcquireRegion(MMS_UI_WORKSPACE_REGION_BOTTOM,&deniedLease)==MMS_E_UNSUPPORTED&&!deniedLease,
                    "disabled workspace rejects bottom region lease");
        }else{
            RECT client{}; GetClientRect(app.MainWindow(),&client);
            const int beforeBottom=MainPanelLayout(&app,client.bottom).bottomTop;
            const int beforeSidebar=app.SidebarWidth();
            MmsHandle bottomLease=0,sideLease=0;
            Require(sup==(MMS_UI_WORKSPACE_REGION_SIDEBAR|MMS_UI_WORKSPACE_REGION_BOTTOM)&&
                    probe.workspaceAcquireRegion(MMS_UI_WORKSPACE_REGION_BOTTOM,&bottomLease)==MMS_OK&&bottomLease!=0,
                    "acquire BOTTOM region hide lease");
            Require(MainPanelLayout(&app,client.bottom).bottomTop==client.bottom&&
                    beforeBottom<client.bottom,
                    "hiding BOTTOM releases full bottom panel height");
            Require(probe.workspaceAcquireRegion(MMS_UI_WORKSPACE_REGION_SIDEBAR,&sideLease)==MMS_OK&&sideLease!=0&&
                    ViewportLeftInset(&app)==0&&app.SidebarWidth()==beforeSidebar,
                    "hiding SIDEBAR releases left inset while preserving SidebarWidth");
            Require(probe.workspaceReleaseRegion(sideLease)==MMS_OK&&
                    ViewportLeftInset(&app)==beforeSidebar+9,
                    "releasing SIDEBAR restores left inset");
            Require(probe.workspaceReleaseRegion(bottomLease)==MMS_OK&&
                    MainPanelLayout(&app,client.bottom).bottomTop==beforeBottom,
                    "releasing BOTTOM restores bottom panel height");
        }
        MmsUiGeometrySnapshotV1 sg{H<MmsUiGeometrySnapshotV1>()};
        Require(probe.geometryAcquire(&gridEntry.target,0,&sg)==MMS_OK,"acquire grid for SCREEN_PX check");
        const MmsUiGeometryPointV1 lp{10.0,12.0};
        MmsUiGeometryPointV1 cp{},sp{},bp{};
        POINT origin{0,0};
        Require(ClientToScreen(app.MainWindow(),&origin)!=FALSE&&
                probe.geometryMap(sg.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&lp,1,&cp)==MMS_OK&&
                probe.geometryMap(sg.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_SCREEN_PX,&lp,1,&sp)==MMS_OK&&
                std::abs(sp.x-(cp.x+origin.x))<1e-6&&std::abs(sp.y-(cp.y+origin.y))<1e-6&&
                probe.geometryMap(sg.handle,MMS_UI_GEOMETRY_SCREEN_PX,MMS_UI_GEOMETRY_LOCAL_DIP,&sp,1,&bp)==MMS_OK&&
                std::abs(bp.x-lp.x)<1e-6&&std::abs(bp.y-lp.y)<1e-6,
                "live SCREEN_PX mapping round-trips against ClientToScreen");
        Require(probe.geometryRelease(sg.handle)==MMS_OK,"release SCREEN_PX snapshot");
        // Verify L2 FloatingWindow detach, negative screen coords, bounds update, WM_DPICHANGED, and clean close.
        Require(probe.displayPanel(1)==MMS_OK,"mount display panel for floating window test");
        const auto makeStr=[](const char* text){ return MmsString{text,std::strlen(text)}; };
        MmsUiFloatingWindowDescV1 fdesc{H<MmsUiFloatingWindowDescV1>(),
            makeStr("org.mms.test.uicatalog.display-panel"),makeStr("L2 Floating Probe"),
            -320,-180,240,160,MMS_UI_FLOATING_RESIZABLE|MMS_UI_FLOATING_PER_MONITOR_DPI,0};
        MmsHandle fwin=0;
        if(st.status==MMS_UI_CANVAS_DISABLED){
            Require(probe.workspaceOpenFloating(&fdesc,&fwin)==MMS_E_UNSUPPORTED&&!fwin,
                    "disabled workspace rejects floating window");
        }else{
            Require(probe.workspaceOpenFloating(&fdesc,&fwin)==MMS_OK&&fwin!=0,
                    "open L2 floating window at negative screen coords");
            MmsHandle fdup=0;
            Require(probe.workspaceOpenFloating(&fdesc,&fdup)==MMS_E_CONFLICT&&!fdup,
                    "duplicate floating window for same panel rejected");
            MmsUiFloatingWindowStateV1 fst{H<MmsUiFloatingWindowStateV1>()};
            HWND floatHwnd=nullptr; uint32_t viewDpi=0;
            Require(probe.workspaceQueryFloating(fwin,&fst)==MMS_OK&&
                    fst.x==-320&&fst.y==-180&&fst.width==240&&fst.height==160&&
                    (fst.flags&MMS_UI_FLOATING_STATE_VISIBLE)!=0&&fst.dpi>=48&&fst.geometryRevision>=1&&
                    probe.workspaceFloatingViewInfo(&floatHwnd,&viewDpi)==MMS_OK&&
                    floatHwnd!=nullptr&&floatHwnd!=app.MainWindow()&&
                    GetWindow(floatHwnd,GW_OWNER)==app.MainWindow()&&viewDpi==fst.dpi,
                    "floating window reports negative coords, owner, visibility and initial DPI");
            const uint64_t revAfterOpen=fst.geometryRevision;
            Require(probe.workspaceSetFloatingBounds(fwin,-200,-120,300,200,
                    MMS_UI_FLOATING_BOUNDS_POS|MMS_UI_FLOATING_BOUNDS_SIZE)==MMS_OK&&
                    probe.workspaceQueryFloating(fwin,&fst)==MMS_OK&&
                    fst.x==-200&&fst.y==-120&&fst.width==300&&fst.height==200&&
                    fst.geometryRevision>revAfterOpen,
                    "setFloatingBounds moves/resizes floating window and advances geometryRevision");
            const uint64_t revAfterMove=fst.geometryRevision;
            RECT suggested{-200,-120,160,140};
            SendMessageW(floatHwnd,0x02E0u,MAKEWPARAM(144,144),reinterpret_cast<LPARAM>(&suggested));
            Require(probe.workspaceQueryFloating(fwin,&fst)==MMS_OK&&
                    fst.dpi==144&&fst.geometryRevision>revAfterMove&&
                    probe.workspaceFloatingViewInfo(&floatHwnd,&viewDpi)==MMS_OK&&viewDpi==144,
                    "WM_DPICHANGED updates floating window DPI and propagates to surface resizeView");
            Require(probe.workspaceCloseFloating(fwin)==MMS_OK&&
                    probe.workspaceQueryFloating(fwin,&fst)==MMS_E_NOT_FOUND&&!IsWindow(floatHwnd),
                    "closeFloatingWindow destroys top-level HWND and retires handle");
        }
        Require(probe.displayPanel(0)==MMS_OK,"unmount display panel after floating window test");
        // Verify L2 Workspace Presets (save/list/export/import/apply/delete) on live window.
        if(st.status==MMS_UI_CANVAS_DISABLED){
            Require(probe.workspaceSavePreset(makeStr("Disabled"))==MMS_E_UNSUPPORTED,
                    "disabled workspace rejects savePreset");
        }else{
            Require(probe.workspaceSavePreset(makeStr("LivePreset"))==MMS_OK,"save live workspace preset");
            uint32_t pcount=0;
            MmsUiWorkspacePresetInfoV1 pinfo{};
            Require(probe.workspaceListPresets(&pinfo,1,&pcount)==MMS_OK&&pcount==1&&
                    std::string(pinfo.name,pinfo.nameBytes)=="LivePreset",
                    "listPresets returns LivePreset");
            uint32_t plen=0;
            Require(probe.workspaceExportPresetJson(makeStr("LivePreset"),nullptr,0,&plen)==MMS_OK&&plen>10,
                    "exportPresetJson queries byte length");
            std::string pjson(plen,'\0');
            Require(probe.workspaceExportPresetJson(makeStr("LivePreset"),pjson.data(),plen,&plen)==MMS_OK&&
                    probe.workspaceImportPresetJson(makeStr("LivePresetCopy"),makeStr(pjson.c_str()))==MMS_OK&&
                    probe.workspaceApplyPreset(makeStr("LivePresetCopy"))==MMS_OK&&
                    probe.workspaceDeletePreset(makeStr("LivePreset"))==MMS_OK&&
                    probe.workspaceDeletePreset(makeStr("LivePresetCopy"))==MMS_OK,
                    "live workspace preset export/import/apply/delete round-trip");
            // Verify Round 17C L2 Dock / Split / TabGroup tree, Tombstone preservation, and preset sync.
            MmsUiDockTreeInfoV1 dinfo{H<MmsUiDockTreeInfoV1>()};
            uint32_t dcount=99;
            Require(probe.workspaceQueryDockTree(&dinfo,nullptr,0,&dcount)==MMS_OK&&
                    dcount==0&&dinfo.nodeCount==0&&dinfo.rootNodeId==0&&dinfo.treeRevision>=1,
                    "initial dock tree is empty with valid revision");
            uint32_t nA=0,nB=0,nC=0;
            Require(probe.workspaceDockPanel(makeStr("probe.panel.a"),0,MMS_UI_DOCK_ZONE_LEFT,0.5f,&nA)==MMS_OK&&nA!=0&&
                    probe.workspaceDockPanel(makeStr("probe.panel.b"),nA,MMS_UI_DOCK_ZONE_RIGHT,0.35f,&nB)==MMS_OK&&nB!=0&&
                    probe.workspaceDockPanel(makeStr("probe.panel.dormant"),nB,MMS_UI_DOCK_ZONE_CENTER,0.5f,&nC)==MMS_OK&&nC!=0,
                    "dockPanel builds Split + TabGroup + dormant Tombstone topology");
            Require(probe.workspaceQueryDockTree(&dinfo,nullptr,0,&dcount)==MMS_OK&&dcount==5&&dinfo.nodeCount==5,
                    "queryDockTree reports 5 nodes (Split + PanelA + TabGroup + PanelB + PanelDormant)");
            MmsUiDockNodeV1 smallBuf[2]{};
            Require(probe.workspaceQueryDockTree(&dinfo,smallBuf,2,&dcount)==MMS_E_MEMORY&&dcount==5&&smallBuf[0].nodeId==0,
                    "queryDockTree rejects insufficient capacity without mutating output");
            MmsUiDockNodeV1 tree[8]{};
            Require(probe.workspaceQueryDockTree(&dinfo,tree,8,&dcount)==MMS_OK&&dcount==5,
                    "queryDockTree reads full 5-node dock tree");
            uint32_t splitId=0,tabGroupId=0;
            bool dormantMarked=false;
            for(uint32_t i=0;i<dcount;++i){
                if(tree[i].kind==MMS_UI_DOCK_NODE_SPLIT) splitId=tree[i].nodeId;
                if(tree[i].kind==MMS_UI_DOCK_NODE_TAB_GROUP) tabGroupId=tree[i].nodeId;
                if(tree[i].kind==MMS_UI_DOCK_NODE_PANEL&&std::strcmp(tree[i].elementId,"probe.panel.dormant")==0)
                    dormantMarked=(tree[i].flags&MMS_UI_DOCK_NODE_FLAG_TOMBSTONE)!=0;
            }
            Require(splitId!=0&&tabGroupId!=0&&dormantMarked,
                    "dock tree has Split, TabGroup, and Tombstone flag on unregistered panel");
            const uint64_t revBeforeRatio=dinfo.treeRevision;
            Require(probe.workspaceSetSplitRatio(splitId,0.60f)==MMS_OK&&
                    probe.workspaceSetSplitRatio(splitId,0.01f)==MMS_E_ARGUMENT&&
                    probe.workspaceSetActiveTab(tabGroupId,0,MMS_UI_DOCK_NODE_FLAG_PINNED)==MMS_OK&&
                    probe.workspaceSetActiveTab(tabGroupId,9,0)==MMS_E_ARGUMENT,
                    "setSplitRatio and setActiveTab validate bounds and update state");
            Require(probe.workspaceQueryDockTree(&dinfo,tree,8,&dcount)==MMS_OK&&dinfo.treeRevision>revBeforeRatio,
                    "dock tree revision advances after ratio and tab updates");
            Require(probe.workspaceSavePreset(makeStr("DockPreset"))==MMS_OK&&
                    probe.workspaceSetDockTree(nullptr,0,dinfo.treeRevision-1)==MMS_E_STALE&&
                    probe.workspaceSetDockTree(nullptr,0,dinfo.treeRevision)==MMS_OK&&
                    probe.workspaceQueryDockTree(&dinfo,nullptr,0,&dcount)==MMS_OK&&dcount==0&&
                    probe.workspaceApplyPreset(makeStr("DockPreset"))==MMS_OK&&
                    probe.workspaceQueryDockTree(&dinfo,tree,8,&dcount)==MMS_OK&&dcount==5,
                    "preset saves and restores full L2 dock tree with optimistic concurrency check");
            // Reject malformed 1-child split in setDockTree.
            MmsUiDockNodeV1 badSplit[2]{};
            badSplit[0]={H<MmsUiDockNodeV1>(),1,0,MMS_UI_DOCK_NODE_SPLIT,0,MMS_UI_DOCK_SPLIT_HORIZONTAL,48,0.5f,0,""};
            badSplit[1]={H<MmsUiDockNodeV1>(),2,1,MMS_UI_DOCK_NODE_PANEL,0,0,0,0.f,0,"probe.only"};
            Require(probe.workspaceSetDockTree(badSplit,2,dinfo.treeRevision)==MMS_E_ARGUMENT&&
                    probe.workspaceSetDockTree(nullptr,0,dinfo.treeRevision)==MMS_OK&&
                    probe.workspaceDeletePreset(makeStr("DockPreset"))==MMS_OK,
                    "setDockTree rejects malformed split and cleans up DockPreset");
        }
        // Verify L3 mms.ui.shell registration, fault fallback, embedded viewport rect, and restore.
        Require(probe.shellAccess()==MMS_OK,"query mms.ui.shell 1.0");
        MmsHandle sh=0;
        Require(probe.shellRegister(MMS_UI_SHELL_HIDE_NATIVE_CHROME|MMS_UI_SHELL_CUSTOM_VIEWPORT|
                MMS_UI_SHELL_CUSTOM_NCHITTEST|MMS_UI_SHELL_VIEWPORT_INPUT_POLICY|
                MMS_UI_SHELL_DX12_VIEWPORT_SURFACE,
                MMS_E_FAILED,&sh)==MMS_OK&&sh!=0,"register L3 shell");
        if(st.status==MMS_UI_CANVAS_DISABLED){
            Require(probe.shellActivate(sh)==MMS_E_UNSUPPORTED,"disabled workspace rejects L3 shell activation");
        }else{
            const RECT beforeVp=app.ViewportRect();
            const int beforeSidebar=app.SidebarWidth();
            Require(probe.shellActivate(sh)==MMS_E_FAILED&&!app.shellActive&&
                    ViewportLeftInset(&app)==beforeSidebar+9,
                    "failing L3 shell onActivate rolls back atomically to native UI");
            Require(probe.shellSetActivateResult(MMS_OK)==MMS_OK&&
                    probe.shellActivate(sh)==MMS_OK&&app.shellActive&&
                    ViewportLeftInset(&app)==0,"L3 shell activates and hides native chrome");
            const MmsUiShellViewportV1 exactVp{H<MmsUiShellViewportV1>(),80,60,560,380,
                MMS_UI_SHELL_VIEWPORT_VISIBLE|MMS_UI_SHELL_VIEWPORT_EXACT,0};
            Require(probe.shellSetViewport(sh,&exactVp)==MMS_OK&&
                    app.ViewportRect().left==80&&app.ViewportRect().top==60&&
                    app.ViewportRect().right==560&&app.ViewportRect().bottom==380,
                    "L3 shell exact embedded viewport rect applied to main window");
            // Live Round 17A: real main-window WM_NCHITTEST & viewport input arbitration.
            Require(SendMessageW(app.MainWindow(),WM_NCHITTEST,0,MAKELPARAM(111,222))==HTCAPTION&&
                    SendMessageW(app.MainWindow(),WM_NCHITTEST,0,MAKELPARAM(333,444))==HTBOTTOMRIGHT&&
                    SendMessageW(app.MainWindow(),WM_NCHITTEST,0,MAKELPARAM(555,666))!=999,
                    "live main-window WM_NCHITTEST dispatches allowlisted shell hit-test and rejects invalid code");
            Require(plugins::ShellBlocksViewportInput(&app,app.MainWindow(),WM_LBUTTONDOWN,0,MAKELPARAM(120,120))&&
                    !plugins::ShellBlocksViewportInput(&app,app.MainWindow(),WM_LBUTTONDOWN,0,MAKELPARAM(320,220))&&
                    !plugins::ShellBlocksViewportInput(&app,app.MainWindow(),WM_LBUTTONDOWN,0,MAKELPARAM(10,10)),
                    "live L3 shell viewport input arbitration consumes overlay zone and passes through 3D zone");
            const MmsUiShellViewportV1 blockedVp{H<MmsUiShellViewportV1>(),80,60,560,380,
                MMS_UI_SHELL_VIEWPORT_VISIBLE|MMS_UI_SHELL_VIEWPORT_EXACT|MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED,0};
            Require(probe.shellSetViewport(sh,&blockedVp)==MMS_OK&&
                    plugins::ShellBlocksViewportInput(&app,app.MainWindow(),WM_LBUTTONDOWN,0,MAKELPARAM(320,220))&&
                    probe.shellSetViewport(sh,&exactVp)==MMS_OK,
                    "live L3 shell MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED blocks 3D viewport input declaratively");
            // Live Round 14B: verify legacy_ui_coord_forward under L3 shell exact embedded viewport.
            {
                const MmsUiGeometryApiV1* rawGeo=nullptr;
                const MmsUiTimelineApiV1* rawTl=nullptr;
                const MmsUiCurveApiV1* rawCurve=nullptr;
                const MmsUiCanvasGeometryApiV1* rawCanvas=nullptr;
                Require(probe.legacyCoordRawApis(&rawGeo,&rawTl,&rawCurve,&rawCanvas)==MMS_OK&&rawGeo&&rawTl,
                        "query raw public UI ABI tables for live legacy_ui_coord_forward");
                POINT origin{0,0};
                ClientToScreen(app.MainWindow(),&origin);
                plugins::LegacyCoordTargetBundle shellBundle{};
                shellBundle.geometry=rawGeo; shellBundle.timeline=rawTl;
                shellBundle.curve=rawCurve; shellBundle.canvasGeometry=rawCanvas;
                shellBundle.viewportRect=app.ViewportRect();
                shellBundle.viewportVisible=true;
                shellBundle.clientOriginScreenPx={double(origin.x),double(origin.y)};
                const plugins::ClassicMmdLayoutRef classicRef{};
                const double vpMidX=251.0+0.5*(1280.0-251.0);
                const double vpMidY=0.5*560.0;
                plugins::LegacyResolvedForward fwd{};
                Require(plugins::ResolveLegacyCoordForward(shellBundle,classicRef,vpMidX,vpMidY,fwd)==
                        plugins::LegacyCoordStatus::Ok&&
                        fwd.region==plugins::LegacyCoordRegion::Viewport&&
                        std::abs(fwd.clientPx.x-320.0)<1.0&&std::abs(fwd.clientPx.y-220.0)<1.0,
                        "live L3 shell embedded viewport forward mapping hits (320, 220)");
                plugins::LegacyResolvedInverse inv{};
                Require(plugins::ResolveLegacyCoordInverse(shellBundle,classicRef,fwd.clientPx,inv)==
                        plugins::LegacyCoordStatus::Ok&&
                        inv.region==plugins::LegacyCoordRegion::Viewport&&
                        std::abs(inv.classicClientPx.x-vpMidX)<1.0&&std::abs(inv.classicClientPx.y-vpMidY)<1.0,
                        "live L3 shell embedded viewport inverse round-trip");
            }
            const MmsUiShellViewportV1 hiddenVp{H<MmsUiShellViewportV1>(),0,0,0,0,0,0};
            Require(probe.shellSetViewport(sh,&hiddenVp)==MMS_OK&&IsRectEmpty(&app.ViewportRect()),
                    "L3 shell hidden viewport clears embedded rect");
            {
                plugins::LegacyCoordTargetBundle hiddenBundle{};
                hiddenBundle.viewportRect=app.ViewportRect();
                hiddenBundle.viewportVisible=false;
                const plugins::ClassicMmdLayoutRef classicRef{};
                plugins::LegacyResolvedForward fwd{};
                Require(plugins::ResolveLegacyCoordForward(hiddenBundle,classicRef,600.0,200.0,fwd)==
                        plugins::LegacyCoordStatus::TargetHiddenOrUnpublished,
                        "live L3 shell hidden viewport rejects legacy forward mapping");
            }
            MmsUiShellStateV1 sst{H<MmsUiShellStateV1>()};
            Require(probe.shellQueryState(&sst)==MMS_OK&&sst.active==1&&sst.activeShell==sh&&
                    sst.viewportRevision>=3,"L3 shell queryState reflects active state and revisions");
            // Live Round 17E: DX12 zero-copy viewport surface negotiation, lease, busy/double-release, and auto-release on deactivate.
            uint32_t surfCaps=99u; uint64_t surfGen=99u;
            MmsUiShellViewportSurfaceV1 surf{H<MmsUiShellViewportSurfaceV1>()};
            Require(probe.shellQueryViewportSurfaceCaps(sh,&surfCaps,&surfGen)==MMS_OK&&
                    surfCaps==0&&surfGen==0&&
                    probe.shellAcquireViewportSurface(sh,&surf)==MMS_E_UNSUPPORTED,
                    "DX9 host without DX12 surface provider reports capsMask=0 and UNSUPPORTED");
            struct FakeDx12Surface {
                uint32_t releaseCount=0;
                uint64_t lastReleased=0;
            } fakeDx12{};
            plugins::ShellViewportSurfaceProvider dx12Prov{
                &fakeDx12,
                [](void*,uint32_t* caps,uint64_t* gen)->int32_t{
                    *caps=MMS_UI_SHELL_SURFACE_SAME_DEVICE|MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE|
                          MMS_UI_SHELL_SURFACE_HAS_DEPTH|MMS_UI_SHELL_SURFACE_SRGB;
                    *gen=7;
                    return MMS_OK;
                },
                [](void*,uint64_t,MmsUiShellViewportSurfaceV1* out)->int32_t{
                    out->deviceGeneration=7;
                    out->frameNumber=42;
                    out->fenceValue=99;
                    out->device=reinterpret_cast<void*>(0x1000);
                    out->colorResource=reinterpret_cast<void*>(0x2000);
                    out->depthResource=reinterpret_cast<void*>(0x3000);
                    out->fence=reinterpret_cast<void*>(0x4000);
                    out->sharedColorHandle=0x5000;
                    out->sharedFenceHandle=0x6000;
                    out->width=1280; out->height=720;
                    out->colorFormat=28; out->depthFormat=45;
                    out->flags=MMS_UI_SHELL_SURFACE_SAME_DEVICE|MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE|
                               MMS_UI_SHELL_SURFACE_HAS_DEPTH|MMS_UI_SHELL_SURFACE_SRGB;
                    return MMS_OK;
                },
                [](void* ctx,uint64_t lease){
                    auto* f=static_cast<FakeDx12Surface*>(ctx);
                    ++f->releaseCount; f->lastReleased=lease;
                }
            };
            plugins::SetShellViewportSurfaceProvider(&app,&dx12Prov);
            Require(probe.shellQueryViewportSurfaceCaps(sh,&surfCaps,&surfGen)==MMS_OK&&
                    (surfCaps&(MMS_UI_SHELL_SURFACE_SAME_DEVICE|MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE))==
                    (MMS_UI_SHELL_SURFACE_SAME_DEVICE|MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE)&&
                    surfGen==7,
                    "DX12 surface provider negotiates SAME_DEVICE + SHARED_NT_HANDLE + deviceGeneration");
            MmsUiShellViewportSurfaceV1 surf2{H<MmsUiShellViewportSurfaceV1>()};
            Require(probe.shellAcquireViewportSurface(sh,&surf)==MMS_OK&&surf.lease!=0&&
                    surf.width==1280&&surf.height==720&&surf.frameNumber==42&&surf.fenceValue==99&&
                    surf.sharedColorHandle==0x5000&&
                    probe.shellAcquireViewportSurface(sh,&surf2)==MMS_E_BUSY&&
                    probe.shellReleaseViewportSurface(sh,surf.lease)==MMS_OK&&
                    probe.shellReleaseViewportSurface(sh,surf.lease)==MMS_E_NOT_FOUND&&
                    fakeDx12.releaseCount==1&&fakeDx12.lastReleased==surf.lease,
                    "DX12 viewport surface lease acquires, enforces single-lease BUSY, and releases cleanly");
            // Leave a second lease open to verify automatic release on shell deactivation.
            MmsUiShellViewportSurfaceV1 surfAuto{H<MmsUiShellViewportSurfaceV1>()};
            Require(probe.shellAcquireViewportSurface(sh,&surfAuto)==MMS_OK&&surfAuto.lease!=0,
                    "acquire second DX12 surface lease for deactivate auto-release test");
            // Live L3 panel hosting: register display panel, discover via listPanels, mount into shell container at 144 DPI, then auto-unmount on deactivate.
            Require(probe.displayPanel(1)==MMS_OK,"mount display panel for L3 shell hosting test");
            uint32_t spCount=0;
            MmsUiShellPanelInfoV1 spInfo{};
            Require(probe.shellListPanels(sh,&spInfo,1,&spCount)==MMS_OK&&spCount==1&&
                    std::string(spInfo.id,spInfo.idBytes)=="org.mms.test.uicatalog.display-panel"&&
                    (spInfo.flags&MMS_UI_SHELL_PANEL_HOSTED)==0,
                    "L3 shell listPanels discovers live panel");
            HWND shellBox=CreateWindowExW(WS_EX_CONTROLPARENT,L"STATIC",L"",
                WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN,10,10,220,140,
                app.MainWindow(),nullptr,GetModuleHandleW(nullptr),nullptr);
            Require(shellBox!=nullptr,"create shell panel container HWND");
            const MmsUiRectV1 spRect{0,0,220,140};
            HWND hostedParent=nullptr; uint32_t hostedDpi=0;
            Require(probe.shellMountPanel(sh,makeStr("org.mms.test.uicatalog.display-panel"),
                    reinterpret_cast<uintptr_t>(shellBox),&spRect,144,1)==MMS_OK&&
                    probe.workspaceFloatingViewInfo(&hostedParent,&hostedDpi)==MMS_OK&&
                    hostedParent==shellBox&&hostedDpi==144&&
                    probe.shellListPanels(sh,&spInfo,1,&spCount)==MMS_OK&&
                    (spInfo.flags&MMS_UI_SHELL_PANEL_HOSTED)!=0,
                    "L3 shell mounts panel into shell container with 144 DPI");
            Require(probe.shellDeactivate(sh)==MMS_OK&&!app.shellActive&&
                    ViewportLeftInset(&app)==beforeSidebar+9&&
                    probe.workspaceFloatingViewInfo(&hostedParent,&hostedDpi)==MMS_OK&&
                    hostedParent!=shellBox,
                    "deactivating L3 shell auto-unmounts hosted panel from shell container and restores native chrome");
            Require(fakeDx12.releaseCount==2&&fakeDx12.lastReleased==surfAuto.lease,
                    "deactivating L3 shell auto-releases outstanding DX12 viewport surface lease");
            plugins::SetShellViewportSurfaceProvider(&app,nullptr);
            DestroyWindow(shellBox);
            Require(probe.displayPanel(0)==MMS_OK,"unmount display panel after L3 shell hosting test");
            Settle(app);
            Require(EqualRect(&app.ViewportRect(),&beforeVp),
                    "viewport rect fully restored after unmounting test panel");
        }
        Require(probe.shellUnregister(sh)==MMS_OK,"unregister L3 shell cleanly");
        // Live Round 14B: verify default-layout Timeline (Ruler/Grid/Tracks), Viewport, separator
        // rejection, and LegacyCoordDragSession against real public ABI services across all 10 cases.
        {
            stage="legacy-coord-live";
            const MmsUiGeometryApiV1* rawGeo=nullptr;
            const MmsUiTimelineApiV1* rawTl=nullptr;
            const MmsUiCurveApiV1* rawCurve=nullptr;
            const MmsUiCanvasGeometryApiV1* rawCanvas=nullptr;
            Require(probe.legacyCoordRawApis(&rawGeo,&rawTl,&rawCurve,&rawCanvas)==MMS_OK&&rawGeo&&rawTl,
                    "query raw public UI ABI tables for live default-layout legacy coord checks");
            const auto liveTlView=ReadTimelinePart(probe,geometryIds[0]);
            POINT origin{0,0};
            ClientToScreen(app.MainWindow(),&origin);
            plugins::LegacyCoordTargetBundle liveBundle{};
            liveBundle.geometry=rawGeo; liveBundle.timeline=rawTl;
            liveBundle.curve=rawCurve; liveBundle.canvasGeometry=rawCanvas;
            liveBundle.viewportRect=app.ViewportRect();
            liveBundle.viewportVisible=!IsRectEmpty(&liveBundle.viewportRect);
            liveBundle.clientOriginScreenPx={double(origin.x),double(origin.y)};
            plugins::ClassicMmdLayoutRef liveRef{};
            liveRef.firstFrame=liveTlView.firstFrame;
            liveRef.listScroll=liveTlView.listScroll;

            // Separators strictly rejected.
            plugins::LegacyResolvedForward fwd{};
            Require(plugins::ResolveLegacyCoordForward(liveBundle,liveRef,20.0,170.0,fwd)==
                    plugins::LegacyCoordStatus::OutsideRegion&&
                    plugins::ResolveLegacyCoordForward(liveBundle,liveRef,120.0,160.0,fwd)==
                    plugins::LegacyCoordStatus::OutsideRegion,
                    "live host rejects classic separators without guessing");

            // Ruler frame (firstFrame + 2) round-trip.
            const double rulerX=100.0+2*13.0+6.0;
            Require(plugins::ResolveLegacyCoordForward(liveBundle,liveRef,rulerX,152.0,fwd)==
                    plugins::LegacyCoordStatus::Ok&&
                    fwd.region==plugins::LegacyCoordRegion::TimelineRuler&&
                    fwd.frame==liveRef.firstFrame+2,
                    "live ruler forward maps to exact frame");
            plugins::LegacyResolvedInverse inv{};
            Require(plugins::ResolveLegacyCoordInverse(liveBundle,liveRef,fwd.clientPx,inv)==
                    plugins::LegacyCoordStatus::Ok&&
                    inv.region==plugins::LegacyCoordRegion::TimelineRuler&&
                    inv.semantic.frame==liveRef.firstFrame+2,
                    "live ruler inverse round-trips to exact frame");

            // Grid (firstFrame + 1, row 0) round-trip.
            const double gridX=100.0+1*13.0+6.0;
            const double gridY=161.0+7.0;
            Require(plugins::ResolveLegacyCoordForward(liveBundle,liveRef,gridX,gridY,fwd)==
                    plugins::LegacyCoordStatus::Ok&&
                    fwd.region==plugins::LegacyCoordRegion::TimelineGrid&&
                    fwd.frame==liveRef.firstFrame+1&&fwd.row==0,
                    "live grid forward maps to exact (frame, row)");
            Require(plugins::ResolveLegacyCoordInverse(liveBundle,liveRef,fwd.clientPx,inv)==
                    plugins::LegacyCoordStatus::Ok&&
                    inv.region==plugins::LegacyCoordRegion::TimelineGrid&&
                    inv.semantic.frame==liveRef.firstFrame+1&&inv.semantic.row==0,
                    "live grid inverse round-trips to exact (frame, row)");

            // Tracks (row 0) round-trip.
            Require(plugins::ResolveLegacyCoordForward(liveBundle,liveRef,50.0,gridY,fwd)==
                    plugins::LegacyCoordStatus::Ok&&
                    fwd.region==plugins::LegacyCoordRegion::TimelineTracks&&fwd.row==0,
                    "live tracks forward maps to row 0");
            Require(plugins::ResolveLegacyCoordInverse(liveBundle,liveRef,fwd.clientPx,inv)==
                    plugins::LegacyCoordStatus::Ok&&
                    inv.region==plugins::LegacyCoordRegion::TimelineTracks&&inv.semantic.row==0,
                    "live tracks inverse round-trips to row 0");

            // Live drag capture session on Grid: Begin -> Move inside -> Move outside (preserves capture) -> Commit.
            plugins::LegacyCoordDragSession drag;
            Require(drag.Begin(liveBundle,liveRef,gridX,gridY)==plugins::LegacyCoordStatus::Ok&&
                    drag.Active()&&drag.CapturedRegion()==plugins::LegacyCoordRegion::TimelineGrid,
                    "live drag session begins on grid");
            plugins::LegacyResolvedForward dragCur{};
            Require(drag.Move(liveBundle,liveRef,100.0+3*13.0+6.0,gridY,dragCur)==
                    plugins::LegacyCoordStatus::Ok&&dragCur.frame==liveRef.firstFrame+3,
                    "live drag session advances on grid");
            Require(drag.Move(liveBundle,liveRef,600.0,200.0,dragCur)==
                    plugins::LegacyCoordStatus::Ok&&
                    dragCur.region==plugins::LegacyCoordRegion::TimelineGrid&&drag.Active(),
                    "live drag session preserves grid capture outside bounds");
            Require(drag.Commit()==plugins::LegacyDragCancelReason::Committed&&!drag.Active(),
                    "live drag session commits and releases cleanly");
            std::printf("Legacy coord live round-trip PASS: mode=%s firstFrame=%d\n",
                        app.CameraMode()?"camera":"model",liveRef.firstFrame);
        }
    }
}
