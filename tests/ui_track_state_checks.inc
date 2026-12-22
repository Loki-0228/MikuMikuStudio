// Only the isolated test host checks native state. The ordinary DLL has
// the public model reference and receives caller-owned rows.
struct TrackSample {
    MmsPoseTrackViewV1 view{};
    std::vector<MmsPoseTrackStateV1> rows;
};

TrackSample CheckTrackRead(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner) {
    const auto& model=*mdl::Mdl(app.ModelSlot(owner.modelSlot));
    TrackSample sample;
    auto& view=sample.view;
    view.h=H<MmsPoseTrackViewV1>();
    view.object=owner.object;
    view.modelSlot=UINT32_MAX;
    sample.rows.resize(size_t(model.boneCount)+model.morphCount);
    const auto flags=(model.boneCount&&model.boneKeyCursors?MMS_POSE_HAS_BONE_CURSORS:0u) |
                     (model.boneCount&&model.boneTrackActive?MMS_POSE_HAS_BONE_ACTIVE:0u) |
                     (model.morphCount&&model.morphKeyCursors?MMS_POSE_HAS_MORPH_CURSORS:0u) |
                     (model.morphCount&&model.morphTrackActive?MMS_POSE_HAS_MORPH_ACTIVE:0u);
    Require(!probe.trackStates(&view,sample.rows.empty()?nullptr:sample.rows.data(),uint32_t(sample.rows.size()))&&
            view.modelSlot==owner.modelSlot&&!std::memcmp(&view.object,&owner.object,sizeof(view.object))&&
            view.projectEpoch==owner.projectEpoch&&view.sceneRevision==app.SceneRevision()&&
            view.frame==app.CurrentFrame()&&view.boneCount==model.boneCount&&view.morphCount==model.morphCount&&
            view.bonePoolGeneration==(model.boneCount?mdl::BoneKeyPoolIdentity(model.boneKeys):0)&&
            view.morphPoolGeneration==(model.morphCount?mdl::MorphKeyPoolIdentity(model.morphKeys):0)&&
            view.displayPoolGeneration==mdl::KeyPoolIdentity(model.displayKeys)&&
            view.keyframeSlotCursor==model.searchCursor&&!view.reserved2&&
            view.flags==flags&&!view.reserved,"playback tracks match the sampled model, arrays, pools and frame");
    const auto& display=view.display;
    Require(display.cursor==model.displayKeyCursor&&display.active==model.displayTrackActive&&
            !display.reserved[0]&&!display.reserved[1]&&!display.reserved[2],
            "the display cursor and raw activity byte are part of the header");
    for(size_t i=0;i<sample.rows.size();++i){
        const bool bone=i<model.boneCount;
        const auto index=bone?i:i-model.boneCount;
        const auto* cursor=bone?model.boneKeyCursors:model.morphKeyCursors;
        const auto* active=bone?model.boneTrackActive:model.morphTrackActive;
        const auto& row=sample.rows[i];
        Require(row.cursor==(cursor?cursor[index]:0)&&row.active==(active?active[index]:0)&&
                !row.reserved[0]&&!row.reserved[1]&&!row.reserved[2],"exact playback slot and activity byte");
    }
    return sample;
}

