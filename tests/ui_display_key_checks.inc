// The fixture supplies the reference values. Every read goes through the
// ordinary plugin's negotiated service, including negative checks.
struct DisplayReply {
    MmsDisplayKeySetV1 view;
    MmsRegisteredDisplayKeyV1 rows[4];
    uint8_t ik[7];
    MmsDisplayParentV1 parents[10];

    explicit DisplayReply(MmsObjectRef object) {
        std::memset(this,0x5a,sizeof(*this));
        view={H<MmsDisplayKeySetV1>(),object};
        view.modelSlot=UINT32_MAX;
    }
    void Reject(const Probe& probe,MmsResult expected,MmsRegisteredDisplayKeyV1* r,uint32_t nr,
                uint8_t* b,uint32_t nb,MmsDisplayParentV1* p,uint32_t np){
        unsigned char saved[sizeof(*this)];
        std::memcpy(saved,this,sizeof(*this));
        Require(probe.displayKeys(&view,r,nr,b,nb,p,np)==expected&&!std::memcmp(saved,this,sizeof(*this)),
                "display rejection preserves header, keys, IK and parent data");
    }
    void Reject(const Probe& probe,MmsResult expected){
        Reject(probe,expected,rows,3,ik,6,parents,9);
    }
};

void CheckDisplayKeyAccess(const Probe& probe,CurveAccess access){
    DisplayReply reply({{1,2},3});
    const auto rc=access==CurveAccess::Settings?MMS_E_UNSUPPORTED:MMS_E_STALE;
    reply.Reject(probe,rc);
    reply.Reject(probe,rc,nullptr,0,nullptr,0,nullptr,0);
    const MmsDisplayKeyDeltaV1 delta{};
    const MmsDisplayKeyModelEditV1 model{reply.view,1,0,&delta};
    const MmsDisplayKeyBatchV1 batch{H<MmsDisplayKeyBatchV1>(),0,1,0,&model};
    const auto calls=probe.State().invokes;
    Require(probe.displayKeyBatch(&batch,DraftPlan::Submit)==MMS_E_UNSUPPORTED&&
            probe.State().invokes==calls+unsigned(access!=CurveAccess::Settings),
            "display edits require both pose.keys.edit and ui.command");
    std::puts("Timeline DLL display key permission PASS");
}

