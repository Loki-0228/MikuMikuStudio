// Read, inspect and submit local poses using the ordinary plugin's service table.
namespace {
MmsResult OpenLocalPose(){
    if(const auto r=Ready())return r;
    if(current->pose.readLocalBones)return MMS_OK;
    const auto& host=current->host;
    const auto query=[&](uint32_t minor,uint32_t bytes,MmsPoseApiV1& table){
        return host.queryService(host.context,S(MMS_POSE_SERVICE),1,minor,bytes,&table);
    };
    MmsPoseApiV1 api{H<MmsPoseApiV1>()};
    const auto original=api;
    if(const auto r=query(0,sizeof(api),api))
        return std::memcmp(&api,&original,sizeof(api))?MMS_E_FAILED:r;
    if(api.h.size!=sizeof(api)||api.h.major!=1||api.h.minor||!api.readLocalBones||!api.applyLocalBones||
       !api.readBoneKeys||!api.readLocalMorphs||!api.applyPoseBatch||!api.applyBoneKeys||!api.readMorphKeys||
       !api.applyMorphKeys||!api.readTrackStates||!api.readDisplayKeys||!api.applyDisplayKeys||!api.previewDisplayKeys)
        return MMS_E_VERSION;
    auto denied=original;
    if(query(1,sizeof(denied),denied)!=MMS_E_VERSION||std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,readBoneKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,readLocalMorphs),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,applyPoseBatch),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,applyBoneKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,readMorphKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,applyMorphKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,readTrackStates),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,readDisplayKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,applyDisplayKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied))||
       query(0,offsetof(MmsPoseApiV1,previewDisplayKeys),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&original,sizeof(denied)))return MMS_E_FAILED;
    current->pose=api;
    return MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiLocalBones(MmsLocalPoseViewV1* out,MmsLocalBonePoseV1* rows,
                                            uint32_t count,uint32_t first,MmsId* ids){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readLocalBones(api.context,out,rows,count,first,ids);
}

extern "C" MmsResult MMS_CALL UiBoneKeys(MmsBoneKeySetV1* out,MmsRegisteredBoneKeyV1* rows,uint32_t capacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readBoneKeys(api.context,out,rows,capacity);
}

extern "C" MmsResult MMS_CALL UiMorphKeys(MmsMorphKeySetV1* out,MmsRegisteredMorphKeyV1* rows,uint32_t capacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readMorphKeys(api.context,out,rows,capacity);
}

extern "C" MmsResult MMS_CALL UiLocalMorphs(MmsLocalMorphViewV1* out,float* rows,uint32_t capacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readLocalMorphs(api.context,out,rows,capacity);
}

extern "C" MmsResult MMS_CALL UiTrackStates(MmsPoseTrackViewV1* out,MmsPoseTrackStateV1* rows,uint32_t capacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readTrackStates(api.context,out,rows,capacity);
}

extern "C" MmsResult MMS_CALL UiDisplayKeys(MmsDisplayKeySetV1* out,MmsRegisteredDisplayKeyV1* rows,
                                            uint32_t capacity,uint8_t* ik,uint32_t ikCapacity,
                                            MmsDisplayParentV1* parents,uint32_t parentCapacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.readDisplayKeys(api.context,out,rows,capacity,ik,ikCapacity,parents,parentCapacity);
}

extern "C" MmsResult MMS_CALL UiPreviewDisplayKeys(const MmsDisplayKeyModelEditV1* input,MmsDisplayKeyPreviewV1* out,
                                                 uint8_t* ik,uint32_t ikCapacity,
                                                 MmsDisplayParentStateV1* parents,uint32_t parentCapacity){
    if(const auto r=OpenLocalPose())return r;
    const auto& api=current->pose;
    return api.previewDisplayKeys(api.context,input,out,ik,ikCapacity,parents,parentCapacity);
}