void CompareTrackSample(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                        const char* group,const char* name){
    auto sample=CheckTrackRead(app,probe,owner);
    auto& header=sample.view;
    Require(header.boneCount==4&&header.morphCount==6&&(header.flags&MMS_POSE_HAS_BONE_CURSORS),
            "stock comparison needs all four bone cursors");
    std::printf("TRACK_STATE %s %s %u",group,name,header.flags);
    for(const auto& row:sample.rows)std::printf(" %u %u",row.cursor,unsigned(row.active));
    std::printf(" %u %u\n",header.display.cursor,unsigned(header.display.active));
    // This PMM fixture has two parent columns and no IK. Keep the key
    // payload in a separate record from the playback cursors.
    MmsDisplayKeySetV1 display{H<MmsDisplayKeySetV1>(),owner.object};
    display.modelSlot=owner.modelSlot;
    Require(!probe.displayKeys(&display,nullptr,0,nullptr,0,nullptr,0)&&
            display.modelSlot==header.modelSlot&&display.projectEpoch==header.projectEpoch&&
            display.sceneRevision==header.sceneRevision&&display.frame==header.frame&&
            !std::memcmp(&display.object,&header.object,sizeof(display.object))&&
            display.poolGeneration&&display.poolGeneration==header.displayPoolGeneration&&
            display.keyCount&&display.keyCount<=display.capacity&&display.keyCount<=UINT32_MAX/2&&
            !display.ikCount&&display.parentCount==2,"display key metadata matches the PMM track sample");
    const auto source=display;
    std::vector<MmsRegisteredDisplayKeyV1> rows(display.keyCount);
    std::vector<MmsDisplayParentV1> parents(2*display.keyCount);
    Require(!probe.displayKeys(&display,rows.data(),display.keyCount,nullptr,0,parents.data(),uint32_t(parents.size()))&&
            !std::memcmp(&display,&source,sizeof(display)),"display sample changed between query and copy");
    std::printf("DISPLAY_KEY_COUNT %s %s %u %u %u\n",group,name,display.keyCount,display.ikCount,display.parentCount);
    for(size_t i=0;i<rows.size();++i){
        const auto& key=rows[i];
        const auto* p=parents.data()+2*i;
        Require(key.flags==MMS_DISPLAY_KEY_HAS_PARENTS&&!key.reserved,"PMM display sample requires both parent pairs");
        std::printf("DISPLAY_KEY %s %s %u %u %u %u %u %u %u %d %d %d %d\n",group,name,key.slot,key.frame,
                    key.previous,key.next,unsigned(key.visible),unsigned(key.selected),unsigned(key.flags),
                    p[0].modelIndex,p[0].boneIndex,p[1].modelIndex,p[1].boneIndex);
    }
    if(std::strcmp(group,"steps")||std::strcmp(name,"open"))return;
    Require(!probe.trackStateChecks(&owner.object,owner.modelSlot),"public playback state contract in DLL");
    const auto saved=sample;
    constexpr unsigned calls=4096;
    const auto begin=std::chrono::steady_clock::now();
    for(unsigned i=0;i<calls;++i)
        if(probe.trackStates(&header,sample.rows.data(),uint32_t(sample.rows.size())))
            Require(false,"repeated playback state read");
    const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    Require(!std::memcmp(&saved.view,&header,sizeof(header))&&
            !std::memcmp(saved.rows.data(),sample.rows.data(),sample.rows.size()*sizeof(sample.rows.front())),
            "playback queries never advance the tracks");
    std::printf("Timeline DLL track states PASS: %u reads, %zu rows, %.1f ns/read\n",calls,sample.rows.size(),ns/calls);
}

#include "ui_display_key_checks.inc"

