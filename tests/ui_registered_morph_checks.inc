// Host-side checks use the ordinary probe service. Only the test oracle reads
// a native record, never the DLL or the selection and edit requests.
struct RegisteredMorphSample {
    MmsMorphKeySetV1 header{};
    std::vector<MmsRegisteredMorphKeyV1> rows;
};

void CheckMorphReadFailure(const Probe& probe,MmsMorphKeySetV1 input,uint32_t capacity,MmsResult expected){
    input.keyCount=0xfeed;
    const auto original=input;
    std::vector<MmsRegisteredMorphKeyV1> rows(size_t(capacity)+1);
    std::memset(rows.data(),0xa5,rows.size()*sizeof(rows.front()));
    const auto saved=rows;
    Require(probe.morphKeys(&input,rows.data(),capacity)==expected&&
            !std::memcmp(&input,&original,sizeof(input))&&
            !std::memcmp(rows.data(),saved.data(),rows.size()*sizeof(rows.front())),
            "failed morph key reads leave both the header and all rows untouched");
}

RegisteredMorphSample ReadRegisteredMorphs(const Probe& probe,const MmsObjectRef& object){
    RegisteredMorphSample sample;
    auto& header=sample.header;
    header.h=H<MmsMorphKeySetV1>();
    header.object=object;
    header.modelSlot=UINT32_MAX;
    Require(!probe.morphKeys(&header,nullptr,0)&&!std::memcmp(&header.object,&object,sizeof(object))&&
            header.poolGeneration&&header.morphCount&&header.morphCount<=header.keyCount&&
            header.keyCount<=header.slotCount&&header.slotCount<=header.capacity,
            "resolve all registered morph chains for the requested model instance");
    const auto metadata=header;
    auto& rows=sample.rows;
    rows.resize(size_t(header.keyCount)+1);
    std::memset(rows.data(),0xa5,rows.size()*sizeof(rows.front()));
    const auto tail=rows.back();
    Require(!probe.morphKeys(&header,rows.data(),uint32_t(rows.size()))&&
            !std::memcmp(&metadata,&header,sizeof(header))&&!std::memcmp(&rows.back(),&tail,sizeof(tail)),
            "registered morph data and sizing agree without overwriting spare storage");
    rows.pop_back();
    return sample;
}

void CheckTwoModelMorphReads(const Probe& probe,const MmsBoneKeySetV1 (&models)[2]){
    const auto a=ReadRegisteredMorphs(probe,models[0].object);
    const auto b=ReadRegisteredMorphs(probe,models[1].object);
    Require(a.header.modelSlot==0&&b.header.modelSlot==1&&a.header.poolGeneration!=b.header.poolGeneration&&
            a.header.morphCount==b.header.morphCount&&a.header.projectEpoch==b.header.projectEpoch&&
            a.header.sceneRevision==b.header.sceneRevision&&a.header.frame==b.header.frame,
            "active and inactive copies of the same model have independent expression keys");
    auto stale=b.header;
    stale.modelSlot=a.header.modelSlot;
    CheckMorphReadFailure(probe,stale,b.header.keyCount,MMS_E_STALE);
    std::puts("Timeline DLL two-model morph keys PASS");
}

// This PMM's first track is also observed by the 9.32 timeline reader.
// Each observation includes all six roots, including those without a row.
void CheckMorphFixture(const Probe& probe,const MmsLocalMorphViewV1& pose,const mdl::ModelRecord& model,
                       const char* group,const char* name){
    auto sample=ReadRegisteredMorphs(probe,pose.object);
    const auto& header=sample.header;
    const auto& rows=sample.rows;
    Require(header.modelSlot==pose.modelSlot&&header.projectEpoch==pose.projectEpoch&&
            header.sceneRevision==pose.sceneRevision&&header.frame==pose.frame&&
            header.poolGeneration==pose.poolGeneration&&header.capacity==mdl::MorphKeyCapacity(model)&&
            header.morphCount==6&&header.morphCount==pose.morphCount&&header.keyCount==9&&header.slotCount==9,
            "local and registered expression data resolve to the same project, pool and frame");
    constexpr uint32_t slots[]{0,6,7,8,1,2,3,4,5};
    constexpr uint32_t frames[]{0,7,12,17};
    constexpr float weights[]{0.f,.125f,.625f,.75f};
    std::printf("MORPH_KEY_COUNT %s %s %u\n",group,name,header.keyCount);
    for(uint32_t i=0;i<header.keyCount;++i){
        const auto& row=rows[i];
        const auto& key=model.morphKeys[slots[i]];
        Require(row.morphIndex==(i<4?0u:i-3)&&row.slot==slots[i]&&row.frame==(i<4?frames[i]:0u)&&
                row.previous==(i>0&&i<4?slots[i-1]:0u)&&row.next==(i<3?slots[i+1]:0u)&&
                row.weight==(i<4?weights[i]:0.f)&&row.selected==key.allocated&&
                row.frame==key.frame&&row.previous==key.previous&&row.next==key.next&&
                !std::memcmp(&row.weight,&key.value,sizeof(row.weight))&&
                !row.reserved[0]&&!row.reserved[1]&&!row.reserved[2],
                "morph source order, links, raw weights, selection bytes and padding agree with the fixture");
        std::printf("MORPH_KEY %s %s %u %u %u %u %u %.9g %u\n",group,name,row.morphIndex,row.slot,row.frame,
                    row.previous,row.next,double(row.weight),unsigned(row.selected));
    }
    if(std::strcmp(group,"steps")||std::strcmp(name,"open"))return;
    CheckMorphReadFailure(probe,header,header.keyCount-1,MMS_E_MEMORY);
    CheckMorphReadFailure(probe,header,0,MMS_E_ARGUMENT);
    auto bad=header;
    --bad.h.size;
    CheckMorphReadFailure(probe,bad,header.keyCount,MMS_E_ARGUMENT);
    bad=header;
    ++bad.object.generation;
    CheckMorphReadFailure(probe,bad,header.keyCount,MMS_E_STALE);
    bad=header;
    Require(probe.morphKeys(&bad,nullptr,1)==MMS_E_ARGUMENT&&
            probe.morphKeys(&bad,reinterpret_cast<MmsRegisteredMorphKeyV1*>(&bad),1)==MMS_E_ARGUMENT&&
            !std::memcmp(&bad,&header,sizeof(bad)),"reject missing and overlapping morph storage");
    sample.rows[2].weight=2.5f;
    sample.rows[2].selected^=1;
    const auto next=ReadRegisteredMorphs(probe,pose.object);
    Require(next.rows[2].weight==.625f&&next.rows[2].selected==model.morphKeys[7].allocated&&
            sample.rows[2].selected!=next.rows[2].selected&&sample.rows[2].weight==2.5f,
            "each read returns independent expression key storage");
    constexpr unsigned calls=4096;
    const auto begin=std::chrono::steady_clock::now();
    for(unsigned i=0;i<calls;++i)
        if(probe.morphKeys(&bad,sample.rows.data(),header.keyCount))
            Require(false,"repeat registered morph reads with an exact size");
    const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    Require(!std::memcmp(&bad,&header,sizeof(bad))&&
            !std::memcmp(sample.rows.data(),next.rows.data(),next.rows.size()*sizeof(next.rows.front())),
            "repeated exact reads preserve complete morph rows");
    std::printf("Timeline DLL registered morph keys PASS: %u reads, %u keys, %.1f ns/read\n",calls,header.keyCount,ns/calls);
}
