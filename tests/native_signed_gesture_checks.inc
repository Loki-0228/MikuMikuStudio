namespace signed_gesture_checks {
namespace nf=negative_frames;
namespace n=negative_model_delete_target_checks;
namespace g=negative_global_delete_target_checks;
namespace m=model_delete_target_checks;
void Models() {
    for(unsigned mask=1;mask<4;++mask)for(bool display:{false,true})for(int frame:{-5,17}) {
        n::Fixture f,oracle;const auto selected=n::Seed(f,display),other=n::Seed(oracle,display);
        signed_key_move_checks::ModelSelectorRoot(f);signed_key_move_checks::ModelSelectorRoot(oracle);
        if(mask&1){signed_delete_model_checks::Mark(f,selected);signed_delete_model_checks::Mark(oracle,other);}
        if(!(mask&2)){nf::SelectRange(f.app.get(),0,0);nf::SelectRange(oracle.app.get(),0,0);}
        signed_delete_model_checks::Frame(f,frame);signed_delete_model_checks::Frame(oracle,frame);
        const n::Snapshot before(f);const auto keys=NegativeTestRecord(*f.app,nf::kPmmKey);
        {
            n::Owner owner(oracle.app.get());plugins::NativePoseTestBinding binding(*oracle.app,oracle.history);
            signed_key_move_checks::Commit(oracle.history,signed_key_move_checks::Plan(*oracle.app,oracle.history,3));
        }
        n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
        std::shared_ptr<plugins::HistoryChange> rejected;
        Check(plugins::PlanSignedGestureKeyMove(*f.app,f.history,3,rejected)==MMS_E_NOT_READY&&!rejected,
            "caller without an actual gesture obtained capture exemption");
        nf::BeginDrag(f.app.get());Check(nf::BoundDragActive(f.app.get()),"signed model gesture owns positive and negative selection");
        Check(plugins::PlanSignedKeyMove(*f.app,f.history,3,rejected)==MMS_E_NOT_READY&&!rejected,
            "ordinary move entered an active gesture");
        nf::Drag(f.app.get(),2);nf::Drag(f.app.get(),3);
        Check(before.Matches(f)&&nf::NativeDragOffset(f.app.get())==3,
            "signed model preview mutated live keys or failed to stage common offset");
        failAfter=0;nf::EndDrag(f.app.get());failAfter=-1;
        Check(f.history.UndoCount()==1&&!f.history.RedoCount(),"signed model release split the history record");
        m::PayloadsMatch(f,oracle);
        Check(m::Live(oracle).Matches(f)&&NegativeTestRecord(*f.app,nf::kPmmKey)==NegativeTestRecord(*oracle.app,nf::kPmmKey),
            "mouse model target differs from independently committed exact signed transaction");
        Check(f.history.History(false)==MMS_OK&&NegativeTestRecord(*f.app,nf::kPmmKey)==keys,"signed model gesture undo");
        nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),2);nf::Drag(f.app.get(),0);nf::EndDrag(f.app.get());
        Check(f.history.RedoCount()==1&&!f.history.UndoCount(),"return to press point consumed redo");
        Check(f.history.History(true)==MMS_OK,"signed model redo after empty gesture");
        nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),2);nf::CancelDrag(f.app.get());nf::EndDrag(f.app.get());
        Check(f.history.UndoCount()==1,"cancelled signed gesture committed");m::PayloadsMatch(f,oracle);
    }
}
void Globals() {
    for(unsigned mask=1;mask<4;++mask) {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();if(mask&1)f.Mark(1);
        nf::SelectRange(f.app.get(),(mask&2)?-10:0,(mask&2)?-10:0);
        plugins::NativePoseTestBinding binding(*f.app,f.history);const g::Snapshot before(f);
        nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),1000);
        const auto offset=nf::NativeDragOffset(f.app.get());
        Check(offset==((mask&2)?9:1000)&&before.Same(f),"global drag preview must honor frame-zero while allowing crossing stationary keys");
        failAfter=0;nf::EndDrag(f.app.get());failAfter=-1;
        Check(f.history.UndoCount()==1,"global signed release omitted history");
        if(mask&1)Check(f.app->CameraKeys()[1].frame==unsigned(12+offset)&&f.app->LightKeys()[1].frame==unsigned(12+offset),
            "global families received different clamped offsets");
        Check(f.history.History(false)==MMS_OK,"global gesture undo");
        const g::Snapshot restored(f);nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),2);
        f.app->LightKeys()[2].color[0]+=.125f;
        nf::Drag(f.app.get(),3);nf::EndDrag(f.app.get());
        Check(!f.history.UndoCount()&&f.history.RedoCount()==1,"changed source committed a stale mixed gesture");
        f.app->LightKeys()[2].color[0]-=.125f;
        Check(restored.Same(f),"cancelled stale gesture partially changed the other storage half");
    }
    // A fresh positive-only timeline must acquire a gesture even before any
    // negative key storage has been created for this app.
    global_key_delete_checks::Fixture f;f.ClearMarks();f.Mark(1);
    plugins::NativePoseTestBinding binding(*f.app,f.history);
    nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),3);nf::EndDrag(f.app.get());
    Check(f.history.UndoCount()==1&&f.app->CameraKeys()[1].frame==15,"positive-only fresh app fell through gesture admission");
    nf::Reset(f.app.get());
}
void OverlappingSlots() {
    global_key_delete_checks::Fixture f;
    auto& app=*f.app;
    plugins::NativePoseTestBinding binding(app,f.history);
    f.ClearMarks();
    const auto tracks=[&](auto visit){
        visit(app.CameraKeys());visit(app.LightKeys());visit(app.ShadowKeys());visit(app.GravityKeys());
        visit(app.AccessoryKeys(7));
    };
    for(unsigned i:{1u,2u})app.GravityKeys()[i].reserved1[0]=0;
    tracks([](auto* keys){
        std::swap(keys[1],keys[2]);
        keys[0].next=2;keys[2].next=1;keys[1].previous=2;
        keys[1].selected=keys[2].selected=1;
    });
    const auto original=[&]{
        Check(!nf::Count(&app),"both keys belong to positive storage");
        tracks([](const auto* keys){
            Check(keys[0].next==2&&keys[2].frame==12&&!keys[2].previous&&keys[2].next==1&&
                  keys[1].frame==31&&keys[1].previous==2&&!keys[1].next,"a returning key skips the reserved first slot");
        });
    };
    const auto moved=[&]{
        Check(nf::Count(&app)==5,"transfer one key from each track to negative storage");
        tracks([](const auto* keys){
            Check(keys[0].next==1&&keys[1].frame==12&&!keys[1].previous&&!keys[1].next&&!keys[2].frame,
                  "the survivor keeps its own slot at the vacated frame");
        });
    };
    // 12, 31 -> -7, 12 and back. On return the incoming key needs an
    // empty slot before the positive survivor has been visited.
    original();
    nf::BeginDrag(&app);nf::Drag(&app,-19);
    Check(nf::NativeDragOffset(&app)==-19,"preview an overlapping translation across zero");
    original();
    nf::EndDrag(&app);
    moved();
    nf::BeginDrag(&app);nf::Drag(&app,19);nf::EndDrag(&app);
    Check(f.history.UndoCount()==2,"publish one history entry per overlapping translation");
    original();
    Check(f.history.History(false)==MMS_OK,"undo mixed-slot return");
    moved();
    Check(f.history.History(true)==MMS_OK,"replay signed slot preservation");
    original();
    nf::Reset(&app);
}
void LifetimeAndFailure() {
    for(unsigned reason=0;reason<3;++reason) {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();f.Mark(1);
        plugins::NativePoseTestBinding binding(*f.app,f.history);const g::Snapshot before(f);
        nf::BeginDrag(f.app.get());nf::DeletionSelection selection;std::shared_ptr<const nf::MoveGesture> proof;
        Check(nf::QueryMoveGestureSelection(*f.app,f.history,selection,proof)==MMS_OK&&proof&&selection.positive&&selection.negative,
            "real gesture proof missing one signed selection");
        std::shared_ptr<plugins::HistoryChange> change;
        Check(plugins::PlanSignedGestureKeyMove(*f.app,f.history,3,change)==MMS_OK&&change,"prepare externally held gesture candidate");
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
        Check(f.history.PrepareNative("Gesture lifetime",change,token)==MMS_OK,"hold gesture transaction before cancellation");
        if(reason==0)nf::CancelDrag(f.app.get());
        else if(reason==1)nf::BeginDrag(f.app.get());
        else nf::EndDrag(f.app.get()); // No sampled movement: release is not a commit permit.
        Check(!proof->IsCurrent()&&f.history.CommitNative(std::move(token))==MMS_E_STALE&&before.Same(f),
            "retained proof kept a cancelled/replaced/empty gesture publishable");
        nf::CancelDrag(f.app.get());
    }
    {
        n::Fixture f;const auto selected=n::Seed(f,true);signed_key_move_checks::ModelSelectorRoot(f);
        signed_delete_model_checks::Mark(f,selected);bone_key_move_checks::Author(f);
        auto author=bone_curve::AuthoringState::Capture(f.first.raw());bone_curve::Tracks tracks;
        Check(author->Read(0,tracks),"read sparse authored clamp source");
        tracks[1].keys[1].frame=int(f.first.m->boneKeys[selected.bones[1]].frame)+5;
        Check(author->Replace(0,tracks,bone_key_move_checks::View(f.first)),"place hidden point just after selected native key");
        auto publish=bone_curve::AuthoringRestore::Prepare(f.first.raw(),*author);
        Check(publish&&publish->Publish(),"publish sparse clamp source");
        n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);const n::Snapshot before(f);
        nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),1000);
        Check(nf::NativeDragOffset(f.app.get())==4&&before.Matches(f),
            "shared mouse clamp crossed a stationary authored-only bone point");
        nf::CancelDrag(f.app.get());
    }
    bool success=false;
    for(int allocation=0;allocation<4096&&!success;++allocation) {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();f.Mark(1);
        plugins::NativePoseTestBinding binding(*f.app,f.history);const g::Snapshot before(f);
        nf::BeginDrag(f.app.get());failAfter=allocation;nf::Drag(f.app.get(),3);failAfter=-1;
        Check(before.Same(f)&&nf::BoundDragActive(f.app.get()),"failed mixed sample changed source or relinquished ownership");
        success=nf::NativeDragOffset(f.app.get())==3;
        failAfter=0;nf::EndDrag(f.app.get());failAfter=-1;
        if(success)Check(f.history.UndoCount()==1&&f.app->CameraKeys()[1].frame==15&&nf::CellSelected(f.app.get(),-7,1),
            "successful fault sweep release did not publish both halves");
        else Check(before.Same(f),"failed mixed sample partially published on release");
    }
    Check(success,"mixed gesture allocation sweep never reached publication");
    {
        global_key_delete_checks::Fixture f;f.ClearMarks();f.Mark(1);
        plugins::NativePoseTestBinding binding(*f.app,f.history);const auto before=f.FullDigest();
        f.app->SelectionBoxDragging()=1;f.app->TimelineSelectionChanged()=1;
        failAfter=0;nf::BeginDrag(f.app.get());failAfter=-1;
        Check(nf::BoundDragActive(f.app.get()),"first positive-only state allocation failure exposed legacy mouse writes");
        nf::Drag(f.app.get(),3);nf::EndDrag(f.app.get());
        f.app->SelectionBoxDragging()=f.app->TimelineSelectionChanged()=0;
        Check(f.FullDigest()==before&&!f.history.UndoCount(),"positive-only allocation failure changed native keys");
        nf::Reset(f.app.get());
    }
}
void ModelPreviewMaps() {
    n::Fixture f;const auto selected=n::Seed(f,true);signed_key_move_checks::ModelSelectorRoot(f);
    signed_delete_model_checks::Mark(f,selected);
    n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
    auto renderer=std::make_unique<D3DRenderer>();auto* oldRenderer=f.app->Renderer();f.app->Renderer()=renderer.get();
    renderer->screenWidth=900;renderer->screenHeight=700;f.app->SidebarWidth()=600;
    f.app->state.timelineStartFrame=0;f.first.m->boneListSelLine=4;
    f.app->SelectionBoxDragging()=1;f.app->TimelineSelectionChanged()=1;
    const n::Snapshot before(f);
    nf::BeginDrag(f.app.get());nf::Drag(f.app.get(),3);PanelPaint(f.app.get());
    const auto bone=selected.bones[1],morph=selected.morphs[1],display=selected.displays[1];
    Check(nf::NativeDragOffset(f.app.get())==3&&before.Matches(f),"model paint changed private gesture source");
    Check(f.app->state.rowHitBone[200*(f.first.m->boneKeys[bone].frame+3)+1]==int(bone)&&
          f.app->state.rowHitMorph[200*(f.first.m->morphKeys[morph].frame+3)+3]==int(morph)&&
          f.app->state.rowHitIk[200*(f.first.m->displayKeys[display].frame+3)+4]==int(display),
          "bone/morph/display hit maps do not follow private positive preview");
    nf::CancelDrag(f.app.get());f.app->SelectionBoxDragging()=f.app->TimelineSelectionChanged()=0;
    f.app->Renderer()=oldRenderer;
}
void RootOffsets() {
    std::vector<int> offsets;
    for(unsigned mask=0;mask<1024;++mask) {
        offsets.clear();
        for(int bit=0;bit<10;++bit)if(mask&(1u<<bit))offsets.push_back(bit<5?bit-5:bit-4);
        for(int frame=-6;frame<=6;++frame) {
            auto expected=frame;
            while(std::binary_search(offsets.begin(),offsets.end(),expected))expected+=expected>0?-1:1;
            Check(nf::SkipFixedRoot(offsets,frame)==expected,"skip consecutive zero-frame collisions toward the anchor");
        }
    }
    offsets={1-INT32_MAX,2-INT32_MAX,INT32_MAX-2,INT32_MAX-1};
    Check(nf::SkipFixedRoot(offsets,1-INT32_MAX)==3-INT32_MAX&&
          nf::SkipFixedRoot(offsets,INT32_MAX-1)==INT32_MAX-3,"root collision runs at signed frame limits");
}
void Run(){RootOffsets();Models();Globals();OverlappingSlots();LifetimeAndFailure();ModelPreviewMaps();}
}
