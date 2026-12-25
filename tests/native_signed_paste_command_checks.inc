// Included after the real 420 batch fixtures. Invokes the actual 421 route.
#include "../src/plugins/native_signed_model_convert.hpp"
namespace {
namespace signed_paste_command_checks {
namespace batch = frame_copy_batch_checks;
namespace nf = negative_frames;
using Mode = batch::Mode;
using HistoryMode = batch::HistoryMode;

void HistoryCommand(batch::BatchFixture& fixture, std::uint16_t command) {
    // The production history route requires a main window on the owner thread.
    // Reuse the same hidden fixture host that receives the real Copy command.
    struct MainWindowScope {
        HWND& slot;
        HWND previous;
        ~MainWindowScope() { slot = previous; }
    } window{fixture.app->MainWindow(), fixture.app->MainWindow()};
    window.slot = fixture.controls.host;
    CmdControl400(fixture.app.get(), window.slot, command, 0);
}

void PeerClipboard(HistoryMode mode) {
    batch::BatchFixture f(mode);
    const auto global=batch::Copy(f,Mode::Global,false,true);
    const auto model=batch::Copy(f,Mode::Model,false,true);
    Check(!global->hasNative && !model->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*global) &&
        plugins::FrameCopyBatchCurrent(*f.app,*model),"both real negative-only copy receipts remain current");
    const auto camera=batch::source::Row(*global->negative,2,-40).values[0];
    const auto light=batch::source::Row(*global->negative,3,-70).values[0];
    f.SelectMode(Mode::Global);f.app->CurrentFrame()=-200;
    // Edit a copied source value after the other mode took over the side
    // clipboard. Paste must read the earlier camera and light receipt.
    f.app->CameraPositionX()=float(camera+20);
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Camera,-40),"edit the source after taking the copy receipt");
    const auto originalCount=nf::Count(f.app.get());
    const auto undo=f.history.UndoCount();
    const GlobalPasteKeys native(*f.app);
    const auto keys=batch::copy::NegativeRecord(*f.app,nf::kPmmKey);
    {
        const batch::result::ModelLive before(f);
        failAfter=0;CmdControl400(f.app.get(),nullptr,421,0);failAfter=-1;
        before.Expect(f);
    }
    CmdControl400(f.app.get(),nullptr,421,0);
    const auto selected=batch::source::Capture(*f.app);
    Check(nf::Count(f.app.get())==originalCount+2 && f.history.UndoCount()==undo+1 && native.Same(*f.app) &&
        batch::source::Row(*selected,2,-170).values[0]==camera && batch::source::Row(*selected,3,-200).values[0]==light,
        "421 uses its active-mode frozen values and shared timing and does not write native pools");
    const auto pasted=batch::copy::NegativeRecord(*f.app,nf::kPmmKey);
    HistoryCommand(f,400);
    Check(f.history.RedoCount()==1 && f.history.UndoCount()==undo,"the Undo command traverses exactly one history node");
    Check(native.Same(*f.app) && f.app->CurrentFrame()==-200 && batch::copy::NegativeRecord(*f.app,nf::kPmmKey)==keys,
        "one undo removes both pasted tracks without moving the playhead");
    HistoryCommand(f,401);
    Check(!f.history.RedoCount() && native.Same(*f.app) && batch::copy::NegativeRecord(*f.app,nf::kPmmKey)==pasted,
        "one redo restores both exact pasted rows");

    // A second destination exactly at frame zero must not publish the first
    // negative row, even though it would be individually admissible.
    f.app->CurrentFrame()=-30;
    {const batch::result::ModelLive before(f);CmdControl400(f.app.get(),nullptr,421,0);before.Expect(f);}
    Check(nf::Count(f.app.get())==originalCount+2,"cross-zero paste never partly writes the negative side");
    f.app->CurrentFrame()=-250;
    Check(f.history.Configure(mode,30,1)==MMS_OK,"shrink history below one paste record");
    {const batch::result::ModelLive before(f);CmdControl400(f.app.get(),nullptr,421,0);before.Expect(f);}
    Check(nf::Count(f.app.get())==originalCount+2,"insufficient shared history budget publishes no paste");
}