void CheckPlaybackResample(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner){
    // Last test in this isolated project, after the serialized comparison.
    const auto raw=app.ModelSlot(owner.modelSlot);
    const auto revision=app.SceneRevision();
    InitModelTrackCursors(raw,0.,app.PlaybackPhysicsMode());
    const auto start=CheckTrackRead(app,probe,owner);
    const auto first=start.view.boneCount;
    constexpr auto all=MMS_POSE_HAS_BONE_CURSORS|MMS_POSE_HAS_BONE_ACTIVE|
                       MMS_POSE_HAS_MORPH_CURSORS|MMS_POSE_HAS_MORPH_ACTIVE;
    Require(start.view.flags==all&&start.view.morphCount==6&&start.rows[first].cursor==0&&start.rows[first].active&&
            !start.view.display.cursor&&start.view.display.active==1,
            "zero is a valid active root");
    Require(AdvanceModelPlaybackTracks(raw,0.4,app.PlaybackPhysicsMode(),false,{})&&
            !AdvanceModelPlaybackTracks(raw,0.4,app.PlaybackPhysicsMode(),false,{}),
            "advance publishes the transition only once at a fixed sample");
    const auto mid=CheckTrackRead(app,probe,owner);
    Require(mid.rows[first].active&&mid.rows[first].cursor==7,"an active track parked on a registered key");
    Require(AdvanceModelPlaybackTracks(raw,1.,app.PlaybackPhysicsMode(),false,{})&&
            !AdvanceModelPlaybackTracks(raw,1.,app.PlaybackPhysicsMode(),false,{}),
            "real playback parks each tail once");
    const auto tail=CheckTrackRead(app,probe,owner);
    const auto& morph=tail.rows[first];
    Require(tail.view.sceneRevision==revision&&start.view.sceneRevision==revision&&
            tail.view.frame==start.view.frame&&start.rows[first].cursor==0&&
            start.rows[first].active&&morph.cursor==8&&!morph.active,
            "without revision change an inactive track retains the reached tail and the old sample stays frozen");
    InitModelTrackCursors(raw,0.,app.PlaybackPhysicsMode());
    Require(AdvanceModelPlaybackTracks(raw,1.,0,true,{})&&!AdvanceModelPlaybackTracks(raw,1.,0,true,{}),
            "visual-only sampling does not republish a restored active byte on every tick");
    const auto visual=CheckTrackRead(app,probe,owner);
    Require(visual.rows[first].cursor==8&&visual.rows[first].active==1&&
            AdvanceModelPlaybackTracks(raw,1.,app.PlaybackPhysicsMode(),false,{})&&
            CheckTrackRead(app,probe,owner).rows[first].active==0,
            "the solver publishes an activity-only change on the same slot");

    // The isolated host adds one display key after all file comparisons.
    // Bone and morph tracks have already ended before the one-second sample.
    RegisterDisplayKeyCurrent(raw,60);
    InitModelTrackCursors(raw,1.,app.PlaybackPhysicsMode());
    const auto between=CheckTrackRead(app,probe,owner);
    const auto slot=between.view.display.cursor;
    const auto* keys=mdl::DisplayKeys(raw);
    Require(slot&&slot<mdl::KeyPoolCapacity(keys)&&keys[slot].frame==60&&!keys[slot].next&&
            between.view.display.active==1&&!probe.trackStateChecks(&owner.object,owner.modelSlot),
            "header-only and full reads identify the next display key between samples");
    Require(!AdvanceModelPlaybackTracks(raw,2.,app.PlaybackPhysicsMode(),false,{})&&
            CheckTrackRead(app,probe,owner).view.display.active==1,
            "an exact display tail hit keeps the track active");
    Require(!AdvanceModelPlaybackTracks(raw,2.5,0,true,{})&&
            CheckTrackRead(app,probe,owner).view.display.active==1,
            "a visual sample beyond the display tail preserves activity");
    Require(AdvanceModelPlaybackTracks(raw,2.5,app.PlaybackPhysicsMode(),false,{})&&
            !AdvanceModelPlaybackTracks(raw,2.5,app.PlaybackPhysicsMode(),false,{}),
            "only the first solver sample beyond the display tail signals a change");
    const auto parked=CheckTrackRead(app,probe,owner);
    auto expected=between.view;
    expected.display.active=0;
    Require(!std::memcmp(&parked.view,&expected,sizeof(expected))&&
            !std::memcmp(parked.rows.data(),between.rows.data(),between.rows.size()*sizeof(between.rows.front()))&&
            !probe.trackStateChecks(&owner.object,owner.modelSlot),
            "only the display activity byte changed on the stationary editor frame");
    CheckDisplayKeyReads(app,probe,owner,parked.view);
    std::puts("Timeline DLL display playback PASS");
    std::puts("Timeline DLL playback resample PASS");
}