// Exercise the public contract separately from timed reads. No host records
// or private model addresses cross the DLL boundary.
extern "C" MmsResult MMS_CALL UiTrackStateChecks(const MmsObjectRef* object,uint32_t slot){
    if(const auto r=OpenLocalPose())return r;
    if(!object)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        const auto& api=current->pose;
        using View=MmsPoseTrackViewV1;
        using Row=MmsPoseTrackStateV1;
        View sample{H<View>(),*object};
        sample.modelSlot=slot;
        sample.display={UINT32_MAX,0xfe,{}};
        if(const auto r=api.readTrackStates(api.context,&sample,nullptr,0))return r;
        constexpr auto boneFlags=MMS_POSE_HAS_BONE_CURSORS|MMS_POSE_HAS_BONE_ACTIVE;
        constexpr auto morphFlags=MMS_POSE_HAS_MORPH_CURSORS|MMS_POSE_HAS_MORPH_ACTIVE;
        if(sample.h.size!=sizeof(View)||sample.h.major!=1||sample.h.minor||sample.reserved||sample.reserved2||
           sample.display.reserved[0]||sample.display.reserved[1]||sample.display.reserved[2]||
           std::memcmp(&sample.object,object,sizeof(*object))||sample.modelSlot==UINT32_MAX||
           (slot!=UINT32_MAX&&slot!=sample.modelSlot)||!sample.projectEpoch||
           (sample.flags&~(boneFlags|morphFlags))||(!sample.boneCount&&(sample.flags&boneFlags))||
           (!sample.morphCount&&(sample.flags&morphFlags))||
           bool(sample.boneCount)!=bool(sample.bonePoolGeneration)||
           bool(sample.morphCount)!=bool(sample.morphPoolGeneration))return MMS_E_FAILED;
        MmsBoneKeySetV1 bones{H<MmsBoneKeySetV1>(),*object};
        MmsMorphKeySetV1 morphs{H<MmsMorphKeySetV1>(),*object};
        MmsDisplayKeySetV1 displays{H<MmsDisplayKeySetV1>(),*object};
        bones.modelSlot=morphs.modelSlot=displays.modelSlot=sample.modelSlot;
        const auto sameSample=[&](const auto& keys){
            return sample.projectEpoch==keys.projectEpoch&&sample.sceneRevision==keys.sceneRevision&&
                   sample.frame==keys.frame&&sample.modelSlot==keys.modelSlot&&
                   !std::memcmp(&sample.object,&keys.object,sizeof(sample.object));
        };
        if(api.readBoneKeys(api.context,&bones,nullptr,0)||api.readMorphKeys(api.context,&morphs,nullptr,0)||
           api.readDisplayKeys(api.context,&displays,nullptr,0,nullptr,0,nullptr,0)||
           !sameSample(displays)||displays.poolGeneration!=sample.displayPoolGeneration||
           !sameSample(bones)||!sameSample(morphs)||bones.boneCount!=sample.boneCount||
           morphs.morphCount!=sample.morphCount||bones.poolGeneration!=sample.bonePoolGeneration||
           morphs.poolGeneration!=sample.morphPoolGeneration)return MMS_E_FAILED;

        if(sample.boneCount>=UINT32_MAX-sample.morphCount)return MMS_E_FAILED;
        const uint32_t count=sample.boneCount+sample.morphCount;
        const Row marker{UINT32_MAX,0xfe,{7,8,9}};
        std::vector<Row> rows(size_t(count)+1,marker);
        const auto original=rows;
        const auto reject=[&](View input,uint32_t capacity,MmsResult expected){
            const auto saved=input;
            return api.readTrackStates(api.context,&input,rows.data(),capacity)==expected&&
                   !std::memcmp(&input,&saved,sizeof(input))&&
                   !std::memcmp(rows.data(),original.data(),rows.size()*sizeof(Row));
        };
        View request{H<View>(),*object};
        request.modelSlot=sample.modelSlot;
        request.display={123,0x81,{}};
        request.displayPoolGeneration=UINT64_MAX;
        request.keyframeSlotCursor=-91;
        if((count>1&&!reject(request,count-1,MMS_E_MEMORY))||!reject(request,0,MMS_E_ARGUMENT))
            return MMS_E_FAILED;
        auto bad=request;
        bad.reserved=1;
        if(!reject(bad,count+1,MMS_E_ARGUMENT))return MMS_E_FAILED;
        bad=request;
        bad.reserved2=1;
        if(!reject(bad,count+1,MMS_E_ARGUMENT))return MMS_E_FAILED;
        bad=request;
        --bad.h.size;
        if(!reject(bad,count+1,MMS_E_ARGUMENT))return MMS_E_FAILED;
        bad=request;
        bad.object.id.lo^=1;
        if(!bad.object.id.lo&&!bad.object.id.hi)bad.object.id.hi=1;
        if(!reject(bad,count+1,MMS_E_STALE))return MMS_E_FAILED;
        bad=request;
        if(!++bad.object.generation)++bad.object.generation;
        if(!reject(bad,count+1,MMS_E_STALE))return MMS_E_FAILED;
        bad=request;
        if(api.readTrackStates(api.context,&bad,nullptr,1)!=MMS_E_ARGUMENT||
           api.readTrackStates(api.context,&bad,reinterpret_cast<Row*>(&bad),1)!=MMS_E_ARGUMENT||
           api.readTrackStates(api.context,&bad,&bad.display,1)!=MMS_E_ARGUMENT||
           std::memcmp(&bad,&request,sizeof(bad)))return MMS_E_FAILED;

        auto full=request;
        full.modelSlot=UINT32_MAX;
        if(api.readTrackStates(api.context,&full,rows.data(),count+1)||
           std::memcmp(&full,&sample,sizeof(full))||std::memcmp(&rows.back(),&marker,sizeof(Row)))return MMS_E_FAILED;
        for(uint32_t n=0;n<count;++n){
            const auto& row=rows[n];
            const auto cursor=n<sample.boneCount?MMS_POSE_HAS_BONE_CURSORS:MMS_POSE_HAS_MORPH_CURSORS;
            const auto active=n<sample.boneCount?MMS_POSE_HAS_BONE_ACTIVE:MMS_POSE_HAS_MORPH_ACTIVE;
            if(row.reserved[0]||row.reserved[1]||row.reserved[2]||
               (!(sample.flags&cursor)&&row.cursor)||(!(sample.flags&active)&&row.active))return MMS_E_FAILED;
        }
        // A second caller-owned buffer must reproduce every raw byte. Never
        // infer a cursor from the frame, active flag or registered key list.
        auto again=original;
        if(api.readTrackStates(api.context,&request,count?again.data():nullptr,count)||
           std::memcmp(&request,&sample,sizeof(request))||
           std::memcmp(rows.data(),again.data(),rows.size()*sizeof(Row)))return MMS_E_FAILED;
        return MMS_OK;
    });
}