void StaleAndEmpty() {
    batch::BatchFixture f(HistoryMode::AllOperations);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    const auto* original=f.model.raw();
    plugins::ForgetSceneObject(original);plugins::SceneObjectIdentity(original);
    Check(!plugins::FrameCopyBatchCurrent(*f.app,*receipt),"same-address replacement has a new object identity");
    f.app->CurrentFrame()=-200;
    {const batch::result::ModelLive before(f);CmdControl400(f.app.get(),nullptr,421,0);before.Expect(f);}
    Check(batch::Read(*f.app,Mode::Model,batch::Status::Captured)==receipt,"rejecting a stale paste does not rewrite the receipt");

    batch::Copy(f,Mode::Model,false,false);
    batch::Copy(f,Mode::Global,false,true);
    f.SelectMode(Mode::Model);f.app->CurrentFrame()=-300;
    {const batch::result::ModelLive before(f);CmdControl400(f.app.get(),nullptr,421,0);before.Expect(f);}
    Check(!batch::Read(*f.app,Mode::Model,batch::Status::Empty),"empty active mode cannot consume the other mode's clipboard");
    // A source captured at a shared origin must not be confused with a
    // different mode's side clipboard even when its native portion is empty.
    const auto replacement=batch::Copy(f,Mode::Model,false,true);
    batch::Copy(f,Mode::Global,false,false);
    Check(batch::Read(*f.app,Mode::Model,batch::Status::Captured)==replacement,
        "clearing the global clipboard leaves the model receipt available");
}

void MixedDestinationRefused(HistoryMode historyMode,Mode timeline) {
    batch::BatchFixture f(historyMode);
    const batch::Held peer(batch::Copy(f,batch::Other(timeline),false,true));
    f.SelectMode(timeline);f.SelectSources(false,true);
    const bool global=timeline==Mode::Global;
    if(global) {
        auto* keys=f.app->CameraKeys();
        keys[1].selected=1;
        Check(keys[0].frame==0 && keys[0].eye[0]!=keys[1].eye[0],
            "the native camera source differs from its frame-zero anchor");
    } else {
        f.model.m->boneKeys[0].frame=f.model.m->displayKeys[0].frame=0;
        auto* keys=f.model.m->morphKeys;
        keys[0].frame=0;keys[0].next=1;keys[0].value=.125f;
        keys[1].frame=17;keys[1].previous=0;keys[1].next=0;keys[1].allocated=1;keys[1].value=.625f;
    }
    const auto originalCount=nf::Count(f.app.get());
    const batch::result::ModelLive beforeCopy(f);
    CmdControl400(f.app.get(),nullptr,420,0);beforeCopy.Expect(f);
    const batch::Held active(batch::Read(*f.app,timeline,batch::Status::Captured));
    const auto& receipt=*active.batch;
    Check(receipt.hasNative && receipt.negative && receipt.first==-70 &&
        receipt.nativeFirst==(global?21u:17u) && f.history.RedoCount()==1 &&
        plugins::FrameCopyBatchCurrent(*f.app,receipt) && plugins::FrameCopyBatchCurrent(*f.app,*peer.batch),
        "real 420 produces a current mixed receipt with a separate native origin and pending redo");
    if(global) {
        Check(receipt.global && receipt.global->payload.cameras.size()==1 &&
            receipt.global->payload.cameras[0].frame==0 &&
            receipt.global->payload.cameras[0].eye[0]!=f.app->CameraKeys()[0].eye[0],
            "global receipt would overwrite the camera anchor at zero");
    } else {
        Check(receipt.model && receipt.model->payload.morphs.size()==1 &&
            receipt.model->payload.morphs[0].key.frame==0 &&
            receipt.model->payload.morphs[0].key.value!=f.model.m->morphKeys[0].value,
            "model receipt would overwrite the morph anchor at zero");
    }
    const auto& negativeSource=global ? batch::source::Row(*receipt.negative,2,-40) :
        batch::source::Row(*receipt.negative,0,-55,true);
    const batch::source::RawClip raw(*f.app);
    for(const int nativeDestination:{0,1}) {
        const auto nativeOffset=std::int64_t(receipt.nativeFirst)-receipt.first;
        f.app->CurrentFrame()=int(nativeDestination-nativeOffset);
        std::int32_t negativeFrame=0,nativeFrame=-1;
        Check(plugins::ResolveSignedPasteFrame(f.app->CurrentFrame(),negativeSource.frame-receipt.first,negativeFrame) &&
            negativeFrame<0 && plugins::ResolveSignedPasteFrame(f.app->CurrentFrame(),nativeOffset,nativeFrame) &&
            nativeFrame==nativeDestination,"a single copied track would span a negative row and native zero or one");
        const batch::result::ModelLive before(f);
        const auto light=batch::copy::Bytes(&f.app->SceneLight(),sizeof(D3DLIGHT9));
        std::shared_ptr<plugins::HistoryChange> nativePlan;
        // Probe the existing detached paste planner, not a legacy registrar or
        // a temporary playhead seek. Even with rebased frames it refuses this
        // negative playhead. Remove this diagnostic when a signed planner exists.
        if(global) {
            auto source=receipt.global->payload;source.frameOffset=unsigned(nativeDestination);
            Check(plugins::PlanGlobalKeyPaste(*f.app,source,nativePlan)==MMS_E_ARGUMENT && !nativePlan,
                "global native paste planner does not prepare at a negative real playhead");
        } else {
            auto source=receipt.model->payload;source.frameOffset=unsigned(nativeDestination);
            Check(plugins::PlanModelKeyPaste(*f.app,0,source,nativePlan)==MMS_E_ARGUMENT && !nativePlan,
                "model native paste planner does not prepare at a negative real playhead");
        }
        before.Expect(f);
        CmdControl400(f.app.get(),nullptr,421,0);before.Expect(f);raw.Expect(*f.app);
        Check(light==batch::copy::Bytes(&f.app->SceneLight(),sizeof(D3DLIGHT9)) &&
            f.history.RedoCount()==1 && nf::Count(f.app.get())==originalCount &&
            batch::Read(*f.app,timeline,batch::Status::Captured)==active.batch &&
            batch::Read(*f.app,batch::Other(timeline),batch::Status::Captured)==peer.batch &&
            plugins::FrameCopyBatchCurrent(*f.app,receipt) && plugins::FrameCopyBatchCurrent(*f.app,*peer.batch),
            "mixed refusal keeps the playhead keys anchors history and both current copy receipts");
        active.Expect();peer.Expect();
    }
}