void CheckDisplayKeyReads(MMDApp& app,const Probe& probe,const MmsModelSelectionV1& owner,
                          const MmsPoseTrackViewV1& parked){
    auto& model=*mdl::Mdl(app.ModelSlot(owner.modelSlot));
    const auto query=[&](const MmsPoseTrackViewV1& tracks){
        MmsDisplayKeySetV1 view{H<MmsDisplayKeySetV1>(),owner.object};
        view.modelSlot=UINT32_MAX;
        Require(!probe.displayKeys(&view,nullptr,0,nullptr,0,nullptr,0)&&
                view.h.size==sizeof(view)&&view.h.major==1&&!view.h.minor&&!view.reserved&&
                !std::memcmp(&view.object,&owner.object,sizeof(owner.object))&&view.modelSlot==owner.modelSlot&&
                view.sceneRevision==tracks.sceneRevision&&view.projectEpoch==tracks.projectEpoch&&view.frame==tracks.frame&&
                view.poolGeneration==tracks.displayPoolGeneration&&view.capacity==mdl::KeyPoolCapacity(model.displayKeys)&&
                view.ikCount==model.ikChainCount&&view.parentCount==model.boneOrderCount,
                "model, epoch, frame and pool agree across display and playback samples");
        return view;
    };
    const auto actual=query(parked);
    Require(actual.keyCount==2&&actual.slotCount==parked.display.cursor+1&&actual.poolGeneration,
            "newly registered display tail appears after the root");
    MmsRegisteredDisplayKeyV1 registered[2]{};
    std::vector<uint8_t> flags(2*size_t(actual.ikCount));
    std::vector<MmsDisplayParentV1> links(2*size_t(actual.parentCount));
    auto full=actual;
    Require(!probe.displayKeys(&full,registered,2,flags.empty()?nullptr:flags.data(),uint32_t(flags.size()),
                               links.empty()?nullptr:links.data(),uint32_t(links.size()))&&
            !std::memcmp(&full,&actual,sizeof(full))&&!registered[0].slot&&!registered[0].frame&&
            registered[0].next==parked.display.cursor&&registered[1].slot==parked.display.cursor&&
            !registered[1].previous&&!registered[1].next&&registered[1].frame==60&&
            registered[1].selected==model.displayKeys[parked.display.cursor].allocated,
            "display chain contains the registered tail, even when the playback cursor is inactive");

    // After all project comparisons, temporarily install a sparse pool with
    // unequal column widths. Payloads belong to this scope, never to the app.
    mdl::IkChain chains[2]{};
    mdl::BoneOrderEntry order[3]{};
    uint8_t first[]{0x81,0}, second[]{2,0xff};
    mdl::BoneReference root[]{{-1,7},{0,2},{-1,-1}}, tail[]{{0,1},{-1,0},{2,3}};
    struct Restore {
        mdl::ModelRecord& model;
        mdl::DisplayKey* original=model.displayKeys;
        mdl::IkChain* chains=model.ikChains;
        void* order=model.boneOrderTable;
        uint32_t ikCount=model.ikChainCount, parentCount=model.boneOrderCount;
        int32_t cursor=model.searchCursor;
        mdl::DisplayKey* pool=mdl::KeyPoolCreate<mdl::DisplayKey>(8);
        ~Restore(){
            model.displayKeys=original;
            model.ikChains=chains;model.ikChainCount=ikCount;
            model.boneOrderTable=order;model.boneOrderCount=parentCount;
            model.searchCursor=cursor;
            mdl::KeyPoolDestroy(pool);
        }
    } restore{model};
    model.ikChainCount=2;model.ikChains=chains;
    model.boneOrderCount=3;model.boneOrderTable=order;
    model.displayKeys=nullptr;
    model.searchCursor=600001;
    const auto emptyTracks=CheckTrackRead(app,probe,owner);
    const auto empty=query(emptyTracks.view);
    Require(!empty.capacity&&!empty.poolGeneration&&!empty.keyCount&&!empty.slotCount&&
            emptyTracks.view.keyframeSlotCursor==600001,"shared registration hint survives an absent display pool");

    auto* pool=model.displayKeys=restore.pool;
    pool[0].previous=2;pool[0].next=6;pool[0].visible=0x81;pool[0].ikStates=first;pool[0].selectorStates=root;
    pool[6].frame=17;pool[6].next=2;pool[6].allocated=0xfe;pool[6].ikStates=second;
    pool[2].frame=31;pool[2].previous=6;pool[2].visible=1;pool[2].selectorStates=tail;
    model.searchCursor=-7;
    const auto tracks=CheckTrackRead(app,probe,owner);
    const auto info=query(tracks.view);
    Require(info.keyCount==3&&info.slotCount==7&&info.capacity==8&&info.poolGeneration&&
            info.poolGeneration!=actual.poolGeneration&&tracks.view.keyframeSlotCursor==-7&&
            tracks.view.sceneRevision==parked.sceneRevision&&tracks.view.frame==parked.frame,
            "sparse pool extent, new generation and signed allocation hint are independent");
    DisplayReply out(owner.object);
    auto& header=out.view;
    auto& rows=out.rows;auto& ik=out.ik;auto& parents=out.parents;
    header.modelSlot=owner.modelSlot;
    const auto request=header;
    auto& rootRow=rows[0];auto& middle=rows[1];auto& end=rows[2];
    const auto sentinel=rows[3];
    Require(!probe.displayKeys(&header,rows,4,ik,7,parents,10)&&!std::memcmp(&header,&info,sizeof(info))&&
            !rootRow.slot&&!rootRow.frame&&rootRow.previous==2&&rootRow.next==6&&rootRow.visible==0x81&&
            rootRow.flags==(MMS_DISPLAY_KEY_HAS_IK|MMS_DISPLAY_KEY_HAS_PARENTS)&&!rootRow.reserved&&
            middle.slot==6&&middle.frame==17&&!middle.previous&&middle.next==2&&middle.selected==0xfe&&
            middle.flags==MMS_DISPLAY_KEY_HAS_IK&&!middle.reserved&&end.slot==2&&end.frame==31&&
            end.previous==6&&!end.next&&end.flags==MMS_DISPLAY_KEY_HAS_PARENTS&&!end.reserved&&
            !std::memcmp(&rows[3],&sentinel,sizeof(sentinel))&&ik[6]==0x5a&&
            parents[9].modelIndex==0x5a5a5a5a&&parents[9].boneIndex==0x5a5a5a5a,
            "sparse display keys are returned in chain order with untouched buffer tails");
    Require(!std::memcmp(ik,first,2)&&!std::memcmp(ik+2,second,2)&&!ik[4]&&!ik[5],
            "IK rows retain raw bytes and zero-fill missing states");
    for(unsigned i=0;i<3;++i)
        Require(parents[i].modelIndex==root[i].modelIndex&&parents[i].boneIndex==root[i].boneIndex&&
                !parents[3+i].modelIndex&&!parents[3+i].boneIndex&&
                parents[6+i].modelIndex==tail[i].modelIndex&&parents[6+i].boneIndex==tail[i].boneIndex,
                "parent pairs retain signed indices and zero-fill missing states");

    const auto saved=out;
    constexpr unsigned reads=4096;
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<reads;++i)
        if(probe.displayKeys(&header,rows,3,ik,6,parents,9)) Require(false,"repeated display read");
    const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
    Require(!std::memcmp(&header,&saved.view,sizeof(header))&&!std::memcmp(rows,saved.rows,sizeof(saved.rows))&&
            !std::memcmp(ik,saved.ik,sizeof(saved.ik))&&!std::memcmp(parents,saved.parents,sizeof(saved.parents)),
            "reusing display buffers preserves data and untouched tails");
    std::printf("Timeline DLL display sample PASS: %u reads, 3 keys, 6 IK bytes, 9 pairs, %.1f ns/read\n",
                reads,elapsed/reads);

    // Distinct sentinels also detect a partial copy of the valid prefix.
    header=request;
    std::memset(rows,0xaa,sizeof(rows));
    std::memset(ik,0xbb,sizeof(ik));
    std::memset(parents,0xcc,sizeof(parents));
    header.reserved=1;out.Reject(probe,MMS_E_ARGUMENT);header=request;
    --header.h.size;out.Reject(probe,MMS_E_ARGUMENT);header=request;
    if(!++header.object.generation)++header.object.generation;
    out.Reject(probe,MMS_E_STALE);header=request;
    header.modelSlot=(owner.modelSlot+1)%255;
    out.Reject(probe,MMS_E_STALE);header=request;
    out.Reject(probe,MMS_E_MEMORY,rows,2,ik,6,parents,9);
    out.Reject(probe,MMS_E_MEMORY,rows,3,ik,5,parents,9);
    out.Reject(probe,MMS_E_MEMORY,rows,3,ik,6,parents,8);
    out.Reject(probe,MMS_E_MEMORY,rows,3,nullptr,0,parents,9);
    out.Reject(probe,MMS_E_MEMORY,rows,3,ik,6,nullptr,0);
    out.Reject(probe,MMS_E_ARGUMENT,nullptr,0,ik,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,0,ik,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,nullptr,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,ik,6,parents,0);
    out.Reject(probe,MMS_E_ARGUMENT,reinterpret_cast<MmsRegisteredDisplayKeyV1*>(&header),3,ik,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,reinterpret_cast<uint8_t*>(&header)+1,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,ik,6,reinterpret_cast<MmsDisplayParentV1*>(&header),9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,reinterpret_cast<uint8_t*>(rows)+1,6,parents,9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,ik,6,reinterpret_cast<MmsDisplayParentV1*>(rows),9);
    out.Reject(probe,MMS_E_ARGUMENT,rows,3,reinterpret_cast<uint8_t*>(parents)+1,6,parents,9);

    pool[2].next=6;out.Reject(probe,MMS_E_CONFLICT);pool[2].next=0;
    pool[2].previous=1;out.Reject(probe,MMS_E_CONFLICT);pool[2].previous=6;
    pool[2].frame=17;out.Reject(probe,MMS_E_CONFLICT);pool[2].frame=31;
    pool[6].next=8;out.Reject(probe,MMS_E_CONFLICT);pool[6].next=2;
    pool[0].previous=8;out.Reject(probe,MMS_E_CONFLICT);pool[0].previous=2;
    pool[0].frame=1;out.Reject(probe,MMS_E_CONFLICT);pool[0].frame=0;
    const auto oldIk=pool[0].ikStates;
    for(auto* record : {static_cast<void*>(pool),static_cast<void*>(&model),static_cast<void*>(model.boneTable),
                        static_cast<void*>(model.morphs),static_cast<void*>(model.ikChains),model.boneOrderTable}){
        pool[0].ikStates=static_cast<uint8_t*>(record);
        out.Reject(probe,MMS_E_CONFLICT);
    }
    pool[0].ikStates=oldIk;
    const auto oldParents=pool[0].selectorStates;
    pool[0].selectorStates=reinterpret_cast<mdl::BoneReference*>(model.ikChains);
    out.Reject(probe,MMS_E_CONFLICT);
    pool[0].selectorStates=oldParents;
    mdl::DisplayKey borrowed{};
    model.displayKeys=&borrowed;
    out.Reject(probe,MMS_E_NOT_READY);
    model.displayKeys=pool;
    model.ikChainCount=model.boneOrderCount=0;
    Require(!probe.displayKeys(&header,rows,3,nullptr,0,nullptr,0)&&!header.ikCount&&!header.parentCount&&
            !rows[0].flags&&!rows[1].flags&&!rows[2].flags,
            "zero-width display data never sets presence flags");
    std::puts("Timeline DLL registered display keys PASS");
}
