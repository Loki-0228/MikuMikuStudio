// Drive model display-group collapse and expansion through the ordinary probe DLL.
// Group commands change only header visibility and row mapping, never marks or history.
using ModelGroupStates=std::vector<MmsModelGroupStateV1>;

void ChooseModelGroups(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& source,const ModelGroupStates& items,
                       MmsResult wanted=MMS_OK,DraftPlan plan=DraftPlan::Submit){
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"group commands check the normal shared history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto calls=probe.State().invokes;
    const auto prior=app.MessageSeen();
    app.MessageSeen()=0;
    const auto rc=probe.groupsChoose(&source,items.empty()?nullptr:items.data(),uint32_t(items.size()),plan);
    const auto evaluation=app.MessageSeen();
    app.MessageSeen()=prior;
    if(rc!=wanted||evaluation)
        std::printf("Group count=%zu rc=%d expected=%d eval=%u\n",items.size(),rc,wanted,unsigned(evaluation));
    Require(rc==wanted&&!evaluation&&probe.State().invokes==calls+unsigned(plan!=DraftPlan::Off),
            "model group commands execute only in authorized direct commands without scene evaluation");
    Require(history->UndoCount()==undo&&history->RedoCount()==redo&&scene==app.SceneRevision()&&
            generation==app.SceneGeneration()&&dirty==app.state.sceneModified&&frame==app.CurrentFrame()&&
            !GetCapture(),"folding or expanding groups preserves history, playhead, project and capture");
}