void FrozenTrackNames() {
    batch::BatchFixture f(HistoryMode::AllOperations);
    batch::source::Parent target;
    f.app->ModelSlot(1)=target.model.raw();
    f.SelectMode(Mode::Model);f.SelectSources(false,false);
    // Copy the second occurrence of a duplicate, then rename that source.
    std::strcpy(f.model.bones[0].name,"same");std::strcpy(f.model.bones[1].name,"same");
    std::strcpy(target.model.bones[0].name,"same");std::strcpy(target.model.bones[1].name,"same");
    f.model.bones[1].trans[0]=13.5f;
    constexpr int sourceFrame = -68;
    Check(nf::RegisterBone(f.model.raw(),1,sourceFrame),"seed second occurrence on its own frame");
    nf::SelectRange(f.app.get(),sourceFrame,sourceFrame);
    CmdControl400(f.app.get(),nullptr,420,0);
    const auto receipt=batch::Read(*f.app,Mode::Model,batch::Status::Captured);
    const auto& source=batch::source::Row(*receipt->negative,1,sourceFrame);
    Check(receipt->negative->keys.size()==1 && source.occurrence==1 && source.values[0]==13.5,
        "420 freezes the single selected occurrence and payload");
    std::strcpy(f.model.bones[1].name,"changed");
    f.app->SelectedModelSlot()=1;f.app->CurrentFrame()=-90;
    const auto undo=f.history.UndoCount();
    CmdControl400(f.app.get(),nullptr,421,0);
    const auto pasted=batch::source::Capture(*f.app);
    Check(f.history.UndoCount()==undo+1 && pasted->keys.size()==1 &&
        batch::source::Row(*pasted,1,-90).values[0]==13.5 && target.model.bones[0].trans[0]==0,
        "cross-model 421 resolves the copied duplicate by frozen name and occurrence");
    f.history.Reset();f.history.Collect();nf::Reset(f.app.get());f.app->ModelSlot(1)=nullptr;
}

void CrossZeroGlobalCommitUndoRedo(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Global);
    // Normalize the native camera pool to a valid chain (BatchFixture leaves an
    // unlinked synthetic slot that PlanCameraKeyPastePart rightly rejects).
    auto* camPool=f.app->CameraKeys();
    const auto camCap=mdl::KeyPoolCapacity(camPool);
    for(std::size_t i=1;i<camCap;++i)camPool[i]=mdl::CameraKey{};
    camPool[0].frame=0;camPool[0].previous=0;camPool[0].next=0;
    camPool[0].fov=30;camPool[0].perspective=1;camPool[0].parentModel=-1;camPool[0].parentBone=-1;
    f.app->CameraFov()=30.f;
    f.app->CameraPositionX()=11.f;
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Camera,-40),"register camera at -40 for cross-zero paste");
    f.app->LightColor()[0]=0.25f;
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Light,-70),"register light at -70 for cross-zero paste");
    const auto receipt=batch::Copy(f,Mode::Global,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "cross-zero global copy receipt is valid and negative-only");
    const auto expectedCamX=batch::source::Row(*receipt->negative,2,-40).values[0];
    const auto expectedLightR=batch::source::Row(*receipt->negative,3,-70).values[3];
    const auto beforeCount=nf::Count(f.app.get());
    const auto beforeCam0X=f.app->CameraKeys()[0].eye[0];
    const auto beforeUndo=f.history.UndoCount();

    f.app->CurrentFrame()=-30; // light(-70) -> -30 (neg), camera(-40) -> 0 (nonNeg)
    CmdControl400(f.app.get(),nullptr,421,0);
    const auto after=batch::source::Capture(*f.app);
    Check(nf::Count(f.app.get())==beforeCount+1 && f.history.UndoCount()==beforeUndo+1 &&
        batch::source::Row(*after,3,-30).values[3]==expectedLightR &&
        f.app->CameraKeys()[0].eye[0]==float(expectedCamX),
        "cross-zero global 421 commits negative light and frame-0 camera in one SharedHistory node");

    HistoryCommand(f,400);
    Check(f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        f.app->CameraKeys()[0].eye[0]==beforeCam0X,
        "one Undo removes both negative and frame-0 cross-zero pasted keys");

    HistoryCommand(f,401);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.app->CameraKeys()[0].eye[0]==float(expectedCamX),
        "one Redo restores both negative and frame-0 cross-zero pasted keys");
}

