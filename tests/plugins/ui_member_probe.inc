// A replacement list uses only the negotiated SDK, including in its callback.
namespace {
constexpr uint64_t memberMask=1ull<<MMS_EVENT_MODEL_SELECTION_CHANGED;

MmsResult InvokeMembers(Plugin& p){
    const auto& api=p.selection;
    auto& request=p.memberRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto submit=[&]{
        return api.applyModelMembers(api.context,&request.source,request.operation,
            request.members.empty()?nullptr:request.members.data(),uint32_t(request.members.size()));
    };
    if(const auto r=submit())return r;
    MmsModelSelectionV1 live{H<MmsModelSelectionV1>()};
    if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY||
       api.readModelMembers(api.context,&live,nullptr,0)||std::memcmp(&request.source,&live,sizeof(live)))
        return MMS_E_FAILED;
    // Neither the header nor the caller's storage survives command exit.
    request.source.selectionRevision=0;
    for(auto& item:request.members)item.kind=UINT32_MAX;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}

void MMS_CALL OnMembers(void* context,const MmsEventV1* event){
    auto& p=*static_cast<Plugin*>(context);
    auto& w=p.memberEvents;
    if(Guard([&]() -> MmsResult {
        if(Ready()||current!=&p||!w.token||p.memberRequest.invoking||p.choice.invoking||!event||
           event->h.size!=sizeof(*event)||event->h.major!=1||event->h.minor||event->kind!=MMS_EVENT_MODEL_SELECTION_CHANGED||
           event->payloadVersion!=1||!event->payload.data||event->payload.bytes!=sizeof(w.last)||
           event->sequence<=w.sequence)return MMS_E_FAILED;
        std::memcpy(&w.last,event->payload.data,sizeof(w.last));
        if(std::memcmp(&w.last.object,&event->object,sizeof(w.last.object)))return MMS_E_FAILED;
        MmsModelSelectionV1 read{H<MmsModelSelectionV1>()};
        w.members.resize(w.last.memberCount);
        const auto& api=p.selection;
        if(api.readModelMembers(api.context,&read,w.members.empty()?nullptr:w.members.data(),w.last.memberCount)||
           std::memcmp(&read,&w.last,sizeof(read)))return MMS_E_FAILED;
        if(read.modelSlot!=UINT32_MAX){
            MmsModelMarksV1 marks{H<MmsModelMarksV1>(),read.object};
            marks.modelSlot=read.modelSlot;
            if(api.readModelMarks(api.context,&marks,nullptr,0)||marks.projectEpoch!=read.projectEpoch||
               marks.sceneRevision!=read.sceneRevision)return MMS_E_FAILED;
        }
        w.sequence=event->sequence;
        ++w.delivered;
        return MMS_OK;
    }))w.invalid=true;
}
}

extern "C" MmsResult MMS_CALL UiBoneEdits(MmsBoneEditsV1* out,uint8_t* flags,uint32_t capacity){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readBoneEdits(api.context,out,flags,capacity);
}

extern "C" MmsResult MMS_CALL UiModelMarks(MmsModelMarksV1* out,uint8_t* marks,uint32_t capacity){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readModelMarks(api.context,out,marks,capacity);
}

extern "C" MmsResult MMS_CALL UiModelMembers(MmsModelSelectionV1* out,MmsModelMemberV1* targets,uint32_t capacity){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readModelMembers(api.context,out,targets,capacity);
}

extern "C" MmsResult MMS_CALL UiMembersChoose(const MmsModelSelectionV1* view,uint32_t operation,
                                              const MmsModelMemberV1* members,uint32_t count,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!view||(!members&&count))return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.selection.applyModelMembers(p.selection.context,view,operation,members,count);
    if(p.memberRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        MemberRequest request{*view,operation};
        request.plan=plan;
        if(plan==DraftPlan::Select){
            // Select every morph occurrence, including hidden references
            // from custom groups. Group names and pixel coordinates are irrelevant.
            if(const auto r=OpenSceneTimeline())return r;
            const auto& tracks=p.sceneTimeline;
            MmsModelTracksV1 sample{H<MmsModelTracksV1>()};
            if(const auto r=tracks.readModelTracks(tracks.context,&sample,nullptr,0,nullptr,0))return r;
            std::vector<MmsModelTrackV1> rows(sample.count);
            if(const auto r=tracks.readModelTracks(tracks.context,&sample,rows.data(),sample.count,nullptr,0))return r;
            if(sample.rowsRevision!=view->rowsRevision||std::memcmp(&sample.object,&view->object,sizeof(sample.object)))
                return MMS_E_STALE;
            for(uint32_t i=sample.groupCount;i<sample.count;++i)
                if(rows[i].kind==MMS_TIMELINE_MORPH)request.members.push_back({rows[i].kind,rows[i].index,i});
        }else if(count)request.members.assign(members,members+count);
        p.memberRequest=std::move(request);
        const auto result=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.memberRequest={};
        return result;
    });
}

