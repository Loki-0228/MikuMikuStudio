// Use the provider's actual row order and element identities. The native
// history fixture stores the display chain in slots 0 -> 3 -> 1 -> 2.
#include "../src/plugins/local_pose_host.hpp"
#include "../src/plugins/native_display_draft.hpp"

namespace {
struct DisplayPayloadFixture : DisplayFixture {
    using Change = std::shared_ptr<plugins::HistoryChange>;
    using Transaction = std::unique_ptr<plugins::SharedHistory::NativeTransaction>;
    std::array<MmsDisplayKeyDeltaV1,5> edits{};
    MmsDisplayKeyModelEditV1 request{};

    DisplayPayloadFixture() {
        DisplayEvaluationSeed(*this);
        app->CurrentFrame()=15;
        for(auto* target:{&first,&second}) {
            auto& model=*target->m;
            target->bones[0].slotIndex=1;
            model.ikChains[1].boneIndex=1;
            for(int i=0;i<3;++i)mdl::BoneOrder(target->raw())[i].boneIndex=i-1;
            for(unsigned slot=0;slot<4;++slot) {
                auto& key=model.displayKeys[slot];
                key.visible=slot==3?0x81:0;
                key.ikStates[0]=slot==3?0x82:0;
                key.ikStates[1]=0x83;
                key.selectorStates[0]={-1,0};
                key.selectorStates[1]=slot==2?mdl::BoneReference{-1,0}:mdl::BoneReference{1,slot==1?1:0};
                key.selectorStates[2]={-1,-1};
            }
            model.displayKeys[3].allocated=0xfe;
            model.boneKeys[0].allocated=5;
            model.morphKeys[0].allocated=7;
            DisplayLegacyFrame(*target,15);
        }
        auto& view=request.expected;
        view.h={sizeof(view),1,0};
        view.projectEpoch=1;
        Check(plugins::FindSceneObjectIdentity(first.raw(),view.object),"display payload has a live model identity");
        std::array<MmsRegisteredDisplayKeyV1,4> rows{};
        std::array<uint8_t,8> ik{};
        std::array<MmsDisplayParentV1,12> parents{};
        Check(plugins::ReadRegisteredDisplayKeys(*app,view,rows.data(),4,ik.data(),8,parents.data(),12)==MMS_OK&&
              view.keyCount==4&&view.ikCount==2&&view.parentCount==3&&rows[1].slot==3&&rows[2].slot==1,
              "display payload uses dense columns for the registered chain");
        MmsLocalPoseViewV1 parent{{sizeof(parent),1,0}};
        parent.modelSlot=1;
        MmsLocalBonePoseV1 poses[2]{};
        MmsId ids[2]{};
        Check(plugins::FindSceneObjectIdentity(second.raw(),parent.object)&&
              plugins::ReadLocalBonePoses(*app,parent,poses,2,0,ids)==MMS_OK,
              "display payload resolves both parent bone identities from the live model");
        // Slot order intentionally differs from the chronological read order.
        edits[0]={rows[2],MMS_DISPLAY_EDIT_VISIBLE,0,rows[2].visible,1};
        edits[1]={rows[1],MMS_DISPLAY_EDIT_VISIBLE,0,rows[1].visible,0};
        edits[2]={rows[1],MMS_DISPLAY_EDIT_IK,0,ik[2],1};
        edits[3]={rows[1],MMS_DISPLAY_EDIT_PARENT,1};
        edits[3].beforeParent=parents[4];edits[3].afterParent={1,1};
        edits[3].beforeObject=edits[3].afterObject=parent.object;
        edits[3].beforeBone=ids[0];edits[3].afterBone=ids[1];
        edits[4]={rows[1],MMS_DISPLAY_EDIT_PARENT,2};
        edits[4].beforeParent=parents[5];edits[4].afterParent={-2,0};
        request.count=uint32_t(edits.size());request.changes=edits.data();
    }
    Change Plan() {
        Change change;
        Check(plugins::PlanDisplayKeyPayload(*app,request,change)==MMS_OK&&change,
              "registered visibility, IK, bone and ground edits plan together");
        return change;
    }
    Transaction Prepare(const Change& change) {
        Transaction transaction;
        Check(history.PrepareNative("Display payload",change,transaction)==MMS_OK&&transaction,
              "prepare one native display history item");
        return transaction;
    }
    void Commit(const Change& change) {
        Check(CommitRegistrationNoAllocation(history,Prepare(change))==MMS_OK&&history.UndoCount()==1,
              "one allocation-free display payload publication");
    }
};

struct DisplayPreviewSample {
    MmsDisplayKeyPreviewV1 view{};
    std::array<uint8_t,2> ik{};
    std::array<MmsDisplayParentStateV1,3> parents{};