void CrossZeroModelCommitUndoRedo(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    // Reset negative store and normalize native model pool root slots to valid
    // frame-0 anchors so the copied batch contains strictly morph(-70) + bone(-40).
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    // Bone 0 at -40, morph 0 at -70; paste at origin -30 so morph -> -30 (neg) and bone -> 0 (nonNeg).
    f.model.bones[0].trans[0]=9.5f;
    Check(nf::RegisterBone(f.model.raw(),0,-40),"register bone at -40 for cross-zero paste");
    f.model.morphs[0].value=0.75f;
    Check(nf::RegisterMorph(f.model.raw(),0,-70,0.75f),"register morph at -70 for cross-zero paste");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "cross-zero model copy receipt is valid and negative-only");
    const auto beforeCount=nf::Count(f.app.get());
    const auto beforeBone0X=f.model.m->boneKeys[0].position[0];
    const auto beforeUndo=f.history.UndoCount();

    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,421,0);
    const auto after=batch::source::Capture(*f.app);
    Check(nf::Count(f.app.get())==beforeCount+1 && f.history.UndoCount()==beforeUndo+1 &&
        batch::source::Row(*after,0,-30,true).values[0]==0.75 &&
        f.model.m->boneKeys[0].position[0]==9.5f,
        "cross-zero model 421 commits negative morph and frame-0 bone in one SharedHistory node");

    HistoryCommand(f,400);
    Check(f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        f.model.m->boneKeys[0].position[0]==beforeBone0X,
        "one Undo removes both negative morph and frame-0 bone cross-zero pasted keys");

    HistoryCommand(f,401);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.model.m->boneKeys[0].position[0]==9.5f,
        "one Redo restores both negative morph and frame-0 bone cross-zero pasted keys");
}

void CrossZeroModelDisplayCommitUndoRedo(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    f.model.m->displayKeys[0].visible=1;
    f.model.m->loadComplete=1;
    Check(nf::RegisterMorph(f.model.raw(),0,-70,0.5f),"register negative morph at -70");
    f.model.m->loadComplete=0;
    const bool hasIk=f.model.m->ikChainCount>0 && f.model.m->ikChains && f.model.m->displayKeys[0].ikStates;
    const unsigned char beforeIk=hasIk?f.model.m->displayKeys[0].ikStates[0]:0;
    const unsigned char targetIk=beforeIk?0:1;
    if(hasIk)f.model.m->ikChains[0].enabled=targetIk;
    Check(nf::RegisterDisplay(f.model.raw(),-40),"register negative display (visible=0) at -40");
    f.model.m->loadComplete=1;
    if(hasIk)f.model.m->ikChains[0].enabled=beforeIk;
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "display cross-zero receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    const auto beforeDisplayVis=f.model.m->displayKeys[0].visible;
    f.app->CurrentFrame()=-30; // morph -> -30 (neg), display -> 0 (nonNeg)
    CmdControl400(f.app.get(),nullptr,421,0);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.model.m->displayKeys[0].visible==0 &&
        (!hasIk || f.model.m->displayKeys[0].ikStates[0]==targetIk),
        "cross-zero model batch commits negative morph and frame-0 display visibility/IK in one node");
    Check(f.history.History(false)==MMS_OK &&
        f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        f.model.m->displayKeys[0].visible==beforeDisplayVis &&
        (!hasIk || f.model.m->displayKeys[0].ikStates[0]==beforeIk),
        "undo reverts cross-zero display visibility/IK and negative morph");
    Check(f.history.History(true)==MMS_OK &&
        f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.model.m->displayKeys[0].visible==0 &&
        (!hasIk || f.model.m->displayKeys[0].ikStates[0]==targetIk),
        "redo reapplies cross-zero display visibility/IK and negative morph");
}

