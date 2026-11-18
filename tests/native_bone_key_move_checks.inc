namespace bone_key_move_checks {
using Move=plugins::BoneKeyDeletion;
void Seed(BoneRegistrationFixture& f) {
    TransformSeed(f.first);TransformSeed(f.second);f.app->CurrentFrame()=15;
    for(auto* model:{&f.first,&f.second}) {
        for(unsigned slot:{0u,1u,6u,7u,3u})model->m->boneKeys[slot].allocated=3;
        model->m->boneKeys[6].rotation[3]=2; // Exact byte preservation, not normalization.
        model->m->morphKeys[0].allocated=5;model->m->displayKeys[0].allocated=6;
    }
}
std::shared_ptr<Move> Plan(BoneRegistrationFixture& f,int offset) {
    std::shared_ptr<Move> move;
    Check(plugins::PlanSignedBoneKeyMove(*f.app,0,offset,move)==MMS_OK,"bone frame-only move plan");return move;
}
void Commit(BoneRegistrationFixture& f,const std::shared_ptr<Move>& move) {
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(f.history.PrepareNative("Move bone keys",move,token,plugins::SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK,
        "prepare bone move common history");
    Check(CommitRegistrationNoAllocation(f.history,std::move(token))==MMS_OK,"bone move allocation-free commit");
}
bone_curve::NativeKeyView View(Fixture& f) {
    return {&f,mdl::BoneKeyCapacity(f.m->boneKeys),
        [](const void* p,std::uint32_t slot)noexcept->const mdl::BoneKey* {
            const auto& f=*static_cast<const Fixture*>(p);return slot<mdl::BoneKeyCapacity(f.m->boneKeys)?&f.m->boneKeys[slot]:nullptr;},
        [](const void* p,std::uint32_t slot,bone_scale::Matrix& scale,bone_scale::Curve& curve)noexcept {
            const auto& f=*static_cast<const Fixture*>(p);const auto* raw=reinterpret_cast<const unsigned char*>(f.m.get());
            scale=bone_scale::Key(raw,int(slot));curve=bone_scale::KeyCurve(raw,int(slot));return true;}};
}
void Author(BoneRegistrationFixture& f) {
    bone_curve::Tracks tracks;
    for(unsigned lane=0;lane<9;++lane) {
        const std::vector<int> frames=lane==1?std::vector<int>{0,15,40}:std::vector<int>{0,10,30,40};
        for(int frame:frames) {
            animation_curve::Key key;key.frame=frame;key.value=lane>=6?1:frame*.123456789123;
            if(lane==4)key.value=frame*72.;
            key.tangent=animation_curve::Tangent::Free;key.interpolation=animation_curve::Interpolation::Bezier;
            key.inWeight=.21;key.outWeight=.29;key.inSlope=lane>=6?0:.012345678901;key.outSlope=lane>=6?0:.023456789012;
            tracks[lane].keys.push_back(key);
        }
    }
    auto authors=bone_curve::AuthoringState::Capture(f.first.raw());
    Check(authors->Replace(0,tracks,View(f.first)),"install sparse high-precision bone author with hidden frame");
    auto publish=bone_curve::AuthoringRestore::Prepare(f.first.raw(),*authors);
    Check(publish&&publish->Publish(),"publish test author without modifying native proxy");
}
void PayloadAndHistory() {
    for(auto mode:{plugins::SharedHistory::RecordingMode::AllOperations,plugins::SharedHistory::RecordingMode::ExplicitOnly})for(int offset:{-5,3}) {
        BoneRegistrationFixture f;Seed(f);Check(f.history.SetMode(mode)==MMS_OK,"bone move history mode");
        const auto keys=RegistrationKeys(f.first);const auto bones=f.first.bones;
        const auto scales=bone_scale::AuthoringState::Capture(f.first.raw());
        const auto digest=f.first.Digest(),ring=PoseRingDigest(f.first);auto expected=keys;
        for(unsigned slot=2;slot<expected.size();++slot)if(expected[slot].allocated)expected[slot].frame+=offset;
        auto move=Plan(f,offset);Check(move&&f.first.Digest()==digest,"bone planning changed live state");Commit(f,move);
        Check(SameRegistrationKeys(f.first,expected)&&scales.Equals(bone_scale::AuthoringState::Capture(f.first.raw()))&&
            !std::memcmp(bones.data(),f.first.bones.data(),sizeof(bones)),"bone move changed non-frame bytes, scale or dirty draft");
        Check(f.first.m->morphKeys[0].allocated==5&&f.first.m->displayKeys[0].allocated==6&&
            f.first.m->maxFrame==40&&f.first.m->searchCursor==17&&PoseRingDigest(f.first)==ring&&f.history.UndoCount()==1,
            "bone move touched sibling selection, aggregate metadata or old undo ring");
        Check(f.history.History(false)==MMS_OK&&SameRegistrationKeys(f.first,keys),"bone move undo exact native bytes");
        Check(f.history.History(true)==MMS_OK&&SameRegistrationKeys(f.first,expected),"bone move redo exact native bytes");
        f.first.m->boneKeys[0].allocated=19;f.first.m->boneKeys[6].allocated=20;
        Check(f.history.History(false)==MMS_OK&&f.history.History(true)==MMS_OK&&
            f.first.m->boneKeys[0].allocated==19&&f.first.m->boneKeys[6].allocated==20,"bone move replay restored obsolete marks");
    }
    BoneRegistrationFixture f;Seed(f);Commit(f,Plan(f,3));Check(f.history.History(false)==MMS_OK,"seed bone redo");
    for(unsigned slot=2;slot<32;++slot)f.first.m->boneKeys[slot].allocated=0;
    const auto digest=f.first.Digest();Check(!Plan(f,3)&&!Plan(f,0)&&f.first.Digest()==digest&&f.history.RedoCount()==1,
        "root-only or zero bone move consumed redo");
}
void AuthoringShape() {
    BoneRegistrationFixture f;Seed(f);Author(f);bone_curve::Tracks before;
    auto source=bone_curve::AuthoringState::Capture(f.first.raw());Check(source->Read(0,before),"capture move source author");
    Commit(f,Plan(f,3));bone_curve::Tracks after;auto target=bone_curve::AuthoringState::Capture(f.first.raw());
    Check(target->Read(0,after),"capture move target author");
    for(unsigned lane=0;lane<9;++lane) {
        Check(before[lane].keys.size()==after[lane].keys.size(),"move added or removed sparse author key");
        for(unsigned i=0;i<before[lane].keys.size();++i) {
            const auto& old=before[lane].keys[i];const auto& key=after[lane].keys[i];
            Check(key.frame==(old.frame==10?13:old.frame)&&key.value==old.value&&key.tangent==old.tangent&&
                key.interpolation==old.interpolation&&key.inWeight==old.inWeight&&key.outWeight==old.outWeight,
                "move quantized authored precision, full turns, sparse frame or handle metadata");
        }
        for(unsigned i=1;i<before[lane].keys.size();++i)for(double u:{.0,.13,.37,.65,.91,1.}) {
            const auto a=before[lane].keys[i-1].frame,b=before[lane].keys[i].frame;
            const auto c=after[lane].keys[i-1].frame,d=after[lane].keys[i].frame;
            const auto old=animation_curve::Evaluate(before[lane],a+(b-a)*u).value;
            const auto now=animation_curve::Evaluate(after[lane],c+(d-c)*u).value;
            Check(std::abs(old-now)<1e-8*(1+std::abs(old)),"bone move changed normalized authored interval shape");
        }
    }
    Check(after[1].keys[1].frame==15&&after[4].keys[1].value==720,"hidden frame or full Euler turns lost");
    Check(f.history.History(false)==MMS_OK&&source->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"exact author undo");
    Check(f.history.History(true)==MMS_OK&&target->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"exact author redo");
    Check(f.history.History(false)==MMS_OK,"restore hidden-collision source");
    std::shared_ptr<Move> move;const auto digest=f.first.Digest();
    Check(plugins::PlanSignedBoneKeyMove(*f.app,0,5,move)==MMS_E_ARGUMENT&&!move&&f.first.Digest()==digest&&
        source->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"hidden author frame collision silently dropped data");
}
void SignedAndDisplay() {
    for(int frame:{-8,12}) {
        DisplayFixture f;DisplayEvaluationSeed(f);f.app->CurrentFrame()=frame;
        for(auto* model:{&f.first,&f.second}) {model->m->boneKeys[2].allocated=3;DisplayLegacyFrame(*model,unsigned((std::max)(frame,0)));}
        std::shared_ptr<plugins::DisplayKeyDeletion> display;
        Check(plugins::PlanSignedDisplayKeyMove(*f.app,0,5,display)==MMS_OK&&display,"combined display move plan");
        std::shared_ptr<Move> move;Check(plugins::PlanSignedBoneKeyMove(*f.app,0,5,move,display)==MMS_OK&&move,"combined bone move plan");
        const auto bones=f.first.bones;const auto live=display_delete_target_checks::Live(f.first);
        std::unique_ptr<plugins::PreparedDisplayKeyDeletion> d;std::unique_ptr<plugins::PreparedBoneKeyDeletion> b;
        for(bool forward:{true,false,true}) {
            Check(display->PrepareSigned(forward,d)==MMS_OK&&
                move->PrepareSigned(forward,&d->ZeroTarget().selectors,b)==MMS_OK&&b->IsCurrent()&&d->IsCurrent(),
                "bone/display target window preparation");
            Check(!b->ZeroTargets().empty(),"signed bone move omitted zero target");
            failAfter=0;b->Publish();d->Publish();failAfter=-1;
            Check(f.first.m->boneKeys[2].frame==unsigned(forward?25:20)&&f.first.m->displayKeys[3].frame==unsigned(forward?15:10),
                "bone/display movement differs");
            if(frame<0)Check(!std::memcmp(bones.data(),f.first.bones.data(),sizeof(bones))&&
                display_delete_target_checks::Same(live,display_delete_target_checks::Live(f.first)),"negative-playhead participant wrote final pose");
            else {
                f.second.m->boneKeys[2].frame=forward?25:20;f.second.m->displayKeys[3].frame=forward?15:10;
                SeekModelFrame(f.second.raw(),frame,0);
                Check(DisplayFrameEqual(f.first,f.second)&&
                    !std::memcmp(f.first.bones[0].trans,f.second.bones[0].trans,sizeof(f.first.bones[0].trans))&&
                    bone_scale::Pose(f.first.raw(),0)==bone_scale::Pose(f.second.raw(),0),"combined move differs from native seek");
            }
        }
    }
}
void CursorsAndStale() {
    BoneRegistrationFixture f;Seed(f);std::array<std::uint32_t,2> cursors{6,7};std::array<unsigned char,2> active{5,6};
    f.first.m->boneKeyCursors=cursors.data();f.first.m->boneTrackActive=active.data();
    auto move=Plan(f,3);Commit(f,move);Check(cursors[0]==0&&cursors[1]==1&&active[0]==1&&active[1]==1,"move did not reset playback caches");
    Check(f.history.History(false)==MMS_OK&&cursors[0]==6&&cursors[1]==7&&active[0]==5&&active[1]==6,"move undo did not restore source cache");
    f.app->CurrentFrame()=27;Check(f.history.History(true)==MMS_OK&&f.history.History(false)==MMS_OK&&cursors[0]==0&&cursors[1]==1,
        "move undo at a new playhead restored obsolete cache");
    f.history.Reset();f.history.Collect();move.reset();f.first.m->boneKeyCursors=nullptr;f.first.m->boneTrackActive=nullptr;
    move=Plan(f,3);std::unique_ptr<plugins::PreparedBoneKeyDeletion> candidate;
    ++f.first.m->boneKeys[0].allocated;
    Check(move->PrepareSigned(true,nullptr,candidate)==MMS_E_STALE&&!candidate,"bone move accepted stale initial root marks");
    --f.first.m->boneKeys[0].allocated;
    for(unsigned kind=0;kind<4;++kind) {
        Check(move->PrepareSigned(true,nullptr,candidate)==MMS_OK&&candidate->IsCurrent(),"bone move stale case prepares");
        if(kind==0)++f.first.m->boneKeys[8].position[0];if(kind==1)++f.first.m->boneKeys[8].allocated;
        if(kind==2)++f.first.bones[0].physicsDisabled;if(kind==3)++f.app->CurrentFrame();
        Check(!candidate->IsCurrent(),"move did not guard stationary key, mark, physics or playhead");
        if(kind==0)--f.first.m->boneKeys[8].position[0];if(kind==1)--f.first.m->boneKeys[8].allocated;
        if(kind==2)--f.first.bones[0].physicsDisabled;if(kind==3)--f.app->CurrentFrame();candidate.reset();
    }
}
void InactiveCursors() {
    for(unsigned saved:{0u,UINT_MAX}) {
        BoneRegistrationFixture f;Seed(f);
        std::array<std::uint32_t,2> cursors{saved,saved};std::array<unsigned char,2> active{0,0};
        f.first.m->boneKeyCursors=cursors.data();f.first.m->boneTrackActive=active.data();
        auto move=Plan(f,3);Commit(f,move);
        Check(cursors[0]==0&&cursors[1]==1&&active[0]==1&&active[1]==1,"inactive cursor move did not initialize playback safely");
        Check(f.history.History(false)==MMS_OK&&cursors[0]==saved&&cursors[1]==saved&&!active[0]&&!active[1],
              "undo did not restore opaque inactive cursor bytes");
        Check(f.history.Reset()==MMS_OK,"clear inactive cursor regression history");move.reset();
        active[1]=1;
        Check(plugins::PlanSignedBoneKeyMove(*f.app,0,3,move)==MMS_E_ARGUMENT&&!move,
              "active cursor outside its own track passed validation");
        active[1]=0;f.first.m->boneTrackActive=nullptr;
        Check(plugins::PlanSignedBoneKeyMove(*f.app,0,3,move)==MMS_E_ARGUMENT&&!move,
              "missing active table silently authorized an invalid cursor");
        f.first.m->boneKeyCursors=nullptr;
    }
}
void FailureBudget() {
    BoneRegistrationFixture f;Seed(f);Author(f);const auto digest=f.first.Digest();
    const auto authors=bone_curve::AuthoringState::Capture(f.first.raw());std::shared_ptr<Move> move;
    for(int offset:{-10,-11,10,11,INT_MAX,INT_MIN})Check(plugins::PlanSignedBoneKeyMove(*f.app,0,offset,move)==MMS_E_ARGUMENT&&!move,
        "bone move clamped, reordered or overflowed destination");
    bool success=false;
    for(long allocation=0;allocation<2048&&!success;++allocation) {
        failAfter=allocation;const auto result=plugins::PlanSignedBoneKeyMove(*f.app,0,3,move);failAfter=-1;
        Check(f.first.Digest()==digest&&authors->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"bone planning fault changed source");
        if(result==MMS_OK){success=true;Check(bool(move),"bone planning fault sweep empty success");}
        else Check(result==MMS_E_MEMORY&&!move,"bone planning fault returned partial record");
    }
    Check(success,"bone move planning fault sweep terminates");
    std::unique_ptr<plugins::PreparedBoneKeyDeletion> candidate;std::uint64_t budget=UINT64_MAX;
    Check(move->PrepareSignedBudgeted(true,nullptr,budget,candidate)==MMS_OK&&candidate->IsCurrent(),"bone move budget baseline");
    const auto required=UINT64_MAX-budget;candidate.reset();budget=required-1;
    Check(move->PrepareSignedBudgeted(true,nullptr,budget,candidate)==MMS_E_MEMORY&&!candidate&&budget==required-1,"one-byte-short bone move budget");
    success=false;
    for(long allocation=0;allocation<2048&&!success;++allocation) {
        budget=required;failAfter=allocation;const auto result=move->PrepareSignedBudgeted(true,nullptr,budget,candidate);failAfter=-1;
        Check(f.first.Digest()==digest&&authors->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"bone prepare fault changed source");
        if(result==MMS_OK){success=true;Check(candidate&&candidate->IsCurrent()&&budget==0,"exact bone move budget");}
        else Check(result==MMS_E_MEMORY&&!candidate&&budget==required,"failed bone prepare consumed budget or returned partial candidate");
    }
    Check(success,"bone move prepare fault sweep terminates");candidate.reset();Commit(f,move);
    failAfter=0;const auto result=f.history.History(false);failAfter=-1;
    Check(result==MMS_E_MEMORY&&f.first.m->boneKeys[6].frame==13&&f.history.UndoCount()==1,"failed undo partially moved bone");
    Check(f.history.History(false)==MMS_OK&&authors->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),"bone undo after fault");
}
void Run(){PayloadAndHistory();AuthoringShape();SignedAndDisplay();CursorsAndStale();InactiveCursors();FailureBudget();}
}
void NativeBoneKeyMoveChecks(){bone_key_move_checks::Run();}
