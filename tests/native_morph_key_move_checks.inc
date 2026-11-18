namespace morph_key_move_checks {
using Move=plugins::MorphKeyDeletion;
void Seed(MorphKeyFixture& f) {
    MorphKeySeed(f.first);MorphKeySeed(f.second);f.app->CurrentFrame()=17;
    for(auto* model:{&f.first,&f.second}) {
        model->m->morphKeys[0].allocated=4;model->m->morphKeys[7].allocated=3;model->m->morphKeys[6].allocated=2;
        model->m->boneKeys[0].allocated=5;model->m->displayKeys[0].allocated=6;
    }
}
std::shared_ptr<Move> Plan(MorphKeyFixture& f,int offset) {
    std::shared_ptr<Move> move;Check(plugins::PlanSignedMorphKeyMove(*f.app,0,offset,move)==MMS_OK,"morph move plan");return move;
}
void Commit(MorphKeyFixture& f,const std::shared_ptr<Move>& move) {
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(f.history.PrepareNative("Move morph keys",move,token,plugins::SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK,"prepare common morph move");
    Check(CommitRegistrationNoAllocation(f.history,std::move(token))==MMS_OK,"publish morph move allocation-free");
}
animation_curve::NamedTrack Author(MorphKeyFixture& f) {
    auto named=MorphAuthoredTrack(f.firstMorphs[0],0);std::string error;
    Check(morph_curve::Write(f.first.raw(),{named},error),"install morph author registry");
    named.track.keys[1].value=.8123456789123;
    auto hidden=named.track.keys[1];hidden.frame=15;hidden.value=.4123456789123;
    named.track.keys.insert(named.track.keys.begin()+2,hidden);
    morph_curve::AuthoredLayers layers;
    Check(morph_curve::RebuildLayers(f.first.raw(),{named},layers,error),"private author with hidden native-absent point");
    morph_curve::SwapLayers(f.first.raw(),layers);
    auto* keys=f.first.m->morphKeys;
    for(std::size_t i=0;i<mdl::MorphKeyCapacity(keys);++i)keys[i].allocated=0;
    keys[0].allocated=4;keys[keys[0].next].allocated=3;
    return named;
}
void PayloadAndHistory() {
    for(auto mode:{plugins::SharedHistory::RecordingMode::AllOperations,plugins::SharedHistory::RecordingMode::ExplicitOnly})for(int offset:{-5,3}) {
        MorphKeyFixture f;Seed(f);Check(f.history.SetMode(mode)==MMS_OK,"morph move recording mode");
        auto before=MorphKeysCopy(f.first),after=before;for(unsigned slot:{7u,6u})after[slot].frame+=offset;
        const auto digest=f.first.Digest(),ring=PoseRingDigest(f.first);const auto values=f.firstMorphs;
        const auto maximum=f.first.m->maxFrame;const auto search=f.first.m->searchCursor;
        auto move=Plan(f,offset);Check(move&&f.first.Digest()==digest,"planning touched live morph state");Commit(f,move);
        Check(MorphKeysMatch(f.first,after)&&!std::memcmp(f.firstMorphs.data(),values.data(),sizeof(values)),"move changed payload or unregistered weights");
        Check(f.first.m->boneKeys[0].allocated==5&&f.first.m->displayKeys[0].allocated==6&&
            f.first.m->maxFrame==maximum&&f.first.m->searchCursor==search&&PoseRingDigest(f.first)==ring,"move touched sibling metadata or legacy ring");
        Check(f.history.History(false)==MMS_OK&&MorphKeysMatch(f.first,before),"morph move exact undo");
        Check(f.history.History(true)==MMS_OK&&MorphKeysMatch(f.first,after),"morph move exact redo");
        f.first.m->morphKeys[0].allocated=19;f.first.m->morphKeys[7].allocated=21;
        Check(f.history.History(false)==MMS_OK&&f.history.History(true)==MMS_OK&&
            f.first.m->morphKeys[0].allocated==19&&f.first.m->morphKeys[7].allocated==21,"replay restored obsolete marks");
        Check(f.history.History(false)==MMS_OK,"seed morph redo");
        for(unsigned i=3;i<mdl::MorphKeyCapacity(f.first.m->morphKeys);++i)f.first.m->morphKeys[i].allocated=0;
        Check(!Plan(f,0)&&!Plan(f,3)&&f.history.RedoCount()==1,"empty move consumed redo");
    }
}
void ShapeAndGuards() {
    MorphKeyFixture f;Seed(f);const auto named=Author(f);std::string error;
    morph_curve::AuthoredLayers before;Check(morph_curve::CaptureLayers(f.first.raw(),before,error),"snapshot pristine source author");
    auto move=Plan(f,3);Check(morph_curve::LayersUnchanged(f.first.raw(),before),"morph planning refreshed source author");Commit(f,move);
    morph_curve::AuthoredLayers after;Check(morph_curve::CaptureLayers(f.first.raw(),after,error),"snapshot target author");
    animation_curve::Track result;Check(morph_curve::Read(f.first.raw(),0,result,error)&&result.keys.size()==named.track.keys.size(),"move preserves author-only points");
    for(std::size_t i=0;i<result.keys.size();++i) {
        const auto& a=named.track.keys[i];const auto& b=result.keys[i];
        Check(b.frame==(a.frame==10?13:a.frame)&&b.value==a.value&&b.inWeight==a.inWeight&&b.outWeight==a.outWeight&&
            b.interpolation==a.interpolation&&b.tangent==a.tangent,"morph move quantized or rewrote author controls");
        if(i)for(double u:{0.,.13,.37,.65,.91,1.}) {
            const auto oldFrame=named.track.keys[i-1].frame+(a.frame-named.track.keys[i-1].frame)*u;
            const auto newFrame=result.keys[i-1].frame+(b.frame-result.keys[i-1].frame)*u;
            Check(std::abs(animation_curve::Evaluate(named.track,oldFrame).value-animation_curve::Evaluate(result,newFrame).value)<1e-10,
                "morph move changes normalized curve shape");
        }
    }
    Check(f.history.History(false)==MMS_OK&&morph_curve::LayersUnchanged(f.first.raw(),before),"morph undo restores exact private author state");
    Check(f.history.History(true)==MMS_OK&&morph_curve::LayersUnchanged(f.first.raw(),after),"morph redo restores exact private author state");
    Check(f.history.History(false)==MMS_OK,"restore source for hidden collision");
    std::shared_ptr<Move> failed;const auto digest=f.first.Digest();
    Check(plugins::PlanSignedMorphKeyMove(*f.app,0,5,failed)==MMS_E_ARGUMENT&&!failed&&f.first.Digest()==digest&&
        morph_curve::LayersUnchanged(f.first.raw(),before),"hidden author collision dropped a key");
    for(int offset:{-10,15,INT_MAX})Check(plugins::PlanSignedMorphKeyMove(*f.app,0,offset,failed)==MMS_E_ARGUMENT&&!failed,"move accepts crosszero, collision or overflow");
}
void SamplingAndSigned() {
    for(int frame:{-9,0,7,17,28,80})for(bool authored:{false,true}) {
        MorphKeyFixture f;Seed(f);std::string error;animation_curve::NamedTrack named;
        if(authored)named=Author(f);
        auto before=MorphKeysCopy(f.first);auto after=before;
        for(unsigned i=3;i<after.size();++i)if(after[i].allocated)after[i].frame+=3;
        if(frame>=0)SeekModelFrame(f.first.raw(),frame,0);
        f.app->CurrentFrame()=frame;const auto original=f.firstMorphs;
        auto move=Plan(f,3);std::unique_ptr<plugins::PreparedMorphKeyDeletion> candidate;
        if(frame<0){std::unique_ptr<plugins::PreparedHistoryChange> ordinary;Check(move->Prepare(true,ordinary)==MMS_E_ARGUMENT&&!ordinary,"ordinary move bypassed negative gate");}
        for(bool forward:{true,false,true}) {
            Check(move->PrepareSigned(forward,candidate)==MMS_OK&&candidate->IsCurrent(),"signed morph move prepare");
            Check(candidate->ZeroTargets().size()==(authored?1:2),"signed morph zero targets missing");
            failAfter=0;candidate->Publish();failAfter=-1;
            Check(!candidate->IsCurrent()&&MorphKeysMatch(f.first,forward?after:before),"signed morph frame bytes");
            if(frame<0)Check(!std::memcmp(f.firstMorphs.data(),original.data(),sizeof(original)),"negative participant changed draft pose");
            else if(authored) {
                auto track=named.track;
                if(forward) {
                    track.keys[1].frame=13;
                    track.keys[0].outSlope*=10./13.;track.keys[1].inSlope*=10./13.;
                    track.keys[1].outSlope*=5./2.;track.keys[2].inSlope*=5./2.;
                }
                Check(MorphSameFloat(f.firstMorphs[0].value,float(animation_curve::Evaluate(track,frame).value)),"morph move evaluation differs from retimed shape");
            } else {
                const auto& keys=forward?after:before;std::copy(keys.begin(),keys.end(),f.second.m->morphKeys);
                SeekModelFrame(f.second.raw(),frame,0);
                Check(MorphSameFloat(f.firstMorphs[0].value,f.secondMorphs[0].value)&&MorphSameFloat(f.firstMorphs[1].value,f.secondMorphs[1].value),"move differs from independent native seek");
            }
        }
    }
}
void StaleAndFailures() {
    MorphKeyFixture f;Seed(f);Author(f);std::string error;
    morph_curve::AuthoredLayers before;Check(morph_curve::CaptureLayers(f.first.raw(),before,error),"capture fault source layers");
    const auto digest=f.first.Digest();std::shared_ptr<Move> move;bool success=false;
    for(long i=0;i<2048&&!success;++i) {
        failAfter=i;auto result=plugins::PlanSignedMorphKeyMove(*f.app,0,3,move);failAfter=-1;
        Check(f.first.Digest()==digest&&morph_curve::LayersUnchanged(f.first.raw(),before),"failed morph planning published partial state");
        if(result==MMS_OK)success=true;else Check(result==MMS_E_MEMORY&&!move,"planning fault classification");
    }
    Check(success&&move,"morph planning allocation sweep terminates");
    std::unique_ptr<plugins::PreparedMorphKeyDeletion> candidate;
    ++f.first.m->morphKeys[0].allocated;Check(move->PrepareSigned(true,candidate)==MMS_E_STALE&&!candidate,"initial source marks not guarded");--f.first.m->morphKeys[0].allocated;
    std::uint64_t budget=UINT64_MAX;
    Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_OK&&candidate->IsCurrent(),"measure morph move preparation budget");
    const auto required=UINT64_MAX-budget;candidate.reset();budget=required-1;
    Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_E_MEMORY&&!candidate&&budget==required-1,"short morph move budget accepted or consumed");
    success=false;
    for(long i=0;i<2048&&!success;++i) {
        budget=required;failAfter=i;auto result=move->PrepareSignedBudgeted(true,budget,candidate);failAfter=-1;
        Check(f.first.Digest()==digest&&morph_curve::LayersUnchanged(f.first.raw(),before),"failed morph prepare published partial state");
        if(result==MMS_OK){success=true;Check(candidate&&candidate->IsCurrent()&&budget==0,"exact morph move budget");}
        else Check(result==MMS_E_MEMORY&&!candidate&&budget==required,"failed preparation consumed budget or returned partial candidate");
    }
    Check(success,"morph preparation sweep terminates");
    for(unsigned kind=0;kind<4;++kind) {
        Check(move->PrepareSigned(true,candidate)==MMS_OK&&candidate->IsCurrent(),"morph stale candidate prepares");
        const auto oldKey=f.first.m->morphKeys[2];const auto oldValue=f.firstMorphs[0].value;
        if(kind==0)++f.first.m->morphKeys[2].value;if(kind==1)++f.first.m->morphKeys[2].allocated;
        if(kind==2)++f.firstMorphs[0].value;if(kind==3)++f.app->CurrentFrame();
        Check(!candidate->IsCurrent(),"stationary key, mark, weight or playhead unguarded");
        f.first.m->morphKeys[2]=oldKey;f.firstMorphs[0].value=oldValue;if(kind==3)--f.app->CurrentFrame();
    }
    candidate.reset();Commit(f,move);
    failAfter=0;const auto result=f.history.History(false);failAfter=-1;
    Check(result==MMS_E_MEMORY&&f.history.UndoCount()==1,"failed undo partially moved morph");
    Check(f.history.History(false)==MMS_OK&&morph_curve::LayersUnchanged(f.first.raw(),before),"undo after morph allocation failure");
}
void Run(){PayloadAndHistory();ShapeAndGuards();SamplingAndSigned();StaleAndFailures();}
}
void NativeMorphKeyMoveChecks(){morph_key_move_checks::Run();}