void CrossZeroModelMirrorCommitUndoRedo(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    f.model.m->boneKeys[0].position[0]=1.0f;
    f.model.m->boneTable[0].slotIndex=-1;
    f.model.m->boneTable[0].trans[0]=4.5f;f.model.m->boneTable[0].trans[1]=0;f.model.m->boneTable[0].trans[2]=0;
    f.model.m->boneTable[0].rotQuat[0]=0.0f;f.model.m->boneTable[0].rotQuat[1]=0.2f;
    f.model.m->boneTable[0].rotQuat[2]=0.0f;f.model.m->boneTable[0].rotQuat[3]=std::sqrt(1.0f-0.04f);
    Check(nf::RegisterBone(f.model.raw(),0,-70),"register negative bone at -70 for mirror");
    f.model.m->boneTable[0].trans[0]=8.25f;
    f.model.m->boneTable[0].rotQuat[1]=0.25f;
    f.model.m->boneTable[0].rotQuat[3]=std::sqrt(1.0f-0.0625f);
    Check(nf::RegisterBone(f.model.raw(),0,-40),"register negative bone at -40 for mirror");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "mirror cross-zero receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30; // -70 -> -30 (neg), -40 -> 0 (nonNeg)
    CmdControl400(f.app.get(),nullptr,422,0);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        std::abs(f.model.m->boneKeys[0].position[0]+8.25f)<1e-4f &&
        std::abs(f.model.m->boneKeys[0].rotation[1]+0.25f)<1e-4f,
        "422 mirror cross-zero commits mirrored negative and frame-0 bone keys in one node");
    Check(f.history.History(false)==MMS_OK &&
        f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        std::abs(f.model.m->boneKeys[0].position[0]-1.0f)<1e-4f,
        "undo reverts both mirrored negative and frame-0 bone keys");
    Check(f.history.History(true)==MMS_OK &&
        f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        std::abs(f.model.m->boneKeys[0].position[0]+8.25f)<1e-4f &&
        std::abs(f.model.m->boneKeys[0].rotation[1]+0.25f)<1e-4f,
        "redo restores both mirrored negative and frame-0 bone keys");
}

void CrossZeroModelMirrorLeftRightCommitUndoRedo(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->boneKeys[1].frame=0;f.model.m->boneKeys[1].previous=0;f.model.m->boneKeys[1].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    std::strcpy(f.model.m->boneTable[0].name,"\x8d\xb6\x98\x72"); // Shift-JIS 左腕
    std::strcpy(f.model.m->boneTable[1].name,"\x89\x45\x98\x72"); // Shift-JIS 右腕
    f.model.m->boneTable[0].slotIndex=-1;
    f.model.m->boneTable[1].slotIndex=-1;
    f.model.m->boneKeys[0].position[0]=1.0f;
    f.model.m->boneKeys[1].position[0]=2.0f;
    f.model.m->boneTable[0].trans[0]=4.5f;
    f.model.m->boneTable[0].rotQuat[0]=0.0f;f.model.m->boneTable[0].rotQuat[1]=0.2f;
    f.model.m->boneTable[0].rotQuat[2]=0.0f;f.model.m->boneTable[0].rotQuat[3]=std::sqrt(1.0f-0.04f);
    Check(nf::RegisterBone(f.model.raw(),0,-70),"register left bone at -70 for L/R mirror");
    f.model.m->boneTable[0].trans[0]=8.25f;
    f.model.m->boneTable[0].rotQuat[1]=0.25f;
    f.model.m->boneTable[0].rotQuat[3]=std::sqrt(1.0f-0.0625f);
    Check(nf::RegisterBone(f.model.raw(),0,-40),"register left bone at -40 for L/R mirror");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "L/R mirror cross-zero receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,422,0);
    const auto after=batch::source::Capture(*f.app);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        std::abs(f.model.m->boneKeys[0].position[0]-1.0f)<1e-4f &&
        std::abs(f.model.m->boneKeys[1].position[0]+8.25f)<1e-4f &&
        std::abs(batch::source::Row(*after,1,-30,false).values[0]+4.5)<1e-4,
        "422 L/R mirror maps both negative and frame-0 keys onto opposite bone");
    Check(f.history.History(false)==MMS_OK &&
        f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        std::abs(f.model.m->boneKeys[0].position[0]-1.0f)<1e-4f &&
        std::abs(f.model.m->boneKeys[1].position[0]-2.0f)<1e-4f,
        "undo reverts both L/R mirrored negative and frame-0 keys");
    Check(f.history.History(true)==MMS_OK &&
        f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        std::abs(f.model.m->boneKeys[1].position[0]+8.25f)<1e-4f,
        "redo restores both L/R mirrored negative and frame-0 keys");
}

