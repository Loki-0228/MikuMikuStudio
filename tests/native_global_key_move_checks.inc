// Included after the global deletion helpers; all plans use production storage.
namespace global_key_move_checks {
using namespace global_key_delete_checks;
using Fixture = global_key_delete_checks::Fixture;
using Move = plugins::GlobalKeyDeletion;
std::shared_ptr<Move> PlanMove(Fixture& f,int offset) {
    std::shared_ptr<Move> result;
    Check(plugins::PlanSignedGlobalKeyMove(*f.app,offset,result)==MMS_OK,"global move prepares all marked families");
    return result;
}
template<class K>void OnlyFrames(K* actual,const std::vector<K>& original,int offset) {
    auto expected=original;
    for(unsigned i=1;i<expected.size();++i)if(expected[i].selected)expected[i].frame+=offset;
    Check(GlobalRegistrationSame(actual,expected),"global move changed non-frame payload, links, root or selection bytes");
}
void AllFamilies() {
    for(const auto mode:{Mode::AllOperations,Mode::ExplicitOnly})for(int offset:{-5,6}) {
        Fixture f;f.history.SetMode(mode);f.Mark(0);f.Mark(1);
        const Keys before(*f.app);const auto pose=Pose(f);const auto digest=f.FullDigest();const auto last=f.app->LastRegisteredFrame();
        auto move=PlanMove(f,offset);Check(move&&f.FullDigest()==digest,"global move planning mutated live source");
        Commit(f,move);
        OnlyFrames(f.app->CameraKeys(),before.camera,offset);OnlyFrames(f.app->LightKeys(),before.light,offset);
        OnlyFrames(f.app->ShadowKeys(),before.shadow,offset);OnlyFrames(f.app->GravityKeys(),before.gravity,offset);
        for(unsigned slot=0;slot<255;++slot)OnlyFrames(f.app->AccessoryKeys(slot),before.accessories[slot],offset);
        Check(Pose(f)==pose&&f.history.UndoCount()==1&&f.app->LastRegisteredFrame()==(std::max)(last,unsigned(12+offset)),
              "global move did not retain unsaved pose or publish one node and maximum");
        const Keys after(*f.app);
        f.app->CurrentFrame()=23;
        Check(f.history.History(false)==MMS_OK&&before.Same(*f.app)&&Pose(f)==pose&&f.app->LastRegisteredFrame()==last,
              "global move undo lost source bytes or maximum");
        Check(f.history.History(true)==MMS_OK&&after.Same(*f.app)&&Pose(f)==pose&&f.app->CurrentFrame()==23,
              "global move redo changed independent playhead or pose");
    }
    Fixture f;f.Mark(1);f.Mark(2);const Keys before(*f.app);Commit(f,PlanMove(f,100));
    OnlyFrames(f.app->CameraKeys(),before.camera,100);OnlyFrames(f.app->GravityKeys(),before.gravity,100);
    Check(f.app->LastRegisteredFrame()==131&&f.history.History(false)==MMS_OK&&before.Same(*f.app),
          "adjacent selected rows lost relative spacing or undo");
    f.ClearMarks();f.Mark(0);const auto digest=f.FullDigest();
    Check(!PlanMove(f,3)&&!PlanMove(f,0)&&f.FullDigest()==digest&&f.history.RedoCount()==1,
          "root-only or zero-offset move reset roots or consumed redo");
}
void FailureAndBudget() {
    Fixture f;f.Mark(1);const auto digest=f.FullDigest();std::shared_ptr<Move> move;
    for(int offset:{-12,-13,19,20,INT_MAX,INT_MIN})
        Check(plugins::PlanSignedGlobalKeyMove(*f.app,offset,move)==MMS_E_ARGUMENT&&!move&&f.FullDigest()==digest,
              "colliding, cross-zero or overflowing exact offset partly moved a family");
    move=PlanMove(f,3);std::unique_ptr<plugins::PreparedGlobalKeyDeletion> ready;
    std::uint64_t tiny=1;
    Check(move->PrepareSignedBudgeted(true,tiny,ready)==MMS_E_MEMORY&&!ready&&tiny==1&&f.FullDigest()==digest,
          "move preparation ignored budget or altered balance on failure");
    std::uint64_t bytes=64ull*1024*1024;
    Check(move->PrepareSignedBudgeted(true,bytes,ready)==MMS_OK&&ready&&ready->IsCurrent()&&bytes<64ull*1024*1024,
          "monotone move budget preparation failed");
    f.app->LightKeys()[2].color[0]+=.1f;
    Check(!ready->IsCurrent(),"later family mutation did not invalidate prepared global move");
    ready.reset();
    bool success=false;
    for(long allocation=0;allocation<1500&&!success;++allocation) {
        Fixture fresh;fresh.Mark(1);const auto before=fresh.FullDigest();
        failAfter=allocation;const auto result=plugins::PlanSignedGlobalKeyMove(*fresh.app,3,move);failAfter=-1;
        Check(fresh.FullDigest()==before,"move allocation failure mutated source");
        if(result==MMS_OK){success=true;Check(bool(move),"allocation sweep returned empty success");}
        else Check(result==MMS_E_MEMORY&&!move,"move allocation failure returned partial plan");
    }
    Check(success,"global move allocation sweep did not complete");
    Fixture prepare;prepare.Mark(1);move=PlanMove(prepare,3);success=false;
    for(long allocation=0;allocation<2500&&!success;++allocation) {
        const auto before=prepare.FullDigest();bytes=64ull*1024*1024;
        failAfter=allocation;const auto result=move->PrepareSignedBudgeted(true,bytes,ready);failAfter=-1;
        Check(prepare.FullDigest()==before,"move candidate failure published partial family");
        if(result==MMS_OK){success=true;Check(ready&&ready->IsCurrent(),"prepared move sweep source stale");}
        else Check(result==MMS_E_MEMORY&&!ready&&bytes==64ull*1024*1024,"failed candidate consumed budget or returned partial output");
    }
    Check(success,"move candidate allocation sweep did not complete");
    ready.reset();prepare.app->CurrentFrame()=-4;move=PlanMove(prepare,3);bytes=64ull*1024*1024;
    const auto pose=Pose(prepare);
    Check(move->PrepareSignedBudgeted(true,bytes,ready)==MMS_OK&&ready->ZeroTargets().size()==6,
          "signed move did not provide all global zero-frame dependencies");
    failAfter=0;ready->Publish();failAfter=-1;
    Check(Pose(prepare)==pose&&prepare.app->CurrentFrame()==-4,"positive participant overwrote negative-playhead pose");
}
void Authors() {
    for(const auto kind:{Kind::Camera,Kind::Light,Kind::Shadow,Kind::Gravity,Kind::Accessory}) {
        Fixture f;const int slot=kind==Kind::Accessory?7:0;
        auto channels=Read(f,kind,slot);const unsigned lane=kind==Kind::Shadow?1:0;
        auto& keys=channels[lane].track.keys;
        for(auto& key:keys){key.tangent=animation_curve::Tangent::Free;key.inSlope=.0013;key.outSlope=.0027;}
        std::wstring error;
        if(kind==Kind::Camera){std::size_t inserted=0;
            Check(curve_host::InsertPreservingShape(channels,1,6,inserted,error),"seed exact native camera interval");
            channels[7].track.keys.front().value=45.25;
        }
        Check(curve_host::Write(*f.app,kind,slot,channels,error),"publish authored move source");
        const auto before=Read(f,kind,slot);f.ClearMarks();
        const auto mark=[](auto* pool){for(unsigned i=0;;i=pool[i].next){if(pool[i].frame==12)pool[i].selected=3;if(!pool[i].next)break;}};
        switch(kind){case Kind::Camera:mark(f.app->CameraKeys());break;case Kind::Light:mark(f.app->LightKeys());break;
            case Kind::Shadow:mark(f.app->ShadowKeys());break;case Kind::Gravity:mark(f.app->GravityKeys());break;
            default:mark(f.app->AccessoryKeys(7));break;}
        const auto move=PlanMove(f,3);
        std::uint64_t remaining=UINT64_MAX;std::unique_ptr<plugins::PreparedGlobalKeyDeletion> measured;
        Check(move->PrepareSignedBudgeted(true,remaining,measured)==MMS_OK&&measured&&measured->IsCurrent(),
              "authored move budget measurement failed");
        const auto charge=UINT64_MAX-remaining;measured.reset();remaining=charge-1;
        Check(move->PrepareSignedBudgeted(true,remaining,measured)==MMS_E_MEMORY&&!measured&&remaining==charge-1,
              "one-byte-short authored move admitted or consumed caller budget");
        remaining=charge;
        Check(move->PrepareSignedBudgeted(true,remaining,measured)==MMS_OK&&remaining==0&&measured->IsCurrent(),
              "exact authored move preparation budget failed");
        measured.reset();
        Commit(f,move);const auto after=Read(f,kind,slot);
        remaining=UINT64_MAX;
        Check(move->PrepareSignedBudgeted(false,remaining,measured)==MMS_OK&&measured&&measured->IsCurrent(),
              "authored undo preparation budget failed");
        measured.reset();
        for(unsigned c=0;c<before.size();++c){const auto& a=before[c];const auto& b=after[c];
            Check(a.track.keys.size()==b.track.keys.size()&&a.nativeControls==b.nativeControls&&
                  a.interpolationGroup==b.interpolationGroup&&a.preservedCameraIntervals.size()==b.preservedCameraIntervals.size(),
                  "move lost authored lanes, native controls or exact camera slices");
            if(!a.controlGeometry.empty())Check(a.controlGeometry.front()==b.controlGeometry.front(),"move changed unused root geometry");
            for(unsigned i=1;i<a.track.keys.size();++i)for(unsigned step=0;step<=20;++step){
                const double t=double(step)/20;const double x=a.track.keys[i-1].frame+(a.track.keys[i].frame-a.track.keys[i-1].frame)*t;
                const double y=b.track.keys[i-1].frame+(b.track.keys[i].frame-b.track.keys[i-1].frame)*t;
                const auto sample=[](const auto& channel,double frame){return channel.sample?channel.sample(channel,frame):animation_curve::Evaluate(channel.track,frame);};
                Check(std::abs(sample(a,x).value-sample(b,y).value)<1e-5,"move changed normalized authored or native camera sample");
            }
        }
        Check(f.history.History(false)==MMS_OK&&Same(Read(f,kind,slot),before),"move undo did not restore exact authored source");
        Check(f.history.History(true)==MMS_OK&&Same(Read(f,kind,slot),after),"move redo did not restore exact authored target");
    }
}
}
void NativeGlobalKeyMoveChecks(){global_key_move_checks::AllFamilies();global_key_move_checks::FailureAndBudget();global_key_move_checks::Authors();}