template<class Batch,class Apply>
static MmsResult SubmitPoseBatch(const Batch* batch,DraftPlan plan,const Batch* Plugin::*pending,Apply apply){
    if(const auto r=OpenLocalPose())return r;
    auto& p=*current;
    if(p.poseBatch||p.boneKeyBatch||p.morphKeyBatch||p.displayKeyBatch||p.poseRequest)return MMS_E_BUSY;
    if(plan==DraftPlan::Off)return (p.pose.*apply)(p.pose.context,batch);
    if(plan!=DraftPlan::Submit||!batch)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        const auto request=*batch;
        p.*pending=&request;
        struct Reset { const Batch*& value; ~Reset(){value=nullptr;} } reset{p.*pending};
        return p.ui.invoke(p.ui.context,S(p.commandId),{},{});
    });
}

extern "C" MmsResult MMS_CALL UiPoseBatch(const MmsPoseBatchV1* batch,DraftPlan plan){
    return SubmitPoseBatch(batch,plan,&Plugin::poseBatch,&MmsPoseApiV1::applyPoseBatch);
}

extern "C" MmsResult MMS_CALL UiBoneKeyBatch(const MmsBoneKeyBatchV1* batch,DraftPlan plan){
    return SubmitPoseBatch(batch,plan,&Plugin::boneKeyBatch,&MmsPoseApiV1::applyBoneKeys);
}

extern "C" MmsResult MMS_CALL UiMorphKeyBatch(const MmsMorphKeyBatchV1* batch,DraftPlan plan){
    return SubmitPoseBatch(batch,plan,&Plugin::morphKeyBatch,&MmsPoseApiV1::applyMorphKeys);
}

extern "C" MmsResult MMS_CALL UiDisplayKeyBatch(const MmsDisplayKeyBatchV1* batch,DraftPlan plan){
    return SubmitPoseBatch(batch,plan,&Plugin::displayKeyBatch,&MmsPoseApiV1::applyDisplayKeys);
}

extern "C" MmsResult MMS_CALL UiLocalPoseApply(const MmsLocalPoseViewV1* source,const MmsLocalBoneEditV1* edits,
                                               uint32_t count,DraftPlan plan){
    if(const auto r=OpenLocalPose())return r;
    auto& p=*current;
    if(p.poseBatch||p.boneKeyBatch||p.morphKeyBatch||p.displayKeyBatch||p.poseRequest)return MMS_E_BUSY;
    if(plan==DraftPlan::Off)return p.pose.applyLocalBones(p.pose.context,source,edits,count);
    if(plan!=DraftPlan::Submit||!source||!edits||!count)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        PoseRequest request{*source};
        request.edits.assign(edits,edits+count);
        p.poseRequest=&request;
        struct Reset { Plugin& p; ~Reset(){p.poseRequest=nullptr;} } reset{p};
        return p.ui.invoke(p.ui.context,S(p.commandId),{},{});
    });
}