void CrossZeroModelMirrorFixedAxisRefused(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    f.model.m->boneTable[0].slotIndex=-1;
    f.model.m->boneTable[0].type=mdl::BoneType::FixedAxis;
    f.model.m->boneKeys[0].position[0]=1.0f;
    f.model.m->boneTable[0].trans[0]=4.5f;
    Check(nf::RegisterBone(f.model.raw(),0,-70),"register fixed-axis bone at -70");
    f.model.m->boneTable[0].trans[0]=8.25f;
    Check(nf::RegisterBone(f.model.raw(),0,-40),"register fixed-axis bone at -40");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "fixed-axis mirror receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,422,0);
    Check(f.history.UndoCount()==beforeUndo && nf::Count(f.app.get())==beforeCount &&
        std::abs(f.model.m->boneKeys[0].position[0]-1.0f)<1e-4f,
        "422 mirror cross-zero atomically refuses FixedAxis bone");
}

void CrossZeroModelMirrorDuplicateNameRefused(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->boneKeys[1].frame=0;f.model.m->boneKeys[1].previous=0;f.model.m->boneKeys[1].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    std::strcpy(f.model.m->boneTable[0].name,"dup_bone");
    std::strcpy(f.model.m->boneTable[1].name,"dup_bone");
    f.model.m->boneTable[0].slotIndex=-1;
    f.model.m->boneTable[1].slotIndex=-1;
    f.model.m->boneKeys[0].position[0]=1.0f;
    f.model.m->boneTable[0].trans[0]=4.5f;
    Check(nf::RegisterBone(f.model.raw(),0,-70),"register duplicate-name bone at -70");
    f.model.m->boneTable[0].trans[0]=8.25f;
    Check(nf::RegisterBone(f.model.raw(),0,-40),"register duplicate-name bone at -40");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "duplicate-name mirror receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,422,0);
    Check(f.history.UndoCount()==beforeUndo && nf::Count(f.app.get())==beforeCount &&
        std::abs(f.model.m->boneKeys[0].position[0]-1.0f)<1e-4f,
        "422 mirror cross-zero atomically refuses ambiguous duplicate bone name");
}

void CrossZeroGlobalBudgetRefused(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Global);
    auto* camPool=f.app->CameraKeys();
    const auto camCap=mdl::KeyPoolCapacity(camPool);
    for(std::size_t i=1;i<camCap;++i)camPool[i]=mdl::CameraKey{};
    camPool[0].frame=0;camPool[0].previous=0;camPool[0].next=0;
    camPool[0].fov=30;camPool[0].perspective=1;camPool[0].parentModel=-1;camPool[0].parentBone=-1;
    f.app->CameraFov()=30.f;
    f.app->CameraPositionX()=11.f;
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Camera,-40),"register camera at -40 for budget test");
    f.app->LightColor()[0]=0.25f;
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Light,-70),"register light at -70 for budget test");
    const auto receipt=batch::Copy(f,Mode::Global,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "budget test receipt is negative-only");
    const auto beforeCount=nf::Count(f.app.get());
    const auto beforeCam0X=f.app->CameraKeys()[0].eye[0];
    Check(f.history.Configure(mode,30,1)==MMS_OK,"shrink history budget below aggregate charge");
    const auto beforeUndo=f.history.UndoCount();
    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,421,0);
    Check(nf::Count(f.app.get())==beforeCount && f.history.UndoCount()==beforeUndo &&
        f.app->CameraKeys()[0].eye[0]==beforeCam0X,
        "over-budget cross-zero global paste publishes neither negative nor frame-0 key");
}

void FilterNegativeDisplayRows(MMDApp& app, bool dropVisible, bool dropSelector0) {
    pmm_extension::Document doc;
    nf::Capture(app, doc);
    std::vector<pmm_extension::Record> outRecords;
    constexpr std::size_t kStride = 164;
    auto readU32 = [](const std::uint8_t* p) -> std::uint32_t {
        return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
               (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
    };
    auto writeU32 = [](std::uint8_t* p, std::uint32_t v) {
        p[0] = std::uint8_t(v & 0xFF); p[1] = std::uint8_t((v >> 8) & 0xFF);
        p[2] = std::uint8_t((v >> 16) & 0xFF); p[3] = std::uint8_t((v >> 24) & 0xFF);
    };
    for (const auto& rec : doc.records) {
        if (rec.key != nf::kPmmKey) continue;
        Check(rec.value.size() >= 8 && (rec.value.size() - 8) % kStride == 0,
            "kPmmKey payload has valid stride");
        const auto count = readU32(rec.value.data() + 4);
        std::vector<std::uint8_t> kept(rec.value.begin(), rec.value.begin() + 8);
        std::uint32_t outCount = 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto* row = rec.value.data() + 8 + std::size_t(i) * kStride;
            const auto kind = readU32(row + 4);
            const auto target = static_cast<std::int32_t>(readU32(row + 8));
            if (kind == 3 && ((dropVisible && target == -1) || (dropSelector0 && target == -1000000)))
                continue;
            kept.insert(kept.end(), row, row + kStride);
            ++outCount;
        }
        writeU32(kept.data() + 4, outCount);
        outRecords.push_back({rec.key, std::move(kept)});
    }
    doc.records = std::move(outRecords);
    Check(nf::Load(app, doc), "reload filtered negative display keys");
}

