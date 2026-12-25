namespace key_move_source_checks {
namespace g = negative_global_delete_target_checks;
namespace n = negative_model_delete_target_checks;
constexpr std::uint64_t allowance = 64ull * 1024 * 1024;
template<class Capture, class Unchanged>
void Budgets(Capture capture, Unchanged unchanged) {
    std::unique_ptr<plugins::KeyMoveSource> guard;
    auto remaining = allowance;
    auto r = capture(remaining, guard);
    if(r)std::fprintf(stderr,"move source initial result=%d\n",int(r));
    Check(r == MMS_OK && guard && guard->IsCurrent() && remaining < allowance, "capture complete native move source");
    Check(unchanged(), "source capture changed live scene or authoring");
    failAfter=0;const bool current=guard->IsCurrent();failAfter=-1;
    Check(current,"source validation allocated");
    guard.reset();
    const auto required = allowance - remaining;
    remaining = required - 1;
    Check(capture(remaining,guard)==MMS_E_MEMORY && !guard && remaining==required-1 && unchanged(),
        "source capture budget failure changed scene or balance");
    remaining = required;
    Check(capture(remaining,guard)==MMS_OK && guard && !remaining && unchanged(), "exact native source allowance");
    // Failure must also clear a previous successful output.
    remaining=1;
    Check(capture(remaining,guard)==MMS_E_MEMORY && !guard && remaining==1 && unchanged(),"stale output survived source refusal");
    bool success=false;
    for(int allocation=0;allocation<4096&&!success;++allocation) {
        remaining=allowance;failAfter=allocation;r=capture(remaining,guard);failAfter=-1;
        if(r==MMS_OK){success=true;Check(guard&&guard->IsCurrent(),"allocation sweep returned invalid source");}
        else Check(r==MMS_E_MEMORY&&!guard&&remaining==allowance,"allocation failure escaped source transaction");
        guard.reset();Check(unchanged(),"failed source capture changed scene");
    }
    Check(success,"source capture allocation sweep never succeeded");
}
void Globals() {
    g::Fixture f;g::SeedMixed(f);f.ClearMarks();
    const auto before=f.FullDigest();
    auto capture=[&](auto& bytes,auto& guard){return plugins::CaptureGlobalKeyMoveSource(*f.app,bytes,guard);};
    Budgets(capture,[&]{return f.FullDigest()==before;});
    std::unique_ptr<plugins::KeyMoveSource> guard;
    auto fresh=[&]{auto bytes=allowance;Check(capture(bytes,guard)==MMS_OK&&guard->IsCurrent(),"capture global gesture origin");};
    fresh();f.app->LightKeys()[2].color[0]+=.125f;
    Check(!guard->IsCurrent(),"unmarked stationary native payload did not invalidate press source");
    f.app->LightKeys()[2].color[0]-=.125f;
    fresh();f.app->CameraKeys()[1].selected=1;
    Check(!guard->IsCurrent(),"new positive selection did not invalidate press source");
    f.app->CameraKeys()[1].selected=0;
    fresh();f.app->CameraPositionX()+=1;
    Check(!guard->IsCurrent(),"live unregistered global draft did not invalidate press source");
    f.app->CameraPositionX()-=1;
    fresh();auto* pool=f.app->GravityKeys();f.app->GravityKeys()=nullptr;
    Check(!guard->IsCurrent(),"missing global pool did not invalidate press source");f.app->GravityKeys()=pool;
    fresh();++f.app->LastRegisteredFrame();Check(!guard->IsCurrent(),"global range metadata change ignored");--f.app->LastRegisteredFrame();
    fresh();f.app->AdvanceSceneGeneration();Check(!guard->IsCurrent(),"scene replacement reused press snapshot");
}
void AccessoryPools() {
    // Four copies of the four global tracks and 27 accessory tracks at
    // PMM's default capacity alone exceed the 64 MiB press budget.
    struct Fixture : g::Fixture {
        std::array<mdl::AccessoryRecord,25> extra{};
        Fixture() {
            ClearMarks();
            app->CurrentFrame()=0;
            app->LastRegisteredFrame()=33;
            Check(mdl::KeyPoolEnsure(app->CameraKeys(),mdl::kTimelineKeyCapacity)&&
                  mdl::KeyPoolEnsure(app->LightKeys(),mdl::kTimelineKeyCapacity)&&
                  mdl::KeyPoolEnsure(app->ShadowKeys(),mdl::kTimelineKeyCapacity)&&
                  mdl::KeyPoolEnsure(app->GravityKeys(),mdl::kTimelineKeyCapacity),
                  "retain the four full-sized global pools during the accessory drag");
            for(unsigned i=0;i<extra.size();++i){
                auto& object=extra[i];
                object.parentModel=-1;
                object.scale=object.opacity=1;
                app->AccessorySlot(9+i)=&object;
                plugins::SceneObjectIdentity(&object);
            }
            for(unsigned slot=7;slot<=33;++slot){
                auto& keys=app->AccessoryKeys(slot);
                Check(mdl::KeyPoolEnsure(keys,mdl::kTimelineKeyCapacity),"allocate a PMM-sized accessory track");
                global_key_delete_checks::Chain(keys);
                for(unsigned k=0;k<3;++k){
                    keys[k].frame=k==0?0:k==1?4:slot;
                    keys[k].parentModel=-1;
                    keys[k].scale=keys[k].opacity=1;
                    keys[k].position[0]=float(slot)+float(k)*.25f;
                    keys[k].selected=k==1;
                }
            }
            // The final track has holes rather than a contiguous prefix.
            auto* sparse=app->AccessoryKeys(33);
            sparse[9999]=sparse[2];sparse[2]={};sparse[1].next=9999;
            auto* moved=app->AccessoryKeys(32);
            moved[9]=moved[1];moved[1]={};moved[0].next=9;moved[2].previous=9;
        }
        ~Fixture() {
            history.Reset();history.Collect();
            for(unsigned i=0;i<extra.size();++i){
                plugins::ForgetSceneObject(&extra[i]);
                app->AccessorySlot(9+i)=nullptr;
            }
        }
    } f;
    auto& app=*f.app;
    auto bytes=allowance;
    std::unique_ptr<plugins::KeyMoveSource> guard;
    Check(plugins::CaptureGlobalKeyMoveSource(app,bytes,guard)==MMS_OK&&guard&&guard->IsCurrent(),
          "the full multi-accessory press fits the native gesture budget");
    std::printf("Multi-accessory press: %llu bytes charged\n",static_cast<unsigned long long>(allowance-bytes));
    auto& tail=app.AccessoryKeys(7)[9999];
    tail.reservedSelection[1]=23;
    Check(!guard->IsCurrent(),"a changed reserved byte in an implicit spare slot invalidates the press");
    tail.reservedSelection[1]=0;
    Check(guard->IsCurrent(),"restoring the spare slot restores exact source equality");
    guard.reset();
    const auto expect=[&](unsigned frame){
        for(unsigned slot=7;slot<=33;++slot){
            const auto* keys=app.AccessoryKeys(slot);
            const unsigned last=slot==33?9999:2;
            const auto first=keys[0].next;
            Check(first&&first<mdl::KeyPoolCapacity(keys)&&keys[first].frame==frame&&keys[first].selected&&keys[first].next==last&&
                  keys[last].frame==slot&&keys[last].previous==first&&keys[last].position[0]==float(slot)+.5f&&
                  keys[first].position[0]==float(slot)+.25f&&keys[first].scale==1&&keys[first].opacity==1&&keys[first].parentModel==-1,
                  "all 27 tracks retain their sparse slots, spacing and neighbours");
        }
    };
    plugins::NativePoseTestBinding binding(app,f.history);
    negative_frames::BeginDrag(&app);negative_frames::Drag(&app,3);
    Check(negative_frames::NativeDragOffset(&app)==3&&!f.history.UndoCount(),
          "private group preview is not clamped by the nearest accessory neighbour");
    expect(4);
    negative_frames::Drag(&app,2);
    Check(negative_frames::NativeDragOffset(&app)==2&&!f.history.UndoCount(),
          "returning preview offset before release keeps source untouched");
    expect(4);
    negative_frames::EndDrag(&app);
    Check(f.history.UndoCount()==1,"commit the complete group in one history entry");
    Check(app.AccessoryKeys(32)[0].next==9,"a same-side move preserves the sparse selected slot");
    expect(6);
    tail.position[2]=.5f;
    Check(f.history.History(false)==MMS_E_STALE&&f.history.UndoCount()==1,
          "a newly occupied part of a previously empty tail blocks undo atomically");
    expect(6);
    tail.position[2]=0;
    Check(f.history.History(false)==MMS_OK,"undo all PMM-sized tracks");
    expect(4);
    Check(f.history.History(true)==MMS_OK,"redo all PMM-sized tracks");
    expect(6);
    negative_frames::BeginDrag(&app);negative_frames::Drag(&app,-8);
    Check(negative_frames::NativeDragOffset(&app)==-8,"all 27 PMM-sized tracks preview a signed move");
    negative_frames::EndDrag(&app);
    Check(f.history.UndoCount()==2&&negative_frames::Count(&app)==27,
          "one transaction moves all accessories to negative storage");
    for(unsigned slot=7;slot<=33;++slot){
        const auto* keys=app.AccessoryKeys(slot);
        const unsigned last=slot==33?9999:2;
        Check(keys[0].next==last&&!keys[last].previous&&keys[last].frame==slot&&!keys[last].selected,
              "crossing zero preserves every stationary sparse neighbour");
    }
    Check(f.history.History(false)==MMS_OK&&!negative_frames::Count(&app),"undo full-size signed accessory move");
    Check(app.AccessoryKeys(32)[0].next==9,"undo recreates the sparse source slot");
    expect(6);
    Check(f.history.History(true)==MMS_OK&&negative_frames::Count(&app)==27,"redo full-size signed accessory move");
    negative_frames::BeginDrag(&app);negative_frames::Drag(&app,8);negative_frames::EndDrag(&app);
    Check(f.history.UndoCount()==3&&!negative_frames::Count(&app),"move the full group back over zero");
    expect(6);
}
void Models() {
    n::Fixture f;n::Seed(f,true);signed_key_move_checks::ModelSelectorRoot(f);
    n::Owner owner(f.app.get());const n::Snapshot before(f);
    auto capture=[&](auto& bytes,auto& guard){return plugins::CaptureModelKeyMoveSource(*f.app,0,bytes,guard);};
    Budgets(capture,[&]{return before.Matches(f);});
    std::unique_ptr<plugins::KeyMoveSource> guard;
    auto fresh=[&]{auto bytes=allowance;const auto r=capture(bytes,guard);if(r)std::fprintf(stderr,"model source result=%d\n",int(r));Check(r==MMS_OK&&guard->IsCurrent(),"capture model gesture origin");};
    fresh();f.first.m->boneKeys[0].position[0]+=1;
    Check(!guard->IsCurrent(),"bone root edit did not invalidate source");f.first.m->boneKeys[0].position[0]-=1;
    fresh();f.first.m->morphKeys[0].value+=.125f;
    Check(!guard->IsCurrent(),"morph root edit did not invalidate source");f.first.m->morphKeys[0].value-=.125f;
    fresh();f.first.m->displayKeys[0].allocated^=1;
    Check(!guard->IsCurrent(),"display mark edit did not invalidate source");f.first.m->displayKeys[0].allocated^=1;
    fresh();f.first.m->displayKeys[0].ikStates[0]^=1;
    Check(!guard->IsCurrent(),"nested display IK payload changed under source guard");f.first.m->displayKeys[0].ikStates[0]^=1;
    fresh();auto* parent=f.app->ModelSlot(1);f.app->ModelSlot(1)=nullptr;
    Check(!guard->IsCurrent(),"missing registered model parent was accepted");f.app->ModelSlot(1)=parent;
    fresh();f.firstOrder[0].linkedModel=-1;
    Check(!guard->IsCurrent(),"live model selector changed under press source");
}
void Authors() {
    {
        n::Fixture f;n::Seed(f,true);signed_key_move_checks::ModelSelectorRoot(f);
        bone_key_move_checks::Author(f);
        n::Owner owner(f.app.get());const n::Snapshot before(f);
        auto bytes=allowance;std::unique_ptr<plugins::KeyMoveSource> guard;
        Check(plugins::CaptureModelKeyMoveSource(*f.app,0,bytes,guard)==MMS_OK&&guard->IsCurrent()&&before.Matches(f),
            "hidden bone author capture modified source");
        auto author=bone_curve::AuthoringState::Capture(f.first.raw());bone_curve::Tracks tracks;
        Check(author->Read(0,tracks),"read captured bone author");tracks[1].keys[1].value+=.125;
        const auto native=RegistrationKeys(f.first);
        Check(author->Replace(0,tracks,bone_key_move_checks::View(f.first)),"change only hidden bone point");
        auto target=bone_curve::AuthoringRestore::Prepare(f.first.raw(),*author);
        Check(target&&target->Publish()&&SameRegistrationKeys(f.first,native)&&!guard->IsCurrent(),
            "hidden bone author changed without native proxy but guard stayed current");
    }
    {
        MorphKeyFixture f;morph_key_move_checks::Seed(f);auto author=morph_key_move_checks::Author(f);
        auto bytes=allowance;std::unique_ptr<plugins::KeyMoveSource> guard;
        Check(plugins::CaptureModelKeyMoveSource(*f.app,0,bytes,guard)==MMS_OK&&guard->IsCurrent(),"capture hidden morph author");
        const auto native=std::vector<mdl::MorphKey>(f.first.m->morphKeys,f.first.m->morphKeys+mdl::MorphKeyCapacity(f.first.m->morphKeys));
        author.track.keys[2].value+=.125;std::string error;morph_curve::AuthoredLayers layers;
        Check(morph_curve::RebuildLayers(f.first.raw(),{author},layers,error),"replace hidden morph author");
        morph_curve::SwapLayers(f.first.raw(),layers);
        Check(!std::memcmp(native.data(),f.first.m->morphKeys,native.size()*sizeof(mdl::MorphKey))&&!guard->IsCurrent(),
            "hidden morph author changed without proxy but source guard stayed current");
    }
    {
        g::Fixture f;g::SeedMixed(f,true);f.ClearMarks();const g::Snapshot before(f);
        auto bytes=allowance;std::unique_ptr<plugins::KeyMoveSource> guard;
        Check(plugins::CaptureGlobalKeyMoveSource(*f.app,bytes,guard)==MMS_OK&&guard->IsCurrent()&&before.Same(f),
            "global authored source capture changed pristine state");
        auto channels=global_key_delete_checks::Read(f,curve_host::Kind::Light,0);channels[0].track.keys.front().outSlope+=.001;
        std::wstring error;Check(curve_host::Write(*f.app,curve_host::Kind::Light,0,channels,error),"change global author after press");
        Check(!guard->IsCurrent(),"authored global edit did not invalidate press source");
    }
}
void Run(){Globals();AccessoryPools();Models();Authors();}
}
