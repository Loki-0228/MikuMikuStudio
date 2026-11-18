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
void Run(){Globals();Models();Authors();}
}