void CrossZeroModelDisplayPreservesExistingVisible(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    f.model.m->displayKeys[0].visible=0;
    f.model.m->loadComplete=1;
    Check(nf::RegisterMorph(f.model.raw(),0,-70,0.5f),"register negative morph at -70 for preserve-visible");
    f.model.m->loadComplete=0;
    const bool hasIk=f.model.m->ikChainCount>0 && f.model.m->ikChains && f.model.m->displayKeys[0].ikStates;
    const unsigned char beforeIk=hasIk?f.model.m->displayKeys[0].ikStates[0]:0;
    const unsigned char targetIk=beforeIk?0:1;
    if(hasIk)f.model.m->ikChains[0].enabled=targetIk;
    Check(nf::RegisterDisplay(f.model.raw(),-40),"register negative display at -40 for preserve-visible");
    f.model.m->loadComplete=1;
    if(hasIk)f.model.m->ikChains[0].enabled=beforeIk;
    FilterNegativeDisplayRows(*f.app, true, false);
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "preserve-visible receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30; // morph -> -30 (neg), display IK/selector -> 0 (nonNeg)
    CmdControl400(f.app.get(),nullptr,421,0);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.model.m->displayKeys[0].visible==0 &&
        (!hasIk || f.model.m->displayKeys[0].ikStates[0]==targetIk),
        "cross-zero display paste without target==-1 preserves existing frame-0 visible==0");
    Check(f.history.History(false)==MMS_OK &&
        f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1 &&
        nf::Count(f.app.get())==beforeCount &&
        f.model.m->displayKeys[0].visible==0 &&
        (!hasIk || f.model.m->displayKeys[0].ikStates[0]==beforeIk),
        "undo reverts preserve-visible display paste cleanly");
}

void CrossZeroModelDisplayMissingSelectorSlot0Refused(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    f.model.m->displayKeys[0].visible=1;
    std::array<mdl::BoneOrderEntry,2> order{};
    order[0].boneIndex=-1;order[0].linkedModel=-1;order[0].linkedBone=-1;
    order[1].boneIndex=0;order[1].linkedModel=-1;order[1].linkedBone=-1;
    std::array<mdl::BoneReference,2> parentStorage{};
    parentStorage[0]={-1,-1};parentStorage[1]={-1,-1};
    auto* origOrder=f.model.m->boneOrderTable;
    const auto origOrderCount=f.model.m->boneOrderCount;
    auto* origParents=f.model.m->displayKeys[0].selectorStates;
    f.model.m->boneOrderTable=order.data();
    f.model.m->boneOrderCount=2;
    f.model.m->displayKeys[0].selectorStates=parentStorage.data();
    struct OrderGuard {
        mdl::ModelRecord* m;
        void* origOrder;
        std::uint32_t origOrderCount;
        mdl::BoneReference* origParents;
        ~OrderGuard() {
            m->boneOrderTable=origOrder;
            m->boneOrderCount=origOrderCount;
            m->displayKeys[0].selectorStates=origParents;
        }
    } guard{f.model.m.get(), origOrder, origOrderCount, origParents};
    f.model.m->loadComplete=1;
    Check(nf::RegisterMorph(f.model.raw(),0,-70,0.5f),"register negative morph at -70 for missing-slot0");
    Check(nf::RegisterDisplay(f.model.raw(),-40),"register negative display at -40 for missing-slot0");
    FilterNegativeDisplayRows(*f.app, false, true);
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "missing-slot0 receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30; // morph -> -30 (neg), display selector[1] without slot 0 -> 0 (nonNeg)
    CmdControl400(f.app.get(),nullptr,421,0);
    Check(f.history.UndoCount()==beforeUndo && nf::Count(f.app.get())==beforeCount,
        "cross-zero display paste omitting external parent selector slot 0 is atomically refused");
}