extern "C" MmsResult MMS_CALL UiMembersListen(uint32_t enable){
    if(const auto r=Ready())return r;
    auto& w=current->memberEvents;
    const auto& api=current->observations.api;
    if(bool(enable)==bool(w.token)||w.invalid)return MMS_E_FAILED;
    if(enable){
        MmsEventCapabilitiesV1 caps{H<MmsEventCapabilitiesV1>()};
        if(const auto r=api.getCapabilities(api.context,&caps))return r;
        const MmsEventSubscriptionDescV1 desc{H<MmsEventSubscriptionDescV1>(),memberMask,0,0,current,OnMembers};
        w={};
        const auto rc=api.subscribe(api.context,&desc,&w.token);
        if(!(caps.supportedMask&memberMask))
            return rc==MMS_E_UNSUPPORTED&&!w.token?MMS_E_UNSUPPORTED:MMS_E_FAILED;
        return !rc&&w.token&&!w.delivered&&!w.invalid?MMS_OK:MMS_E_FAILED;
    }
    const auto retired=w.token;
    if(const auto r=api.unsubscribe(api.context,retired))return r;
    w.token=0;
    MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
    return api.query(api.context,retired,&state)==MMS_E_NOT_FOUND?MMS_OK:MMS_E_FAILED;
}

extern "C" MmsResult MMS_CALL UiMembersCheck(uint32_t count,const MmsModelSelectionV1* view,const MmsModelMemberV1* members){
    if(const auto r=Ready())return r;
    const auto& w=current->memberEvents;
    const auto& api=current->observations.api;
    if(w.invalid)return MMS_E_FAILED;
    if(w.token){
        MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
        if(api.query(api.context,w.token,&state)||!state.active||state.eventMask!=memberMask||
           state.deliveredCount!=w.delivered||state.lastSequence!=w.sequence||state.droppedCount)return MMS_E_FAILED;
    }
    if(w.delivered<count)return MMS_E_BUSY;
    if(w.delivered!=count)return MMS_E_CONFLICT;
    if(!view)return MMS_OK;
    if(std::memcmp(&w.last,view,sizeof(w.last))||view->memberCount!=w.members.size()||
       (view->memberCount&&!members))return MMS_E_STALE;
    for(const auto& seen:w.members)
        if(std::count_if(members,members+view->memberCount,[&](const auto& item){
            return !std::memcmp(&item,&seen,sizeof(item));})!=1)return MMS_E_STALE;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiMembersWorker(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->selection;
        MmsModelSelectionV1 view{H<MmsModelSelectionV1>()};
        const auto before=view;
        MmsModelMarksV1 marks{H<MmsModelMarksV1>()};
        const auto original=marks;
        MmsBoneEditsV1 edits{H<MmsBoneEditsV1>()};
        const auto editBefore=edits;
        MmsResult editRead=MMS_OK;
        MmsResult read=MMS_OK,write=MMS_OK,observed=MMS_OK;
        std::thread worker([&]{
            editRead=api.readBoneEdits(api.context,&edits,nullptr,0);
            observed=api.readModelMarks(api.context,&marks,nullptr,0);
            read=api.readModelMembers(api.context,&view,nullptr,0);
            write=api.applyModelMembers(api.context,&view,MMS_SELECTION_CLEAR,nullptr,0);
        });
        worker.join();
        return editRead==MMS_E_THREAD&&!std::memcmp(&edits,&editBefore,sizeof(edits))&&
               read==MMS_E_THREAD&&write==MMS_E_THREAD&&!std::memcmp(&view,&before,sizeof(view))&&
               observed==MMS_E_THREAD&&!std::memcmp(&marks,&original,sizeof(marks))?MMS_OK:MMS_E_FAILED;
    });
}
