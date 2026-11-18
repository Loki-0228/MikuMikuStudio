// Production participant checks; the legacy sampler supplies an independent
// oracle for visibility, IK flags and external-parent interval boundaries.
namespace display_key_move_checks {
using display_delete_target_checks::Live;
using display_delete_target_checks::Same;
using Move = plugins::DisplayKeyDeletion;
void Seed(DisplayFixture& f,int frame) {
    DisplayTestSeed(f.first);DisplayTestSeed(f.second);
    f.app->CurrentFrame()=frame;
    for(auto* fixture:{&f.first,&f.second}) {
        fixture->m->displayKeys[0].allocated=7;
        fixture->m->displayKeys[3].allocated=3;
        DisplayLegacyFrame(*fixture,unsigned((std::max)(frame,0)));
    }
}
std::shared_ptr<Move> Plan(DisplayFixture& f,int offset,bool bones=false) {
    std::shared_ptr<Move> result;
    Check(plugins::PlanSignedDisplayKeyMove(*f.app,0,offset,result,bones)==MMS_OK,
        "display frame-only plan succeeds");
    return result;
}
void Commit(DisplayFixture& f,const std::shared_ptr<Move>& move) {
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(f.history.PrepareNative("move display keys",move,token,plugins::SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK,
        "display move prepares explicit history");
    Check(CommitRegistrationNoAllocation(f.history,std::move(token))==MMS_OK,
        "display move publishes without allocation");
}
void OracleAndHistory() {
    for(auto mode:{plugins::SharedHistory::RecordingMode::AllOperations,plugins::SharedHistory::RecordingMode::ExplicitOnly})
    for(int offset:{-5,5})for(int frame:{0,5,9,10,12,15,19,20,25,30,40}) {
        DisplayFixture f;Seed(f,frame);Check(f.history.SetMode(mode)==MMS_OK,"display move history mode");
        const DisplayTestState before(f.first);const auto digest=f.first.Digest(),ring=PoseRingDigest(f.first);
        std::array<mdl::DisplayKey,4> original{};std::memcpy(original.data(),f.first.m->displayKeys,sizeof(original));
        auto move=Plan(f,offset);Check(move&&f.first.Digest()==digest,"move planning leaves every live byte intact");
        f.second.m->displayKeys[3].frame+=offset;DisplayLegacyFrame(f.second,unsigned(frame));
        std::vector<mdl::BoneOrderEntry> selectors;
        Check(move->TargetSelectors(true,selectors)==MMS_OK&&
            display_delete_target_checks::SameSelectors(selectors,Live(f.second).selectors),
            "move target parent windows match independent legacy evaluation");
        Commit(f,move);
        Check(DisplayTestState(f.second).Matches(f.first)&&DisplayFrameEqual(f.first,f.second),
            "move payload and sampled state match independent native frame edit");
        for(unsigned slot=0;slot<4;++slot) {
            auto expected=original[slot];if(slot==3)expected.frame+=offset;
            Check(!std::memcmp(&expected,&f.first.m->displayKeys[slot],sizeof(expected)),
                "move changed a link, mark, reserved byte or nested pointer");
        }
        Check(f.first.m->maxFrame==99&&f.first.m->searchCursor==5&&PoseRingDigest(f.first)==ring&&f.history.UndoCount()==1,
            "participant touched aggregate metadata, old ring or history count");
        const DisplayTestState after(f.first);
        Check(f.history.History(false)==MMS_OK&&before.Matches(f.first),"move undo restores complete payload");
        Check(f.history.History(true)==MMS_OK&&after.Matches(f.first),"move redo restores complete payload");
        // Selection is not authored motion: a later independent selection must
        // survive history replay, including root and stationary keys.
        for(unsigned slot=0;slot<4;++slot)f.first.m->displayKeys[slot].allocated=static_cast<unsigned char>(slot+20);
        Check(f.history.History(false)==MMS_OK&&f.history.History(true)==MMS_OK,"move replay after selection changes");
        for(unsigned slot=0;slot<4;++slot)Check(f.first.m->displayKeys[slot].allocated==slot+20,
            "move replay restored obsolete selection");
    }
    DisplayFixture f;Seed(f,12);f.first.m->displayKeys[1].allocated=f.first.m->displayKeys[2].allocated=1;
    Commit(f,Plan(f,100));
    Check(f.first.m->displayKeys[3].frame==110&&f.first.m->displayKeys[1].frame==120&&f.first.m->displayKeys[2].frame==130,
        "adjacent selected display keys did not retain exact spacing");
    Check(f.history.History(false)==MMS_OK,"undo adjacent move");
    f.first.m->displayKeys[1].allocated=f.first.m->displayKeys[2].allocated=f.first.m->displayKeys[3].allocated=0;
    Check(!Plan(f,3)&&!Plan(f,0)&&f.history.RedoCount()==1,"root-only and zero move consumed redo");
}
void DraftAndNegative() {
    for(int frame:{12,-7}) {
        DisplayFixture f;Seed(f,frame);
        f.first.m->loadComplete=91;f.firstIk[0].enabled=92;
        f.firstOrder[0].linkedModel=1;f.firstOrder[0].linkedBone=1;f.firstOrder[0].windowStart=123;f.firstOrder[0].windowEnd=456;
        const auto draft=Live(f.first);const auto bones=f.first.bones;
        auto move=Plan(f,5);std::unique_ptr<plugins::PreparedDisplayKeyDeletion> candidate;
        for(bool forward:{true,false,true}) {
            Check(move->PrepareSigned(forward,candidate)==MMS_OK&&candidate&&candidate->IsCurrent(),
                "signed move prepares at both positive and negative playheads");
            f.second.m->displayKeys[3].frame=forward?15:10;DisplayLegacyFrame(f.second,0);
            Check(Same(candidate->ZeroTarget(),Live(f.second)),"signed display zero target includes changed parent interval");
            failAfter=0;candidate->Publish();failAfter=-1;
            Check(!candidate->IsCurrent()&&f.first.m->displayKeys[3].frame==unsigned(forward?15:10),
                "signed display move publication not consumed or wrong frame");
            Check(f.first.m->loadComplete==draft.visible&&f.firstIk[0].enabled==draft.ik[0]&&
                !std::memcmp(&f.firstOrder[0],&draft.selectors[0],sizeof(f.firstOrder[0]))&&
                !std::memcmp(f.first.bones.data(),bones.data(),sizeof(bones)),"move overwrote unregistered display or bone draft");
            if(frame<0)Check(Same(Live(f.first),draft),"positive storage participant wrote negative-playhead state");
        }
    }
}
void BoneEvaluationAndEmptyPayload() {
    for(int frame:{0,5,10,12,15,20,25,40}) {
        DisplayFixture f;DisplayEvaluationSeed(f);f.app->CurrentFrame()=frame;
        DisplayLegacyFrame(f.first,unsigned(frame));DisplayLegacyFrame(f.second,unsigned(frame));
        const auto dirty=f.first.bones[1];const auto scale=bone_scale::Pose(f.first.raw(),1);
        auto move=Plan(f,5,true);
        f.second.m->displayKeys[3].frame=15;SeekModelFrame(f.second.raw(),frame,0);
        std::unique_ptr<plugins::PreparedDisplayKeyDeletion> candidate;
        std::uint64_t budget=64ull*1024*1024;
        Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_OK&&candidate->IsCurrent(),
            "display move budget includes parent-dependent bone evaluation");
        failAfter=0;candidate->Publish();failAfter=-1;
        Check(DisplayFrameEqual(f.first,f.second)&&
            !std::memcmp(f.first.bones[0].trans,f.second.bones[0].trans,sizeof(f.first.bones[0].trans))&&
            !std::memcmp(f.first.bones[0].rotQuat,f.second.bones[0].rotQuat,sizeof(f.first.bones[0].rotQuat))&&
            bone_scale::Pose(f.first.raw(),0)==bone_scale::Pose(f.second.raw(),0),
            "display move clean parent-dependent bone differs from native seek");
        Check(!std::memcmp(&dirty,&f.first.bones[1],sizeof(dirty))&&bone_scale::Pose(f.first.raw(),1)==scale&&f.first.dirty[1]==1,
            "display move evaluation overwrote dirty bone draft");
    }
    DisplayFixture f;Seed(f,12);f.first.m->ikChainCount=f.first.m->boneOrderCount=0;
    f.first.m->ikChains=nullptr;f.first.m->boneOrderTable=nullptr;
    const DisplayTestState before(f.first);Commit(f,Plan(f,3));
    Check(f.first.m->displayKeys[3].frame==13&&f.history.History(false)==MMS_OK&&before.Matches(f.first),
        "display move requires nonexistent IK or parent payload");
}
void RejectionsAndStale() {
    DisplayFixture f;Seed(f,12);const auto digest=f.first.Digest();std::shared_ptr<Move> result;
    for(int offset:{-10,-11,10,11,INT_MIN,INT_MAX})
        Check(plugins::PlanSignedDisplayKeyMove(*f.app,0,offset,result)==MMS_E_ARGUMENT&&!result&&f.first.Digest()==digest,
            "invalid move clamped or reordered keys");
    result=Plan(f,3);const auto saved=result;std::unique_ptr<plugins::PreparedDisplayKeyDeletion> candidate;
    Check(plugins::PlanSignedDisplayKeyMove(*f.app,0,10,result)==MMS_E_ARGUMENT&&result==saved,
        "failed display move overwrote caller output");
    Check(result->PrepareSigned(false,candidate)==MMS_E_STALE&&!candidate,"unpublished move allowed inverse preparation");
    ++f.first.m->displayKeys[0].allocated;
    Check(result->PrepareSigned(true,candidate)==MMS_E_STALE&&!candidate,"first preparation accepted stale root selection");
    --f.first.m->displayKeys[0].allocated;
    for(unsigned kind=0;kind<6;++kind) {
        Check(result->PrepareSigned(true,candidate)==MMS_OK&&candidate->IsCurrent(),"prepare stale display move case");
        auto& key=f.first.m->displayKeys[1];
        if(kind==0)++key.frame;if(kind==1)++key.ikStates[0];if(kind==2)++key.selectorStates[0].boneIndex;
        if(kind==3)++key.allocated;if(kind==4)++f.firstOrder[0].windowEnd;if(kind==5)++f.second.m->boneCount;
        Check(!candidate->IsCurrent(),"display move failed to guard stationary key, payload, selection or parent owner");
        if(kind==0)--key.frame;if(kind==1)--key.ikStates[0];if(kind==2)--key.selectorStates[0].boneIndex;
        if(kind==3)--key.allocated;if(kind==4)--f.firstOrder[0].windowEnd;if(kind==5)--f.second.m->boneCount;
        candidate.reset();
    }
    Check(f.first.Digest()==digest,"stale display candidates mutated source");
    ++f.second.m->boneCount;
    Check(result->PrepareSigned(true,candidate)==MMS_E_STALE&&!candidate,
        "retained move record accepted a changed parent identity before preparation");
    --f.second.m->boneCount;
    f.first.m->displayKeys[1].next=0;
    Check(plugins::PlanSignedDisplayKeyMove(*f.app,0,3,result)==MMS_E_ARGUMENT&&result==saved,
        "orphaned positive display key accepted");
}
void BudgetAndFailures() {
    DisplayFixture f;Seed(f,12);const auto digest=f.first.Digest();std::shared_ptr<Move> move;
    bool success=false;
    for(long allowance=0;allowance<512&&!success;++allowance) {
        failAfter=allowance;const auto status=plugins::PlanSignedDisplayKeyMove(*f.app,0,3,move);failAfter=-1;
        Check(f.first.Digest()==digest,"move planning OOM changed source");
        if(status==MMS_OK){success=true;Check(bool(move),"move fault sweep returned empty success");}
        else Check(status==MMS_E_MEMORY&&!move,"move planning fault returned partial record");
    }
    Check(success,"move planning fault sweep terminated");
    std::unique_ptr<plugins::PreparedDisplayKeyDeletion> candidate;
    std::uint64_t budget=UINT64_MAX;
    Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_OK&&candidate->IsCurrent(),"move budget baseline");
    const auto required=UINT64_MAX-budget;candidate.reset();budget=required-1;
    Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_E_MEMORY&&!candidate&&budget==required-1&&f.first.Digest()==digest,
        "one-byte-short move preparation changed budget or source");
    budget=required;Check(move->PrepareSignedBudgeted(true,budget,candidate)==MMS_OK&&budget==0,"exact display move budget");
    candidate.reset();success=false;
    for(long allowance=0;allowance<1024&&!success;++allowance) {
        budget=required;failAfter=allowance;
        const auto status=move->PrepareSignedBudgeted(true,budget,candidate);failAfter=-1;
        Check(f.first.Digest()==digest,"move preparation OOM changed source");
        if(status==MMS_OK){success=true;Check(candidate&&candidate->IsCurrent()&&budget==0,"move fault sweep success invalid");}
        else Check(status==MMS_E_MEMORY&&!candidate&&budget==required,"move failure consumed budget or returned partial candidate");
    }
    Check(success,"move preparation fault sweep terminated");candidate.reset();Commit(f,move);
    failAfter=0;const auto status=f.history.History(false);failAfter=-1;
    Check(status==MMS_E_MEMORY&&f.first.m->displayKeys[3].frame==13&&f.history.UndoCount()==1,
        "undo allocation failure partly published display move");
    Check(f.history.History(false)==MMS_OK&&f.first.m->displayKeys[3].frame==10,"undo after allocation failure");
}
void Run(){OracleAndHistory();DraftAndNegative();BoneEvaluationAndEmptyPayload();RejectionsAndStale();BudgetAndFailures();}
}
void NativeDisplayKeyMoveChecks(){display_key_move_checks::Run();}