    void Read(DisplayPayloadFixture& f,const MmsDisplayKeyModelEditV1& input,uint32_t slot,uint32_t flags) {
        const auto r=plugins::PreviewDisplayKeyPayload(*f.app,input,view,ik.data(),2,parents.data(),3);
        if(r!=MMS_OK||view.activeSlot!=slot||view.flags!=flags)
            std::fprintf(stderr,"display preview frame=%d edits=%u result=%d slot=%u/%u flags=%u/%u\n",
                         input.expected.frame,input.count,int(r),view.activeSlot,slot,view.flags,flags);
        Check(r==MMS_OK&&
              view.h.size==sizeof(view)&&view.h.major==1&&!view.h.minor&&view.activeSlot==slot&&view.flags==flags&&
              std::all_of(std::begin(view.reserved),std::end(view.reserved),[](auto b){return !b;}),
              "display preview publishes the active pool slot, two distinct change bits and exact header");
    }
    bool Matches(const DisplayPayloadFixture& f) const {
        if(view.visible!=f.first.m->loadComplete)return false;
        for(unsigned i=0;i<ik.size();++i)if(ik[i]!=f.firstIk[i].enabled)return false;
        for(unsigned i=0;i<parents.size();++i) {
            const auto& p=parents[i];
            const auto& live=f.firstOrder[i];
            if(p.parent.modelIndex!=live.linkedModel||p.parent.boneIndex!=live.linkedBone||
               p.windowStart!=live.windowStart||p.windowEnd!=live.windowEnd)return false;
        }
        return true;
    }
};

void DisplayPayloadPreview() {
    DisplayPayloadFixture f;
    const auto original=f.first.Digest(),ring=PoseRingDigest(f.first),revision=f.app->SceneRevision();
    const DisplayTestState source(f.first);
    auto input=f.request;
    input.count=0;input.changes=nullptr;
    DisplayPreviewSample baseline;
    baseline.Read(f,input,3,0);
    Check(baseline.Matches(f)&&baseline.view.visible==0x81&&baseline.ik[0]==0x82&&baseline.ik[1]==0x83&&
          !baseline.parents[1].windowStart&&baseline.parents[1].windowEnd==20,
          "display baseline preserves the original bytes and full active binding window");
    DisplayPreviewSample sample;
    input.count=1;input.changes=f.edits.data();
    sample.Read(f,input,3,MMS_DISPLAY_PREVIEW_CHANGED);
    Check(sample.Matches(f),"a future visibility edit does not affect the playhead");

    // The next key owns the same binding as the current one after this change.
    // Moving only the end of the active window still affects playback.
    auto future=f.edits[3];
    future.expected=f.edits[0].expected;
    std::swap(future.beforeParent,future.afterParent);
    std::swap(future.beforeBone,future.afterBone);
    input.changes=&future;
    constexpr uint32_t both=MMS_DISPLAY_PREVIEW_CHANGED|MMS_DISPLAY_PREVIEW_LIVE_CHANGED;
    sample.Read(f,input,3,both);
    Check(sample.parents[1].parent.modelIndex==1&&!sample.parents[1].parent.boneIndex&&
          !sample.parents[1].windowStart&&sample.parents[1].windowEnd==30,
          "a future parent edit extends the active window without changing its bone");
    auto unchanged=f.edits[2];unchanged.after=unchanged.before;input.changes=&unchanged;
    sample.Read(f,input,3,0);
    Check(sample.Matches(f),"an unchanged noncanonical IK byte cancels the preceding preview");
    sample.Read(f,f.request,3,both);
    Check(!sample.view.visible&&sample.ik[0]==1&&sample.ik[1]==0x83&&
          sample.parents[1].parent.modelIndex==1&&sample.parents[1].parent.boneIndex==1&&
          sample.parents[1].windowStart==10&&sample.parents[1].windowEnd==30&&
          sample.parents[2].parent.modelIndex==-2&&sample.parents[2].windowEnd==20,
          "display preview samples changed IK, surviving raw IK, external bone and ground together");
    Check(source.Matches(f.first)&&f.first.Digest()==original&&baseline.Matches(f)&&
          PoseRingDigest(f.first)==ring&&f.app->SceneRevision()==revision&&!f.history.UndoCount()&&!f.history.RedoCount(),
          "repeated previews leave keys, live state, bone poses, revision and both histories untouched");
    f.Commit(f.Plan());
    Check(sample.Matches(f),"a real multi-column commit publishes exactly the previewed playhead");
    Check(f.history.History(false)==MMS_OK&&baseline.Matches(f)&&source.Matches(f.first),
          "one undo restores the display preview baseline");

    // Refresh the actual frame and revision for each query, retaining the
    // unchanged registered values from the now undone operation.
    for(int frame:{0,10,20,30,40,-3}) {
        f.app->CurrentFrame()=frame;
        if(frame>=0)DisplayLegacyFrame(f.first,unsigned(frame));
        auto& h=f.request.expected;
        Check(plugins::ReadRegisteredDisplayKeys(*f.app,h,nullptr,0,nullptr,0,nullptr,0)==MMS_OK&&h.frame==frame,
              "display preview refreshes the registered read after seeking");
        const auto slot=frame<0?UINT32_MAX:frame<10?0u:frame<20?3u:frame<30?1u:2u;
        input={h,0,0,nullptr};
        baseline.Read(f,input,slot,0);
        Check(baseline.Matches(f),"baseline matches the native seek at key boundaries and after the tail");
        if(frame<0) {
            sample.Read(f,f.request,slot,MMS_DISPLAY_PREVIEW_CHANGED);
            Check(sample.Matches(f),"a negative playhead keeps the live state while registered bytes change");
        }
    }
    Check(!f.history.UndoCount()&&f.history.RedoCount()==1&&source.Matches(f.first),
          "discarding a display preview after undo retains redo and the registered payload");
}

void DisplayPreviewRejections() {
    DisplayPayloadFixture f;
    DisplayPreviewSample output;
    std::memset(&output,0x5a,sizeof(output));
    const auto expected=output;
    auto input=f.request;
    const auto reject=[&](MmsResult result,uint32_t ik=2,uint32_t parents=3) {
        const auto r=plugins::PreviewDisplayKeyPayload(*f.app,input,output.view,output.ik.data(),ik,
                                                       output.parents.data(),parents);
        if(r!=result)std::fprintf(stderr,"display preview rejection actual=%d expected=%d\n",int(r),int(result));
        Check(r==result&&
              !std::memcmp(&expected.view,&output.view,sizeof(output.view))&&expected.ik==output.ik&&
              !std::memcmp(expected.parents.data(),output.parents.data(),sizeof(output.parents)),
              "a failed display preview must leave its header and both output arrays intact");
        input=f.request;
    };
    reject(MMS_E_MEMORY,1,3);
    reject(MMS_E_MEMORY,2,2);
    ++input.expected.frame;reject(MMS_E_STALE);
    ++input.expected.sceneRevision;reject(MMS_E_STALE);
    ++input.expected.poolGeneration;reject(MMS_E_STALE);
    ++input.expected.object.generation;reject(MMS_E_STALE);
    auto stale=f.edits;
    ++stale.back().beforeParent.boneIndex;
    input.changes=stale.data();reject(MMS_E_STALE);
    stale=f.edits;
    stale[3].afterBone=stale[3].beforeBone;
    input.changes=stale.data();reject(MMS_E_STALE);
    Check(!f.history.UndoCount()&&!f.history.RedoCount(),"failed preview cannot advance history");
}

void DisplayPayloadHistory() {
    DisplayPayloadFixture f;
    const auto original=f.first.Digest(),ring=PoseRingDigest(f.first);
    DisplayTestState before(f.first),after=before;
    after.keys[1].visible=1;
    after.keys[3].visible=0;
    after.ik[3][0]=1;
    after.parents[3][1]={1,1};
    after.parents[3][2]={-2,0};
    const auto* ik=f.first.m->displayKeys[3].ikStates;
    const auto* parents=f.first.m->displayKeys[3].selectorStates;
    const auto dirty=f.first.bones[1];
    const auto dirtyScale=bone_scale::Pose(f.first.raw(),1);
    auto change=f.Plan();
    const auto input=f.edits;
    f.edits={};
    {
        auto cancelled=f.Prepare(change);
        Check(before.Matches(f.first)&&f.first.Digest()==original,"preparing display edits has no live side effects");
    }
    Check(before.Matches(f.first)&&f.first.Digest()==original&&!f.history.UndoCount(),
          "cancelling leaves all nested payloads, poses and history unchanged");
    f.Commit(change);
    // Seek a separate copy of the edited track to check the sampled windows
    // and the corresponding clean bone independently of the new planner.
    after.Restore(f.second);
    SeekModelFrame(f.second.raw(),15,0);
    Check(after.Matches(f.first)&&DisplayFrameEqual(f.first,f.second)&&
          f.firstOrder[1].windowStart==10&&f.firstOrder[1].windowEnd==30&&
          f.firstOrder[2].linkedModel==-2&&f.firstOrder[2].windowEnd==20,
          "visible, IK and external windows match an independent native seek");
    Check(!std::memcmp(f.first.bones[0].trans,f.second.bones[0].trans,sizeof(f.first.bones[0].trans))&&
          bone_scale::Pose(f.first.raw(),0)==bone_scale::Pose(f.second.raw(),0)&&
          !std::memcmp(&dirty,&f.first.bones[1],sizeof(dirty))&&bone_scale::Pose(f.first.raw(),1)==dirtyScale&&
          f.first.morphs[0].value==.75f&&f.first.dirty[1]==1,"display reevaluation preserves unrelated drafts");
    Check(f.first.m->boneKeys[0].allocated==5&&f.first.m->morphKeys[0].allocated==7&&
          f.first.m->maxFrame==99&&f.first.m->searchCursor==5&&PoseRingDigest(f.first)==ring,
          "payload editing leaves other marks, extents, registration cursor and legacy undo ring alone");
    // A subsequent selection belongs to the editor, independently of undo.
    f.first.m->displayKeys[3].allocated=before.keys[3].allocated=after.keys[3].allocated=9;
    Check(f.history.History(false)==MMS_OK&&before.Matches(f.first)&&f.first.m->loadComplete==0x81&&
          f.firstIk[0].enabled==0x82&&f.firstOrder[1].windowStart==0&&f.firstOrder[1].windowEnd==20,
          "undo restores raw flags, original parent windows and the latest selection");
    f.edits=input;
    for(auto& edit:f.edits) {
        edit.expected.selected=before.keys[edit.expected.slot].allocated;
        edit.after=edit.before;edit.afterParent=edit.beforeParent;
        edit.afterObject=edit.beforeObject;edit.afterBone=edit.beforeBone;
    }
    DisplayPayloadFixture::Change noop;
    Check(plugins::PlanDisplayKeyPayload(*f.app,f.request,noop)==MMS_OK&&!noop&&
          f.history.RedoCount()==1&&before.Matches(f.first),"identical raw bytes and parent pairs preserve redo");
    f.app->CurrentFrame()=25;
    DisplayLegacyFrame(f.first,25);
    DisplayLegacyFrame(f.second,25);
    Check(f.history.History(true)==MMS_OK&&after.Matches(f.first)&&DisplayFrameEqual(f.first,f.second)&&
          f.first.m->loadComplete==1&&f.firstOrder[1].windowStart==10&&f.firstOrder[1].windowEnd==30&&
          f.first.m->displayKeys[3].ikStates==ik&&f.first.m->displayKeys[3].selectorStates==parents,
          "redo samples a different playhead and keeps nested storage identities");
}

void DisplayPayloadDrafts() {
    DisplayPayloadFixture f;
    f.first.m->loadComplete=0x41;
    f.firstIk[0].enabled=0x42;
    f.firstOrder[1].windowStart=6;f.firstOrder[1].windowEnd=17;
    const auto checkDraft=[&] {
        return f.first.m->loadComplete==0x41&&f.firstIk[0].enabled==0x42&&
            f.firstOrder[1].linkedBone==0&&f.firstOrder[1].windowStart==6&&f.firstOrder[1].windowEnd==17;
    };
    DisplayPreviewSample preview;
    auto masked=f.request;
    masked.count=4;
    preview.Read(f,masked,3,MMS_DISPLAY_PREVIEW_CHANGED);
    Check(preview.Matches(f),"registered changes fully masked by live drafts have no live effect");
    preview.Read(f,f.request,3,MMS_DISPLAY_PREVIEW_CHANGED|MMS_DISPLAY_PREVIEW_LIVE_CHANGED);
    Check(checkDraft()&&preview.view.visible==0x41&&preview.ik[0]==0x42&&
          preview.parents[1].windowStart==6&&preview.parents[1].windowEnd==17&&
          preview.parents[2].parent.modelIndex==-2&&f.firstOrder[2].linkedModel==-1,
          "display preview preserves draft columns and predicts the clean parent independently");
    f.Commit(f.Plan());
    Check(preview.Matches(f),"display preview matches commit with existing live drafts");
    const auto& key=f.first.m->displayKeys[3];
    Check(!key.visible&&key.ikStates[0]==1&&key.selectorStates[1].boneIndex==1&&
          checkDraft()&&f.firstOrder[2].linkedModel==-2,"same-column drafts survive while clean columns update");
    Check(f.history.History(false)==MMS_OK&&checkDraft()&&f.firstOrder[2].linkedModel==-1,
          "inverse publication keeps drafts and restores a clean selector");
    f.app->CurrentFrame()=-3;
    const auto selectors=f.firstOrder;
    const auto bones=f.first.bones;
    Check(f.history.History(true)==MMS_OK&&!key.visible&&key.ikStates[0]==1&&checkDraft()&&
          !std::memcmp(selectors.data(),f.firstOrder.data(),sizeof(selectors))&&
          !std::memcmp(bones.data(),f.first.bones.data(),sizeof(bones)),
          "redo on a negative playhead edits the registered track without replacing live selectors or bones");
}

void DisplayPayloadRejections() {
    DisplayPayloadFixture f;
    const auto valid=f.edits;
    const auto original=f.first.Digest();
    DisplayTestState before(f.first);
    unsigned rejected=0;
    const auto reject=[&](const char* reason, MmsResult expected=MMS_E_ARGUMENT) {
        DisplayPayloadFixture::Change invalid;
        Check(plugins::PlanDisplayKeyPayload(*f.app,f.request,invalid)==expected&&!invalid&&
              !f.history.UndoCount()&&!f.history.RedoCount(),reason);
        f.edits=valid;
        ++rejected;
    };
    auto& visible=f.edits[1];auto& ik=f.edits[2];auto& parent=f.edits[3];auto& ground=f.edits[4];
    std::swap(f.edits[0],visible);reject("descending display slots reject the entire batch");
    f.edits[0]=visible;reject("duplicate display edits reject the entire batch");
    std::swap(visible,ik);reject("descending display field order rejects");
    std::swap(parent,ground);reject("descending parent columns reject");
    visible.expected.slot=4;reject("out-of-pool slot rejects");
    visible.expected.reserved=1;reject("reserved registered bytes reject");
    ++visible.expected.frame;reject("stale frame rejects",MMS_E_STALE);
    ++visible.expected.previous;reject("stale predecessor rejects",MMS_E_STALE);
    visible.expected.next=0;reject("stale successor rejects",MMS_E_STALE);
    visible.expected.selected=1;reject("stale raw selection rejects",MMS_E_STALE);
    visible.expected.flags^=MMS_DISPLAY_KEY_HAS_IK;reject("stale display columns reject",MMS_E_STALE);
    visible.field=0;reject("unknown display field rejects");
    visible.index=1;reject("visibility requires column zero");
    visible.reserved=1;reject("reserved edit bytes reject");
    ++visible.before;reject("stale visibility rejects",MMS_E_STALE);
    visible.after=2;reject("new noncanonical visibility rejects");
    visible.beforeParent={-1,0};reject("visibility cannot supply a parent");
    ++ik.before;reject("stale IK rejects",MMS_E_STALE);
    ik.index=2;reject("out-of-range IK column rejects");
    ik.after=2;reject("new noncanonical IK rejects");
    ik.afterObject=parent.afterObject;reject("IK cannot supply an object");
    parent.index=3;reject("out-of-range parent column rejects");
    parent.before=1;reject("parent cannot supply a byte");
    ++parent.beforeParent.boneIndex;reject("stale parent pair rejects",MMS_E_STALE);
    ++parent.beforeObject.generation;reject("stale source parent model rejects",MMS_E_STALE);
    ++parent.afterObject.generation;reject("stale destination parent model rejects",MMS_E_STALE);
    parent.beforeBone=parent.afterBone;reject("wrong source parent bone identity rejects",MMS_E_STALE);
    parent.afterBone=parent.beforeBone;reject("wrong destination parent bone identity rejects",MMS_E_STALE);
    parent.afterParent.boneIndex=2;reject("out-of-range parent bone rejects",MMS_E_STALE);
    ground.afterParent.modelIndex=-3;reject("unknown external parent sentinel rejects");
    ground.afterParent.boneIndex=7;reject("a new ground binding requires a canonical bone sentinel");
    ground.beforeObject=parent.beforeObject;reject("inherited parent cannot supply an identity");
    ground.afterBone=parent.afterBone;reject("ground parent cannot supply a bone identity");

    auto* keys=f.first.m->displayKeys;
    auto* saved=keys[0].ikStates;
    keys[0].ikStates=keys[3].ikStates;
    reject("aliased display channels within a model reject");
    keys[0].ikStates=saved;
    auto& other=f.second.m->displayKeys[2];
    auto* previous=other.selectorStates;
    other.selectorStates=keys[3].selectorStates;
    reject("shared nested storage on another model rejects");
    other.selectorStates=previous;
    // Keep slot 3's expected bytes intact while removing it from the chain.
    keys[0].next=1;keys[1].previous=0;
    f.request.expected.keyCount=3;f.request.expected.slotCount=3;
    f.request.count=1;f.request.changes=&visible;
    reject("a detached slot with matching payload cannot be edited");
    keys[0].next=3;keys[1].previous=3;
    Check(f.first.Digest()==original&&before.Matches(f.first),"malformed requests leave the entire source intact");
    std::printf("  display payload: %u invalid inputs rejected\n",rejected);
}

void DisplayPayloadStaleAndOwnership() {
    DisplayPayloadFixture f;
    DisplayTestState original(f.first);
    auto change=f.Plan();
    for(int action=0;action<8;++action) {
        auto transaction=f.Prepare(change);
        auto& key=f.first.m->displayKeys[3];
        auto& peer=f.second.m->displayKeys[2];
        const auto originalPeer=peer;
        auto* originalIk=key.ikStates;
        if(action==0)key.ikStates[1]^=1;
        if(action==1)++f.firstOrder[1].windowStart;
        if(action==2)key.ikStates=f.first.m->displayKeys[1].ikStates;
        if(action==3)++f.app->CurrentFrame();
        if(action==4)peer.selectorStates=key.selectorStates;
        if(action==5)peer.ikStates=key.ikStates;
        if(action==6)std::swap(f.firstIk[0].boneIndex,f.firstIk[1].boneIndex);
        if(action==7)std::swap(f.firstOrder[1].boneIndex,f.firstOrder[2].boneIndex);
        Check(CommitRegistrationNoAllocation(f.history,std::move(transaction))==MMS_E_STALE&&!f.history.UndoCount(),
              "prepared display publication rejects changed nested data, live windows, pointers or playhead");
        if(action==0)key.ikStates[1]^=1;
        if(action==1)--f.firstOrder[1].windowStart;
        if(action==2)key.ikStates=originalIk;
        if(action==3)--f.app->CurrentFrame();
        if(action>=4)peer=originalPeer;
        if(action==6)std::swap(f.firstIk[0].boneIndex,f.firstIk[1].boneIndex);
        if(action==7)std::swap(f.firstOrder[1].boneIndex,f.firstOrder[2].boneIndex);
        Check(original.Matches(f.first),"stale display candidate cannot partially publish another field");
    }
    f.Commit(change);
    DisplayTestState published(f.first);
    failAfter=0;
    const auto failed=f.history.History(false);
    failAfter=-1;
    Check(failed==MMS_E_MEMORY&&published.Matches(f.first)&&f.history.UndoCount()==1,
          "failed inverse preparation preserves display values and history");
    plugins::ForgetSceneObject(f.second.raw());
    plugins::SceneObjectIdentity(f.second.raw());
    Check(f.history.History(false)==MMS_E_STALE&&published.Matches(f.first)&&f.history.UndoCount()==1,
          "an external parent replaced in its own slot cannot capture display replay");
}

// Add a one-link chain to the fixture for this gesture. The two original
// bones retain their display columns and scale state. Bones 2..5 form a
// separate root, joint, effector at +Y and IK target at +X.
void DisplayPayloadIkMatrices(DisplayPayloadFixture& f) {
    auto& model=*f.first.m;
    std::array<mdl::BoneRecord,6> bones{};
    std::array<unsigned char,6> dirty{1,1},selection{};
    std::copy_n(f.first.bones.data(),2,bones.data());
    for (unsigned i=2;i<bones.size();++i) {
        auto& b=bones[i];
        b.parent=i==2?-1:2;b.slotIndex=-1;b.rotQuat[3]=b.rotQuat2[3]=1;
        b.type=mdl::BoneType::RotateMove;
    }
    bones[3].type=mdl::BoneType::UnderIk;
    bones[4].type=mdl::BoneType::Effector;bones[4].parent=3;bones[4].position[1]=1;
    bones[5].type=mdl::BoneType::Ik;bones[5].position[0]=1;
    const auto original=bones;
    std::uint16_t link=3;
    struct Restore {
        DisplayPayloadFixture& f;
        mdl::BoneKey* keys;
        mdl::IkChain chain;
        ~Restore() {
            auto& model=*f.first.m;
            mdl::BoneKeyPoolDestroy(model.boneKeys);
            model.boneKeys=keys;model.boneCount=2;model.boneTable=f.first.bones.data();
            model.bonePhysicsState=f.first.dirty.data();model.boneSelection=f.first.selected.data();
            f.firstIk[0]=chain;
        }
    };
    auto* keys=mdl::BoneKeyPoolCreate(bones.size());
    Check(keys!=nullptr,"allocate independent IK fixture track heads");
    Restore restore{f,model.boneKeys,f.firstIk[0]};
    model.boneKeys=keys;model.boneCount=unsigned(bones.size());model.boneTable=bones.data();
    model.bonePhysicsState=dirty.data();model.boneSelection=selection.data();
    for (unsigned i=0;i<bones.size();++i) keys[i].rotation[3]=1;
    auto& chain=f.firstIk[0];
    chain.boneIndex=5;chain.targetBone=4;chain.linkCount=1;chain.links=&link;
    chain.iterations=4;chain.maxAngle=1;
    auto ik=f.edits[2];
    ik.after=ik.before;
    auto request=f.request;
    request.count=1;request.changes=&ik;
    std::unique_ptr<plugins::UiDisplayDraft> draft;
    Check(plugins::CreateDisplayDraft(*f.app,request,[]{return MMS_OK;},draft)==MMS_OK&&draft,
          "open a single-column IK gesture");
    for (auto enabled : std::array<unsigned char,3>{0,1,0}) {
        ik.after=enabled;
        Check(draft->Stage(request)==MMS_OK&&draft->Accept(false)==MMS_OK,"toggle a live one-link IK chain");
        display_preview::Frame editor(*f.app,true);
        const auto* palette=display_preview::Bones(model);
        const auto& matrix=palette[4].matInit;
        const float x=matrix[4]+matrix[12],y=matrix[5]+matrix[13];
        Check(palette!=bones.data()&&display_preview::IkEnabled(model,0)==bool(enabled)&&
              std::abs(x-float(enabled))<.001f&&std::abs(y-float(!enabled))<.001f&&
              !std::memcmp(bones.data(),original.data(),sizeof(bones))&&
              chain.enabled==0x82&&chain.links==&link&&link==3,
              "IK rotates the private effector between +Y and +X without touching the live link or palette");
    }
}

void DisplayPayloadInteractive() {
    DisplayPayloadFixture f;
    for (auto& bone : f.second.bones)
        for (int i=0;i<4;++i) bone.matExtra[5*i]=1;
    f.second.bones[1].matExtra[12]=7;
    f.edits[1].after=1;
    f.edits[2].after=0;
    struct Runtime { ~Runtime() { plugins::Shutdown(); } } runtime;
    Check(!plugins::NativeHistory(f.app.get()),"display draft starts without a leaked runtime");
    plugins::Initialize(f.app.get());
    auto* history=plugins::NativeHistory(f.app.get());
    Check(history&&!plugins::BoundNativePoseHistory(f.app.get()),"display draft uses ordinary host history");
    f.app->CameraMode()=0;
    auto deltas=f.edits;
    for (auto& d : deltas) {
        d.after=d.before;d.afterParent=d.beforeParent;d.afterObject=d.beforeObject;d.afterBone=d.beforeBone;
    }
    auto baseline=f.request;
    baseline.changes=deltas.data();
    const auto begin=[&] {
        std::unique_ptr<plugins::UiDisplayDraft> draft;
        const auto r=plugins::CreateDisplayDraft(*f.app,baseline,[]{return MMS_OK;},draft);
        Check(r==MMS_OK&&draft&&draft->Current(),"start a display gesture from exact registered samples");
        return draft;
    };
    const auto read=[](const plugins::UiDisplayDraft& draft) {
        DisplayPreviewSample sample;
        sample.view.h={sizeof(sample.view),1,0};
        Check(draft.Read(sample.view,sample.ik.data(),2,sample.parents.data(),3)==MMS_OK,
              "read the last accepted display gesture sample");
        return sample;
    };
    const auto original=f.first.Digest(),peer=f.second.Digest(),revision=f.app->SceneRevision();
    const auto scale=bone_scale::PoseValues(f.first.raw());
    const DisplayTestState before(f.first);
    const auto unchanged=[&] {
        Check(before.Matches(f.first)&&original==f.first.Digest()&&peer==f.second.Digest()&&
              scale==bone_scale::PoseValues(f.first.raw())&&revision==f.app->SceneRevision()&&
              !history->UndoCount()&&!history->RedoCount()&&!f.history.UndoCount()&&!f.history.RedoCount(),
              "display preview leaves both models, registered payloads, pose scales and history untouched");
    };
    DisplayPayloadIkMatrices(f);
    unchanged();
    {
        auto draft=begin();
        auto wrong=f.edits;
        wrong[2].index=1;
        auto request=f.request;
        request.changes=wrong.data();
        Check(draft->Stage(request)==MMS_E_STALE&&read(*draft).Matches(f),
              "one display gesture cannot redirect a delta to another IK column");
        f.second.bones[1].matExtra[15]=0;
        Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(false)==MMS_E_NOT_READY&&read(*draft).Matches(f),
              "an uninitialized external attachment cannot replace the last good pose");
        f.second.bones[1].matExtra[15]=1;
        unchanged();
    }
    {
        auto draft=begin();
        Check(draft->Stage(f.request)==MMS_OK&&read(*draft).Matches(f),
              "staging a pointer sample cannot publish until the callback succeeds");
        for (int pass=0;pass<2;++pass) {
            if (pass) failAfter=0;
            auto result=pass?draft->Stage(f.request):MMS_OK;
            if (result==MMS_OK) result=draft->Accept(false);
            failAfter=-1;
            Check(result==MMS_OK,"accept a display move and repeat it without allocating another palette");
            const auto applied=read(*draft);
            Check(applied.view.activeSlot==3&&applied.view.visible==1&&
                  applied.view.flags==(MMS_DISPLAY_PREVIEW_CHANGED|MMS_DISPLAY_PREVIEW_LIVE_CHANGED)&&
                  !applied.ik[0]&&applied.ik[1]==0x83&&applied.parents[1].parent.boneIndex==1&&
                  applied.parents[1].windowStart==10&&applied.parents[1].windowEnd==30&&
                  applied.parents[2].parent.modelIndex==-2&&applied.parents[2].windowEnd==20,
                  "repeated display samples keep exact IK bytes and active parent windows");
            display_preview::Frame editor(*f.app,true);
            const auto* bones=display_preview::Bones(*f.first.m);
            // The new window starts at frame 10. At frame 15 the clean
            // channel snaps to the frame-20 key, then inherits translation 7.
            Check(bones!=f.first.bones.data()&&display_preview::Visible(*f.first.m)==1&&
                  !display_preview::IkEnabled(*f.first.m,0)&&display_preview::IkEnabled(*f.first.m,1)&&
                  display_preview::Bones(*f.second.m)==f.second.bones.data()&&
                  bones[0].trans[0]==20&&bones[0].matInit[12]==27&&bones[0].matExtra[12]==27&&
                  bones[1].trans[0]==456&&bones[1].matInit[12]==456&&bones[1].matInit[0]==9,
                  "private skinning uses the target window and attachment while retaining dirty pose and scale");
            {
                display_preview::Frame nonEditor(*f.app,false);
                Check(display_preview::Bones(*f.first.m)==f.first.bones.data()&&
                      display_preview::Visible(*f.first.m)==0x81&&display_preview::IkEnabled(*f.first.m,0),
                      "nested non-editor rendering sees only committed display data");
            }
            if (pass) draft.reset();
            Check(display_preview::Bones(*f.first.m)==bones&&bones[0].matInit[12]==27,
                  "an in-flight viewport pass retains its private palette through cancellation");
            unchanged();
        }
        display_preview::Frame cancelled(*f.app,true);
        Check(display_preview::Bones(*f.first.m)==f.first.bones.data()&&
              display_preview::Visible(*f.first.m)==0x81,"destruction cancels the preview for subsequent frames");
    }
    for (auto* component : {&f.second.bones[1].matExtra[12],&f.second.bones[1].position[0]}) {
        auto draft=begin();
        Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(false)==MMS_OK,
              "open a display gesture bound to the second external bone");
        // The first bone still occurs in the registered chain. Changing its
        // live matrix must not invalidate a candidate bound to another bone.
        auto& unused=f.second.bones[0].matExtra[15];
        unused=0;
        auto invalid=f.edits;
        invalid[3].afterParent=invalid[3].beforeParent;
        invalid[3].afterObject=invalid[3].beforeObject;
        invalid[3].afterBone=invalid[3].beforeBone;
        auto request=f.request;
        request.changes=invalid.data();
        Check(draft->Current()&&draft->Stage(request)==MMS_OK&&draft->Accept(false)==MMS_E_NOT_READY&&
              draft->Current()&&read(*draft).parents[1].parent.boneIndex==1,
              "a failed retarget leaves the previous sample and its attachment guards intact");
        unused=1;
        const auto saved=*component;
        {
            display_preview::Frame frame(*f.app,true);
            const auto* frozen=display_preview::Bones(*f.first.m);
            Check(frozen!=f.first.bones.data()&&frozen[0].matInit[12]==27,
                  "the old frame uses the original external translation");
            *component=saved+1;
            Check(f.app->SceneRevision()==revision&&!draft->Current()&&
                  draft->Stage(f.request)==MMS_E_STALE&&draft->Commit()==MMS_E_STALE,
                  "external pose drift without a scene edit rejects repeated input and commit");
            {
                display_preview::Frame stale(*f.app,true);
                Check(display_preview::Bones(*f.first.m)==f.first.bones.data(),
                      "a later viewport pass does not reacquire a stale attachment");
            }
            draft.reset();
            Check(display_preview::Bones(*f.first.m)==frozen&&frozen[0].matInit[12]==27,
                  "the in-flight frame retains its frozen bone after the attachment moved");
        }
        draft=begin();
        Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(false)==MMS_OK,
              "a fresh display gesture resolves the updated external pose");
        {
            display_preview::Frame refreshed(*f.app,true);
            Check(display_preview::Bones(*f.first.m)[0].matInit[12]==28,
                  "a fresh palette includes the changed external position or matrix");
        }
        draft.reset();
        *component=saved;
        unchanged();
    }
    {
        auto draft=begin();
        Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(false)==MMS_OK,"preview before a playhead change");
        ++f.app->CurrentFrame();
        display_preview::Frame invalidated(*f.app,true);
        Check(!draft->Current()&&draft->Stage(f.request)==MMS_E_STALE&&
              display_preview::Bones(*f.first.m)==f.first.bones.data(),
              "a changed playhead invalidates the display gesture before another sample");
        draft.reset();
        --f.app->CurrentFrame();
        unchanged();
    }
    auto draft=begin();
    Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(false)==MMS_OK,"preview before explicit commit");
    const auto expected=read(*draft);
    Check(draft->Stage(f.request)==MMS_OK&&draft->Accept(true)==MMS_OK,
          "UP stages the complete candidate without publishing history");
    unchanged();
    const auto result=draft->Commit();
    draft.reset();
    Check(result==MMS_OK&&expected.Matches(f)&&f.first.bones[0].trans[0]==20&&
          history->UndoCount()==1&&!history->RedoCount()&&!f.history.UndoCount(),
          "one accepted display gesture commits exactly its preview to ordinary host history");
    const DisplayTestState after(f.first);
    Check(history->History(false)==MMS_OK&&before.Matches(f.first)&&!history->UndoCount()&&
          history->RedoCount()==1&&f.firstIk[0].enabled==0x82&&f.firstOrder[1].windowEnd==20,
          "one undo restores raw IK values, parent bindings and active windows");
    Check(history->History(true)==MMS_OK&&after.Matches(f.first)&&expected.Matches(f)&&
          history->UndoCount()==1&&!history->RedoCount(),"redo restores the complete accepted display gesture");
}

void NativeDisplayPayloadChecks() {
    DisplayPayloadPreview();
    DisplayPreviewRejections();
    DisplayPayloadHistory();
    DisplayPayloadDrafts();
    std::puts("  display preview: active slots, live drafts, parent windows, negative frames, rejection and commit parity");
    DisplayPayloadRejections();
    DisplayPayloadStaleAndOwnership();
    DisplayPayloadInteractive();
}
}