void CheckGroupAccess(const Probe& probe,CurveAccess access){
    Require(probe.groupsWorker()==MMS_OK,"worker thread cannot stage model group changes");
    const MmsModelGroupStateV1 item{2,0};
    if(access==CurveAccess::Settings){
        MmsModelSelectionV1 denied{H<MmsModelSelectionV1>()};
        denied.projectEpoch=1;
        denied.selectionRevision=1;
        denied.modelSlot=UINT32_MAX;
        Require(probe.groupsChoose(&denied,&item,1,DraftPlan::Off)==MMS_E_UNSUPPORTED,
                "unauthorized clients fail permission check before command state");
        const auto calls=probe.State().invokes;
        Require(probe.groupsChoose(&denied,&item,1,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+1,"key rights do not grant model group editing");
    }else if(access!=CurveAccess::Full){
        const bool keepActive=access==CurveAccess::NoInput;
        MemberNotifications events{probe};
        if(keepActive)events.delivered=1;
        else events.Start();
        ModelMembers marks;
        const auto empty=ReadMembers(probe,marks);
        Require(probe.groupsChoose(&empty,&item,1,DraftPlan::Off)==MMS_E_UNSUPPORTED,
                "missing group edit or command permission fails immediately");
        const auto calls=probe.State().invokes;
        Require(probe.groupsChoose(&empty,&item,1,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
                probe.State().invokes==calls+1,"model group editing requires selection.members.edit and ui.command");
        events.Silent();
        if(!keepActive)events.Stop();
    }else{
        ModelMembers marks;
        const auto camera=ReadMembers(probe,marks);
        Require(camera.modelSlot==UINT32_MAX&&!camera.rowsRevision&&marks.empty(),
                "camera mode exposes no active model groups");
        Require(probe.groupsChoose(&camera,&item,1,DraftPlan::Off)==MMS_E_NOT_READY,
                "camera mode still enforces the direct command gate");
        const MmsModelGroupStateV1 pinned0{0,0},pinned1{1,0},badState{2,2},duplicate[]{{2,0},{2,1}};
        for(const auto* bad:{&pinned0,&pinned1,&badState}){
            const auto calls=probe.State().invokes;
            Require(probe.groupsChoose(&camera,bad,1,DraftPlan::Submit)==MMS_E_ARGUMENT&&
                    probe.State().invokes==calls+1,"pinned headers and non-boolean states fail validation");
        }
        {
            const auto calls=probe.State().invokes;
            Require(probe.groupsChoose(&camera,duplicate,2,DraftPlan::Submit)==MMS_E_ARGUMENT&&
                    probe.State().invokes==calls+1,"duplicate group ordinals fail validation");
        }
        const auto calls=probe.State().invokes;
        Require(probe.groupsChoose(&camera,&item,1,DraftPlan::Submit)==MMS_E_NOT_READY&&
                probe.State().invokes==calls+1,"camera mode has no published model layout to fold");
        Require(ReadMembers(probe,marks).selectionRevision==camera.selectionRevision,
                "rejected camera-mode group command preserves the membership revision");
    }
    std::puts("Timeline DLL group access PASS");
}

void CheckModelGroupCommands(MMDApp& app){
    stage="model-group-commands";
    const Probe probe;
    Require(!app.CameraMode()&&app.SelectedModel()!=nullptr,"group commands target the active model");
    auto* raw=app.SelectedModel();
    auto& model=*mdl::Mdl(raw);
    ModelMembers baselineMembers;
    const auto start=ReadMembers(probe,baselineMembers);
    const auto baselineMarks=CheckModelMarks(app,probe,start);
    SelectedTimelineKeys baselineKeys;
    const auto baselineTimeline=ReadTimelineSelection(app,probe,&baselineKeys);

    Snapshot catalog(probe);
    const auto& entry=Entry(catalog.value,geometryIds[0]);
    MmsUiGeometrySnapshotV1 geometry{H<MmsUiGeometrySnapshotV1>()};
    MmsUiTimelineViewV1 gridBefore{H<MmsUiTimelineViewV1>()};
    Require(probe.geometryAcquire(&entry.target,0,&geometry)==MMS_OK&&
            probe.timelineRead(&geometry.target,geometry.geometryRevision,&gridBefore)==MMS_OK&&
            gridBefore.rowsRevision==start.rowsRevision,
            "the grid geometry shares the active model row revision");

    const auto readTopology=[&](uint64_t expectedRevision,std::vector<MmsModelTrackV1>& tracks,
                                std::vector<MmsModelTrackLabelV1>& labels){
        MmsModelTracksV1 page{H<MmsModelTracksV1>()};
        Require(!probe.modelTracks(&page,nullptr,0,nullptr,0)&&page.rowsRevision==expectedRevision&&
                page.groupCount>=4&&page.groupCount==mdl::DisplayGroupCount(model)&&
                !std::memcmp(&page.object,&start.object,sizeof(page.object)),
                "read coherent model track metadata");
        tracks.resize(page.count);
        Require(!probe.modelTracks(&page,tracks.data(),page.count,nullptr,0),"read complete model tracks");
        MmsModelTrackLabelsV1 query{H<MmsModelTrackLabelsV1>(),page.object,page.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
        Require(!probe.modelTrackLabels(&query,nullptr,0,nullptr,0)&&query.count==page.count&&
                query.groupCount==page.groupCount,"size model track labels at the same row revision");
        labels.resize(query.count);
        std::string text(query.byteCount,'\0');
        MmsModelTrackLabelsV1 full{H<MmsModelTrackLabelsV1>(),page.object,page.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
        Require(!probe.modelTrackLabels(&full,labels.data(),query.count,text.empty()?nullptr:text.data(),query.byteCount)&&
                !std::memcmp(&full,&query,sizeof(full)),"read complete model track labels");
        for(uint32_t g=2;g<page.groupCount;++g){
            const bool hostExpanded=mdl::DisplayGroups(raw)[g].flags!=0;
            const bool trackExpanded=(tracks[g].flags&MMS_TIMELINE_COLLAPSED)==0;
            const bool labelExpanded=(labels[g].flags&MMS_TIMELINE_LABEL_EXPANDED)!=0;
            Require(tracks[g].kind==MMS_TIMELINE_GROUP&&tracks[g].index==g&&tracks[g].group==g&&
                    hostExpanded==trackExpanded&&hostExpanded==labelExpanded,
                    "host display group, track flags and label flags agree on expansion");
        }
        for(uint32_t i=page.groupCount;i<page.count;++i){
            const uint32_t g=tracks[i].group;
            Require(g>=2&&g<page.groupCount,"every model reference belongs to a collapsible group");
            const bool folded=(tracks[g].flags&MMS_TIMELINE_COLLAPSED)!=0;
            Require(bool(tracks[i].flags&MMS_TIMELINE_COLLAPSED)==folded&&
                    (!folded||tracks[i].row==tracks[g].row),
                    "child tracks inherit collapsed state and header row");
        }
        return page;
    };

    std::vector<MmsModelTrackV1> initialTracks;
    std::vector<MmsModelTrackLabelV1> initialLabels;
    const auto initialPage=readTopology(start.rowsRevision,initialTracks,initialLabels);
    const uint32_t groupCount=initialPage.groupCount;
    const uint32_t lastGroup=groupCount-1;
    std::vector<uint32_t> savedStates(groupCount,0);
    for(uint32_t g=2;g<groupCount;++g)
        savedStates[g]=mdl::DisplayGroups(raw)[g].flags?1u:0u;

    MemberNotifications memberEvents{probe};
    SelectionNotifications keyEvents{app,probe};
    memberEvents.Start();
    keyEvents.Start();

    const auto checkPreserved=[&](const MmsModelSelectionV1& current){
        ModelMembers membersNow;
        const auto readNow=ReadMembers(probe,membersNow);
        Require(!std::memcmp(&readNow,&current,sizeof(current))&&membersNow.size()==baselineMembers.size()&&
                (membersNow.empty()||!std::memcmp(membersNow.data(),baselineMembers.data(),
                                                  membersNow.size()*sizeof(MmsModelMemberV1))),
                "group commands preserve all selected model members");
        const auto marksNow=CheckModelMarks(app,probe,current);
        Require(marksNow.activeBone==baselineMarks.activeBone&&marksNow.focusedBone==baselineMarks.focusedBone&&
                marksNow.displayMark==baselineMarks.displayMark&&
                !std::memcmp(marksNow.morphPanel,baselineMarks.morphPanel,sizeof(marksNow.morphPanel)),
                "group commands preserve active bone, remembered focus and expression panel targets");
        const auto keysNow=ExpectTimelineKeys(app,probe,baselineKeys);
        Require(keysNow.selectionRevision==baselineTimeline.selectionRevision,
                "group commands preserve the committed timeline key selection revision");
        memberEvents.Silent();
        keyEvents.Silent();
    };

    // Validation, staging rollback and stale token checks.
    ChooseModelGroups(app,probe,start,{{2,savedStates[2]^1u}},MMS_E_NOT_READY,DraftPlan::Off);
    ChooseModelGroups(app,probe,start,{{2,savedStates[2]^1u}},MMS_E_CANCELLED,DraftPlan::FailAfterSubmit);
    ChooseModelGroups(app,probe,start,{},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{0,0}},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{1,0}},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{2,2}},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{lastGroup,UINT32_MAX}},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{2,0},{lastGroup,0},{2,1}},MMS_E_ARGUMENT);
    ChooseModelGroups(app,probe,start,{{groupCount,0}},MMS_E_NOT_FOUND);
    ChooseModelGroups(app,probe,start,{{2,savedStates[2]^1u},{groupCount,0}},MMS_E_NOT_FOUND);
    for(int mode=0;mode<5;++mode){
        auto stale=start;
        if(mode==0)++stale.object.generation;
        else if(mode==1)++stale.rowsRevision;
        else if(mode==2)++stale.selectionRevision;
        else if(mode==3)++stale.sceneRevision;
        else stale.modelSlot=(stale.modelSlot+1)%255;
        ChooseModelGroups(app,probe,stale,{{2,savedStates[2]^1u}},MMS_E_STALE);
    }
    {
        ModelMembers unchanged;
        const auto afterRejected=ReadMembers(probe,unchanged);
        Require(afterRejected.rowsRevision==start.rowsRevision&&afterRejected.selectionRevision==start.selectionRevision,
                "rejected group commands preserve row and selection revisions");
        checkPreserved(afterRejected);
    }

    // Idempotent no-op preserves revisions and existing grid views.
    ChooseModelGroups(app,probe,start,{{2,savedStates[2]},{lastGroup,savedStates[lastGroup]}});
    {
        ModelMembers unchanged;
        const auto afterNoOp=ReadMembers(probe,unchanged);
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        Require(afterNoOp.rowsRevision==start.rowsRevision&&afterNoOp.selectionRevision==start.selectionRevision&&
                probe.timelineLocate(&gridBefore,gridBefore.firstFrame,0,&cell)==MMS_OK,
                "an idempotent group request preserves revisions and active timeline views");
        checkPreserved(afterNoOp);
    }

    // Batch toggle two distinct groups (including an offscreen tail group on tall fixtures).
    const uint32_t secondGroup=groupCount>4?3u:2u;
    const uint32_t targetSecond=savedStates[secondGroup]^1u;
    const uint32_t targetLast=savedStates[lastGroup]^1u;
    ModelGroupStates foldBatch{{secondGroup,targetSecond}};
    if(lastGroup!=secondGroup)foldBatch.push_back({lastGroup,targetLast});
    ChooseModelGroups(app,probe,start,foldBatch);

    ModelMembers afterFoldMembers;
    const auto folded=ReadMembers(probe,afterFoldMembers);
    Require(folded.rowsRevision!=start.rowsRevision&&folded.selectionRevision!=start.selectionRevision,
            "changing group expansion publishes new row and member-token revisions");
    checkPreserved(folded);
    ChooseModelGroups(app,probe,start,foldBatch,MMS_E_STALE);
    {
        MmsUiTimelineCellV1 staleCell{H<MmsUiTimelineCellV1>()};
        const auto marker=staleCell;
        Require(probe.timelineLocate(&gridBefore,gridBefore.firstFrame,0,&staleCell)==MMS_E_STALE&&
                !std::memcmp(&staleCell,&marker,sizeof(marker)),
                "group expansion change retires old UI timeline grid mappings");
        MmsModelTrackLabelsV1 staleLabels{H<MmsModelTrackLabelsV1>(),start.object,start.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
        const auto savedQuery=staleLabels;
        Require(probe.modelTrackLabels(&staleLabels,nullptr,0,nullptr,0)==MMS_E_STALE&&
                !std::memcmp(&staleLabels,&savedQuery,sizeof(savedQuery)),
                "group expansion change retires old track label tokens");
    }
    std::vector<MmsModelTrackV1> foldedTracks;
    std::vector<MmsModelTrackLabelV1> foldedLabels;
    readTopology(folded.rowsRevision,foldedTracks,foldedLabels);
    Require(bool(foldedTracks[secondGroup].flags&MMS_TIMELINE_COLLAPSED)==(targetSecond==0)&&
            bool(foldedLabels[secondGroup].flags&MMS_TIMELINE_LABEL_EXPANDED)==(targetSecond!=0)&&
            bool(foldedTracks[lastGroup].flags&MMS_TIMELINE_COLLAPSED)==(targetLast==0)&&
            bool(foldedLabels[lastGroup].flags&MMS_TIMELINE_LABEL_EXPANDED)==(targetLast!=0),
            "addressed groups report updated expansion state across tracks and labels");

    auto currentToken=folded;
    if(groupCount>10){
        const auto scroll=GetDlgItem(app.MainWindow(),panel::kTimelineVScroll);
        Require(scroll!=nullptr,"locate the model list scrollbar");
        SendMessageW(app.MainWindow(),WM_VSCROLL,SB_LINEDOWN,reinterpret_cast<LPARAM>(scroll));
        SendMessageW(app.MainWindow(),WM_VSCROLL,SB_LINEDOWN,reinterpret_cast<LPARAM>(scroll));
        const uint32_t targetFirst=savedStates[2]^1u;
        ChooseModelGroups(app,probe,currentToken,{{2,targetFirst}},MMS_E_STALE);
        ModelMembers scrolledMembers;
        const auto scrolled=ReadMembers(probe,scrolledMembers);
        Require(scrolled.rowsRevision!=currentToken.rowsRevision&&model.boneListPos==2,
                "vertical scrolling invalidates the prior group command token");
        ChooseModelGroups(app,probe,scrolled,{{2,targetFirst},{lastGroup,savedStates[lastGroup]}});
        currentToken=ReadMembers(probe,scrolledMembers);
        std::vector<MmsModelTrackV1> scrolledTracks;
        std::vector<MmsModelTrackLabelV1> scrolledLabels;
        const auto page=readTopology(currentToken.rowsRevision,scrolledTracks,scrolledLabels);
        Require(page.view.listScroll==2&&
                bool(scrolledTracks[2].flags&MMS_TIMELINE_COLLAPSED)==(targetFirst==0)&&
                bool(scrolledTracks[lastGroup].flags&MMS_TIMELINE_COLLAPSED)==(savedStates[lastGroup]==0),
                "scrolled-above and offscreen-below headers toggle in one batch without resetting scroll");
        checkPreserved(currentToken);
        SendMessageW(app.MainWindow(),WM_VSCROLL,SB_LINEUP,reinterpret_cast<LPARAM>(scroll));
        SendMessageW(app.MainWindow(),WM_VSCROLL,SB_LINEUP,reinterpret_cast<LPARAM>(scroll));
        currentToken=ReadMembers(probe,scrolledMembers);
        Require(model.boneListPos==0,"restore initial model scroll offset");
    }

    // Restore original expansion states in a single batch.
    ModelGroupStates restoreBatch;
    for(uint32_t g=2;g<groupCount;++g)restoreBatch.push_back({g,savedStates[g]});
    ChooseModelGroups(app,probe,currentToken,restoreBatch);
    ModelMembers restoredMembers;
    const auto restored=ReadMembers(probe,restoredMembers);
    Require(restored.rowsRevision!=currentToken.rowsRevision,"restoring group states advances row revision");
    std::vector<MmsModelTrackV1> restoredTracks;
    std::vector<MmsModelTrackLabelV1> restoredLabels;
    readTopology(restored.rowsRevision,restoredTracks,restoredLabels);
    for(uint32_t g=2;g<groupCount;++g)
        Require(uint32_t(mdl::DisplayGroups(raw)[g].flags!=0)==savedStates[g],"exact expansion state restored");
    checkPreserved(restored);

    Require(probe.geometryRelease(geometry.handle)==MMS_OK,"release timeline geometry after group checks");
    memberEvents.Stop();
    keyEvents.Stop();
    std::puts("Timeline DLL model groups PASS");
}