extern "C" MmsResult MMS_CALL UiLocalPoseWorker(){
    if(const auto r=OpenLocalPose())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->pose;
        MmsLocalPoseViewV1 view{H<MmsLocalPoseViewV1>()};
        const auto original=view;
        MmsBoneKeySetV1 keys{H<MmsBoneKeySetV1>(),{{1,2},3}};
        const auto originalKeys=keys;
        MmsLocalMorphViewV1 morphs{H<MmsLocalMorphViewV1>(),keys.object};
        const auto originalMorphs=morphs;
        MmsMorphKeySetV1 morphKeys{H<MmsMorphKeySetV1>(),keys.object};
        const auto originalMorphKeys=morphKeys;
        MmsRegisteredMorphKeyV1 row{1,2,3,4,5,0.625f,7};
        const auto originalRow=row;
        MmsPoseTrackViewV1 tracks{H<MmsPoseTrackViewV1>(),keys.object};
        const auto originalTracks=tracks;
        MmsPoseTrackStateV1 track{UINT32_MAX,0xfe,{1,2,3}};
        const auto originalTrack=track;
        MmsDisplayKeySetV1 displays{H<MmsDisplayKeySetV1>(),keys.object};
        const auto originalDisplays=displays;
        MmsRegisteredDisplayKeyV1 display{17,23,1,2,0x89,0x81,2,1};
        const auto originalDisplay=display;
        uint8_t ik=0x82;
        MmsDisplayParentV1 parent{-1,37};
        MmsPoseBatchV1 batch{H<MmsPoseBatchV1>()};
        MmsBoneKeyBatchV1 keyBatch{H<MmsBoneKeyBatchV1>()};
        MmsMorphKeyBatchV1 morphBatch{H<MmsMorphKeyBatchV1>()};
        MmsDisplayKeyBatchV1 displayBatch{H<MmsDisplayKeyBatchV1>()};
        MmsDisplayKeyModelEditV1 source{displays};
        MmsDisplayKeyPreviewV1 preview{H<MmsDisplayKeyPreviewV1>(),17,5,0x81};
        MmsDisplayParentStateV1 binding{parent,13,24};
        const auto originalPreview=preview;
        const auto originalBinding=binding;
        MmsResult writeDisplay=MMS_OK,previewDisplay=MMS_OK;
        MmsResult read=MMS_OK,write=MMS_OK,readKeys=MMS_OK,readMorphs=MMS_OK,writeBatch=MMS_OK;
        MmsResult writeKeys=MMS_OK,readMorphKeys=MMS_OK,writeMorphKeys=MMS_OK,readTracks=MMS_OK,readDisplay=MMS_OK;
        std::thread worker([&]{
            read=api.readLocalBones(api.context,&view,nullptr,0,0,nullptr);
            write=api.applyLocalBones(api.context,&view,nullptr,0);
            readKeys=api.readBoneKeys(api.context,&keys,nullptr,0);
            readMorphs=api.readLocalMorphs(api.context,&morphs,nullptr,0);
            readMorphKeys=api.readMorphKeys(api.context,&morphKeys,&row,1);
            readTracks=api.readTrackStates(api.context,&tracks,&track,1);
            readDisplay=api.readDisplayKeys(api.context,&displays,&display,1,&ik,1,&parent,1);
            previewDisplay=api.previewDisplayKeys(api.context,&source,&preview,&ik,1,&binding,1);
            writeBatch=api.applyPoseBatch(api.context,&batch);
            writeKeys=api.applyBoneKeys(api.context,&keyBatch);
            writeMorphKeys=api.applyMorphKeys(api.context,&morphBatch);
            writeDisplay=api.applyDisplayKeys(api.context,&displayBatch);
        });
        worker.join();
        return read==MMS_E_THREAD&&write==MMS_E_THREAD&&readKeys==MMS_E_THREAD&&
               readMorphs==MMS_E_THREAD&&writeBatch==MMS_E_THREAD&&writeKeys==MMS_E_THREAD&&
               readMorphKeys==MMS_E_THREAD&&writeMorphKeys==MMS_E_THREAD&&
               readTracks==MMS_E_THREAD&&!std::memcmp(&tracks,&originalTracks,sizeof(tracks))&&
               readDisplay==MMS_E_THREAD&&writeDisplay==MMS_E_THREAD&&!std::memcmp(&displays,&originalDisplays,sizeof(displays))&&
               previewDisplay==MMS_E_THREAD&&!std::memcmp(&preview,&originalPreview,sizeof(preview))&&
               !std::memcmp(&binding,&originalBinding,sizeof(binding))&&
               !std::memcmp(&display,&originalDisplay,sizeof(display))&&ik==0x82&&parent.modelIndex==-1&&parent.boneIndex==37&&
               !std::memcmp(&track,&originalTrack,sizeof(track))&&
               !std::memcmp(&morphKeys,&originalMorphKeys,sizeof(morphKeys))&&
               !std::memcmp(&row,&originalRow,sizeof(row))&&
               !std::memcmp(&morphs,&originalMorphs,sizeof(morphs))&&
               !std::memcmp(&view,&original,sizeof(view))&&!std::memcmp(&keys,&originalKeys,sizeof(keys))
               ?MMS_OK:MMS_E_FAILED;
    });
}