void CrossZeroModelPreservesFrame0Authoring(HistoryMode mode) {
    batch::BatchFixture f(mode);
    f.SelectMode(Mode::Model);
    nf::Reset(f.app.get());
    f.model.m->boneKeys[0].frame=0;f.model.m->boneKeys[0].previous=0;f.model.m->boneKeys[0].next=0;
    f.model.m->morphKeys[0].frame=0;f.model.m->morphKeys[0].previous=0;f.model.m->morphKeys[0].next=0;
    f.model.m->displayKeys[0].frame=0;f.model.m->displayKeys[0].previous=0;f.model.m->displayKeys[0].next=0;
    // Seed authored frame-0 bone and morph values.
    f.model.m->boneTable[0].slotIndex=-1;
    f.model.m->boneKeys[0].position[0]=1.25f;
    f.model.m->boneKeys[0].position[1]=2.5f;
    f.model.m->boneKeys[0].position[2]=3.75f;
    f.model.m->boneKeys[0].rotation[0]=0.0f;
    f.model.m->boneKeys[0].rotation[1]=0.0f;
    f.model.m->boneKeys[0].rotation[2]=0.0f;
    f.model.m->boneKeys[0].rotation[3]=1.0f;
    f.model.m->morphKeys[0].value=0.25f;
    // Copy negative bone at -70 (-> -30 neg) and morph at -40 (-> 0 nonNeg).
    f.model.bones[0].trans[0]=6.0f;
    Check(nf::RegisterBone(f.model.raw(),0,-70),"register negative bone at -70 for frame-0 authoring");
    f.model.morphs[0].value=0.85f;
    Check(nf::RegisterMorph(f.model.raw(),0,-40,0.85f),"register negative morph at -40 for frame-0 authoring");
    f.SelectSources(false,true);
    const auto receipt=batch::Copy(f,Mode::Model,false,true);
    Check(receipt && !receipt->hasNative && plugins::FrameCopyBatchCurrent(*f.app,*receipt),
        "frame-0 authoring receipt is negative-only");
    const auto beforeUndo=f.history.UndoCount();
    const auto beforeCount=nf::Count(f.app.get());
    f.app->CurrentFrame()=-30;
    CmdControl400(f.app.get(),nullptr,421,0);
    const auto after=batch::source::Capture(*f.app);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount(),
        "frame-0 authoring paste committed one undo node");
    Check(nf::Count(f.app.get())==beforeCount+1,
        "frame-0 authoring paste added one negative bone key");
    Check(batch::source::Row(*after,0,-30,false).values[0]==6.0,
        "frame-0 authoring paste stored negative bone x=6.0 at -30");
    Check(f.model.m->morphKeys[0].value==0.85f,
        "frame-0 authoring paste updated frame-0 morph to 0.85");
    Check(f.model.m->boneKeys[0].position[0]==1.25f &&
        f.model.m->boneKeys[0].position[1]==2.5f &&
        f.model.m->boneKeys[0].position[2]==3.75f,
        "frame-0 authoring paste preserved untouched frame-0 bone authoring");
    HistoryCommand(f,400);
    Check(f.history.UndoCount()==beforeUndo && f.history.RedoCount()==1,
        "frame-0 authoring undo traversed one history node");
    Check(nf::Count(f.app.get())==beforeCount,
        "frame-0 authoring undo removed negative bone key");
    Check(f.model.m->morphKeys[0].value==0.25f,
        "frame-0 authoring undo restored frame-0 morph to 0.25");
    Check(f.model.m->boneKeys[0].position[0]==1.25f &&
        f.model.m->boneKeys[0].position[1]==2.5f &&
        f.model.m->boneKeys[0].position[2]==3.75f,
        "frame-0 authoring undo preserved untouched frame-0 bone authoring");
    HistoryCommand(f,401);
    Check(f.history.UndoCount()==beforeUndo+1 && !f.history.RedoCount() &&
        nf::Count(f.app.get())==beforeCount+1 &&
        f.model.m->morphKeys[0].value==0.85f &&
        f.model.m->boneKeys[0].position[0]==1.25f &&
        f.model.m->boneKeys[0].position[1]==2.5f &&
        f.model.m->boneKeys[0].position[2]==3.75f,
        "one redo reapplies frame-0 morph and leaves untouched frame-0 bone intact");
}
}

void NativeSignedPasteCommandChecks() {
    using namespace signed_paste_command_checks;
    for(auto mode:{HistoryMode::AllOperations,HistoryMode::ExplicitOnly}) {
        PeerClipboard(mode);
        CrossZeroGlobalCommitUndoRedo(mode);
        CrossZeroGlobalBudgetRefused(mode);
        CrossZeroModelCommitUndoRedo(mode);
        CrossZeroModelDisplayCommitUndoRedo(mode);
        CrossZeroModelDisplayPreservesExistingVisible(mode);
        CrossZeroModelDisplayMissingSelectorSlot0Refused(mode);
        CrossZeroModelPreservesFrame0Authoring(mode);
        CrossZeroModelMirrorCommitUndoRedo(mode);
        CrossZeroModelMirrorLeftRightCommitUndoRedo(mode);
        CrossZeroModelMirrorFixedAxisRefused(mode);
        CrossZeroModelMirrorDuplicateNameRefused(mode);
        MixedDestinationRefused(mode,Mode::Global);
        MixedDestinationRefused(mode,Mode::Model);
    }
    StaleAndEmpty();
    FrozenTrackNames();
}
}
