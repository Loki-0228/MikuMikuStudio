namespace model_key_move_checks {
using Move=plugins::ModelKeyDeletion;
using Prepared=plugins::PreparedModelKeyDeletion;
void Seed(ModelKeyFixture& f,unsigned mask=7,int frame=17) {
    f.Marks(mask&1,mask&2,mask&4);f.app->CurrentFrame()=frame;
    f.app->state.lastRegisteredFrame=37;
    for(auto* model:{&f.first,&f.second}) {
        model->m->maxFrame=40;model->m->searchCursor=17;
        model->m->boneKeys[0].allocated=7;model->m->morphKeys[0].allocated=8;model->m->displayKeys[0].allocated=9;
        SeekModelFrame(model->raw(),(std::max)(frame,0),0);
    }
}
std::shared_ptr<Move> Plan(ModelKeyFixture& f,int offset) {
    std::shared_ptr<Move> move;Check(plugins::PlanSignedModelKeyMove(*f.app,0,offset,move)==MMS_OK,"aggregate model move plan");return move;
}
void Commit(ModelKeyFixture& f,const std::shared_ptr<Move>& move) {
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(f.history.PrepareNative("Move model keys",move,token,plugins::SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK,"prepare atomic model move");
    Check(CommitRegistrationNoAllocation(f.history,std::move(token))==MMS_OK,"model move publishes without allocation");
}
ModelKeyState Target(const Fixture& f,int offset) {
    ModelKeyState state(f);
    for(unsigned i=2;i<state.bones.size();++i)if(state.bones[i].allocated)state.bones[i].frame+=offset;
    for(unsigned i=1;i<state.morphs.size();++i)if(state.morphs[i].allocated)state.morphs[i].frame+=offset;
    for(unsigned i=1;i<state.display.keys.size();++i)if(state.display.keys[i].allocated)state.display.keys[i].frame+=offset;
    return state;
}
void FamiliesAndHistory() {
    for(auto mode:{plugins::SharedHistory::RecordingMode::AllOperations,plugins::SharedHistory::RecordingMode::ExplicitOnly})
    for(unsigned mask=1;mask<8;++mask)for(int offset:{-5,3}) {
        ModelKeyFixture f;Seed(f,mask);Check(f.history.SetMode(mode)==MMS_OK,"model move recording mode");
        const ModelKeyState before(f.first);const auto after=Target(f.first,offset);
        const auto digest=f.first.Digest(),ring=PoseRingDigest(f.first);
        auto move=Plan(f,offset);Check(move&&before.Matches(f.first)&&f.first.Digest()==digest,"model move planning changed source");
        Commit(f,move);Check(after.Matches(f.first)&&f.history.UndoCount()==1,"model families did not publish as one change");
        Check(f.first.m->maxFrame==40&&f.first.m->searchCursor==17&&f.app->state.lastRegisteredFrame==unsigned(offset>0?40:37)&&
            PoseRingDigest(f.first)==ring,"model move metadata differs from native drag semantics");
        after.Restore(f.second);ModelKeyDerivedMatches(f,"aggregate move differs from native seek");
        Check(f.history.History(false)==MMS_OK&&before.Matches(f.first)&&f.first.m->maxFrame==40&&
            f.first.m->searchCursor==17&&f.app->state.lastRegisteredFrame==37,"aggregate undo did not restore all keys and shared metadata");
        Check(f.history.History(true)==MMS_OK&&after.Matches(f.first),"aggregate exact redo");
        f.first.m->boneKeys[0].allocated=21;f.first.m->morphKeys[0].allocated=22;f.first.m->displayKeys[0].allocated=23;
        Check(f.history.History(false)==MMS_OK&&f.history.History(true)==MMS_OK&&f.first.m->boneKeys[0].allocated==21&&
            f.first.m->morphKeys[0].allocated==22&&f.first.m->displayKeys[0].allocated==23,"aggregate replay overwrote current selection");
    }
    ModelKeyFixture f;Seed(f);f.Marks(false,false,false);
    for(auto* model:{&f.first,&f.second}){model->m->boneKeys[3].allocated=3;model->m->morphKeys[2].allocated=4;model->m->displayKeys[2].allocated=5;}
    Commit(f,Plan(f,20));Check(f.first.m->maxFrame==50&&f.app->state.lastRegisteredFrame==50,"rightward tail move did not expand maxima once");
    Check(f.history.History(false)==MMS_OK&&f.first.m->maxFrame==40&&f.app->state.lastRegisteredFrame==37,"tail undo did not restore maxima");
    f.first.m->boneKeys[3].allocated=f.first.m->morphKeys[2].allocated=f.first.m->displayKeys[2].allocated=0;
    const auto digest=f.first.Digest();Check(!Plan(f,3)&&!Plan(f,0)&&f.history.RedoCount()==1&&f.first.Digest()==digest,"root-only move consumed redo or metadata");
}
void SignedAndParentWindows() {
    for(unsigned mask=1;mask<8;++mask)for(int frame:{-17,0,12,27}) {
        ModelKeyFixture f;Seed(f,mask,frame);
        // An unselected bone's parent window follows the display movement.
        for(auto* model:{&f.first,&f.second}) {
            model->bones[1].slotIndex=0;static_cast<mdl::BoneOrderEntry*>(model->m->boneOrderTable)[0]={1,0,0,-1,0};
            model->m->boneKeys[1].position[0]=9;
            model->m->displayKeys[1].selectorStates[0]={1,0};
            SeekModelFrame(model->raw(),(std::max)(frame,0),0);
        }
        const model_delete_target_checks::Live live(f);const auto before=ModelKeyState(f.first),after=Target(f.first,3);
        auto move=Plan(f,3);std::unique_ptr<Prepared> candidate;
        if(frame<0){std::unique_ptr<plugins::PreparedHistoryChange> ordinary;Check(move->Prepare(true,ordinary)==MMS_E_ARGUMENT&&!ordinary,"ordinary model move bypasses negative gate");}
        for(bool forward:{true,false,true}) {
            std::uint64_t budget=UINT64_MAX;
            Check(move->PrepareSignedBudgeted(forward,budget,candidate)==MMS_OK&&candidate&&candidate->IsCurrent(),"signed aggregate model target prepare");
            Check(candidate->OwnerApp()==f.app.get()&&candidate->ModelObject()==f.first.raw()&&
                bool(candidate->DisplayZeroTarget())==bool(mask&4)&&candidate->MorphZeroTargets().size()==((mask&2)?1:0)&&
                ((mask&5)?!candidate->BoneZeroTargets().empty():candidate->BoneZeroTargets().empty()),"aggregate omitted direction zero targets");
            model_delete_target_checks::Publish(*candidate);
            Check((forward?after:before).Matches(f.first),"signed aggregate frame map differs");
            if(frame<0)Check(live.Matches(f),"negative aggregate published final pose early");
            else {
                (forward?after:before).Restore(f.second);ModelKeyDerivedMatches(f,"model display/bone target windows differ from native seek");
                Check(!std::memcmp(f.first.bones[1].trans,f.second.bones[1].trans,sizeof(f.first.bones[1].trans)),"unselected parented bone did not follow moved display");
            }
        }
    }
}
void AuthoredDraftHistory() {
    ModelKeyFixture f;model_delete_target_checks::Seed(f,model_delete_target_checks::Families::All,false);
    f.app->CurrentFrame()=17;const ModelKeyState before(f.first);const auto expected=Target(f.first,3);
    const auto boneAuthor=bone_curve::AuthoringState::Capture(f.first.raw());
    morph_curve::AuthoredLayers morphAuthor;std::string error;
    Check(morph_curve::CaptureLayers(f.first.raw(),morphAuthor,error),"capture aggregate author source");
    const auto draft=bone_scale::Pose(f.first.raw(),0);
    const auto checkDraft=[&]{Check(f.first.bones[0].trans[0]==765&&f.first.dirty[0]&&
        bone_scale::Pose(f.first.raw(),0)==draft&&f.first.morphs[0].value==4.75f&&f.first.m->loadComplete==1&&
        f.firstIk[0].enabled==1,"aggregate overwrote unregistered authored draft");};
    auto move=Plan(f,3);Commit(f,move);checkDraft();Check(expected.Matches(f.first),"authored model move payload");
    const auto targetAuthor=bone_curve::AuthoringState::Capture(f.first.raw());morph_curve::AuthoredLayers targetMorph;
    Check(morph_curve::CaptureLayers(f.first.raw(),targetMorph,error),"capture aggregate author target");
    Check(f.history.History(false)==MMS_OK&&before.Matches(f.first)&&
        boneAuthor->Equals(*bone_curve::AuthoringState::Capture(f.first.raw()))&&morph_curve::LayersUnchanged(f.first.raw(),morphAuthor),
        "aggregate undo did not restore exact independent author layers");checkDraft();
    Check(f.history.History(true)==MMS_OK&&expected.Matches(f.first)&&
        targetAuthor->Equals(*bone_curve::AuthoringState::Capture(f.first.raw()))&&morph_curve::LayersUnchanged(f.first.raw(),targetMorph),
        "aggregate redo did not restore exact author targets");checkDraft();
    Check(f.history.History(false)==MMS_OK,"restore source for shared owner test");
    auto* parent=f.app->ModelSlot(1);f.app->ModelSlot(1)=nullptr;
    Check(f.history.History(true)==MMS_E_STALE&&before.Matches(f.first),"retired referenced parent admitted partial aggregate redo");
    f.app->ModelSlot(1)=parent;
    Check(f.history.History(true)==MMS_OK&&expected.Matches(f.first),"restored retained parent did not allow aggregate redo");
}
void GuardsAndFaults() {
    ModelKeyFixture f;model_delete_target_checks::Seed(f,model_delete_target_checks::Families::All,false);
    f.app->CurrentFrame()=-17;
    const ModelKeyState before(f.first);const model_delete_target_checks::Live live(f);
    const model_delete_target_checks::Authors authors(f);const auto digest=f.first.Digest();
    const auto checkSource=[&]{Check(before.Matches(f.first)&&live.Matches(f)&&authors.Matches(f)&&f.first.Digest()==digest&&!f.history.UndoCount(),"failed aggregate changed keys, curves, poses or metadata");};
    std::shared_ptr<Move> move;bool success=false;
    for(long i=0;i<4096&&!success;++i) {
        failAfter=i;const auto result=plugins::PlanSignedModelKeyMove(*f.app,0,3,move);failAfter=-1;checkSource();
        if(result==MMS_OK)success=true;else Check(result==MMS_E_MEMORY&&!move,"model planning fault classification");
    }
    Check(success&&move,"model move planning allocation sweep terminates");
    std::unique_ptr<Prepared> candidate;std::uint64_t budget=UINT64_MAX;
    Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_OK&&candidate->IsCurrent(),"measure aggregate preparation budget");
    const auto required=UINT64_MAX-budget;candidate.reset();
    for(auto limit:{std::uint64_t(0),required/2,required-1}) {
        budget=limit;Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_E_MEMORY&&!candidate&&budget==limit,"aggregate partial preparation consumed shared budget");checkSource();
    }
    success=false;
    for(long i=0;i<4096&&!success;++i) {
        budget=required;failAfter=i;const auto result=move->PrepareSignedBudgeted(true,budget,candidate);failAfter=-1;checkSource();
        if(result==MMS_OK){success=true;Check(candidate&&candidate->IsCurrent()&&budget==0,"aggregate exact shared allowance");}
        else Check(result==MMS_E_MEMORY&&!candidate&&budget==required,"model preparation failure leaked candidate or allowance");
    }
    Check(success,"aggregate preparation fault sweep terminates");
    for(unsigned kind=0;kind<5;++kind) {
        Check(move->PrepareSigned(true,candidate)==MMS_OK&&candidate->IsCurrent(),"prepare aggregate stale guard");
        if(kind==0)++f.first.m->maxFrame;if(kind==1)++f.first.m->searchCursor;if(kind==2)++f.app->state.lastRegisteredFrame;
        if(kind==3)++f.first.m->morphKeys[0].allocated;if(kind==4)++f.app->CurrentFrame();
        Check(!candidate->IsCurrent(),"aggregate failed to freeze scalar, marks or playhead");
        if(kind==0)--f.first.m->maxFrame;if(kind==1)--f.first.m->searchCursor;if(kind==2)--f.app->state.lastRegisteredFrame;
        if(kind==3)--f.first.m->morphKeys[0].allocated;if(kind==4)--f.app->CurrentFrame();
    }
    auto* own=f.first.m->displayKeys[3].ikStates;auto* peer=f.second.m->displayKeys[3].ikStates;
    f.second.m->displayKeys[3].ikStates=own;
    Check(!candidate->IsCurrent(),"aggregate ignored peer nested storage alias");
    std::shared_ptr<Move> invalid;Check(plugins::PlanSignedModelKeyMove(*f.app,0,3,invalid)==MMS_E_ARGUMENT&&!invalid,"aliased peer admitted model move");
    f.second.m->displayKeys[3].ikStates=peer;checkSource();
    candidate.reset();
    // Collision in the final planned family must discard the already built
    // display and bone candidates, including their private author snapshots.
    const auto morphSlot=f.first.m->morphKeys[0].next;const auto next=f.first.m->morphKeys[morphSlot].next;
    const int offset=int(f.first.m->morphKeys[next].frame-f.first.m->morphKeys[morphSlot].frame);
    Check(plugins::PlanSignedModelKeyMove(*f.app,0,offset,invalid)==MMS_E_ARGUMENT&&!invalid,"late morph collision partially admitted aggregate");checkSource();
}
void Run(){FamiliesAndHistory();SignedAndParentWindows();AuthoredDraftHistory();GuardsAndFaults();}
}
void NativeModelKeyMoveChecks(){model_key_move_checks::Run();}
