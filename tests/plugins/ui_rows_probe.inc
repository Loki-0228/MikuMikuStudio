// All identities, marks and notifications are obtained through public services.
namespace {
constexpr uint64_t rowMask=1ull<<MMS_EVENT_ROW_SELECTION_CHANGED;

MmsResult InvokeRows(Plugin& p){
    auto& request=p.rowRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.selection;
    const auto submit=[&]{
        return api.applyRows(api.context,&request.source,request.operation,
            request.rows.empty()?nullptr:request.rows.data(),uint32_t(request.rows.size()));
    };
    if(const auto r=submit())return r;
    MmsRowSelectionV1 live{H<MmsRowSelectionV1>()};
    if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY||
       api.readRows(api.context,&live,nullptr,0)||std::memcmp(&live,&request.source,sizeof(live)))
        return MMS_E_FAILED;
    // The host owns the staged command. Poison both borrowed inputs before returning.
    request.source.selectionRevision=0;
    for(auto& row:request.rows)row.kind=UINT32_MAX;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}

void MMS_CALL OnRows(void* context,const MmsEventV1* event){
    auto& p=*static_cast<Plugin*>(context);
    auto& w=p.rowEvents;
    if(Guard([&]() -> MmsResult {
        const MmsObjectRef empty{};
        if(Ready()||current!=&p||!w.token||p.rowRequest.invoking||p.memberRequest.invoking||p.choice.invoking||
           !event||event->h.size!=sizeof(*event)||event->h.major!=1||event->h.minor||
           event->kind!=MMS_EVENT_ROW_SELECTION_CHANGED||std::memcmp(&event->object,&empty,sizeof(empty))||
           event->payloadVersion!=1||!event->payload.data||event->payload.bytes!=sizeof(w.last)||
           event->sequence<=w.sequence)return MMS_E_FAILED;
        std::memcpy(&w.last,event->payload.data,sizeof(w.last));
        if(w.last.selectedCount>w.last.accessoryCount)return MMS_E_FAILED;
        w.selected.resize(w.last.selectedCount);
        MmsRowSelectionV1 live{H<MmsRowSelectionV1>()};
        const auto& api=p.selection;
        if(api.readRows(api.context,&live,w.selected.empty()?nullptr:w.selected.data(),w.last.selectedCount)||
           std::memcmp(&live,&w.last,sizeof(live)))return MMS_E_FAILED;
        w.sequence=event->sequence;
        ++w.delivered;
        return MMS_OK;
    }))w.invalid=true;
}
}

extern "C" MmsResult MMS_CALL UiRowsRead(MmsRowSelectionV1* out,MmsObjectRef* selected,uint32_t capacity){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readRows(api.context,out,selected,capacity);
}

extern "C" MmsResult MMS_CALL UiRowsChoose(const MmsRowSelectionV1* view,uint32_t operation,
                                           const MmsTimelineRowV1* rows,uint32_t count,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!view||(!rows&&count))return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.selection.applyRows(p.selection.context,view,operation,rows,count);
    if(p.rowRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        RowRequest request{*view,operation};
        request.plan=plan;
        if(plan==DraftPlan::Select){
            // Discover every accessory (including hidden ones) and submit in
            // reverse order to test canonical readback independent of rank.
            if(const auto r=OpenSceneTimeline())return r;
            const auto& api=p.sceneTimeline;
            MmsAccessoryTracksV1 full{H<MmsAccessoryTracksV1>()};
            std::vector<MmsAccessoryTrackV1> tracks(view->accessoryCount);
            if(const auto r=api.readAccessoryTracks(api.context,&full,tracks.data(),view->accessoryCount))return r;
            if(full.count!=view->accessoryCount)return MMS_E_STALE;
            for(auto i=tracks.rbegin();i!=tracks.rend();++i)
                request.rows.push_back({i->object,MMS_TIMELINE_ACCESSORY,0});
        }else if(count)request.rows.assign(rows,rows+count);
        p.rowRequest=std::move(request);
        const auto result=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.rowRequest={};
        return result;
    });
}

extern "C" MmsResult MMS_CALL UiRowsListen(uint32_t enable){
    if(const auto r=Ready())return r;
    auto& w=current->rowEvents;
    const auto& api=current->observations.api;
    if(bool(enable)==bool(w.token)||w.invalid)return MMS_E_FAILED;
    if(enable){
        MmsEventCapabilitiesV1 caps{H<MmsEventCapabilitiesV1>()};
        if(const auto r=api.getCapabilities(api.context,&caps))return r;
        const MmsEventSubscriptionDescV1 desc{H<MmsEventSubscriptionDescV1>(),rowMask,0,0,current,OnRows};
        w={};
        const auto rc=api.subscribe(api.context,&desc,&w.token);
        if(!(caps.supportedMask&rowMask))
            return rc==MMS_E_UNSUPPORTED&&!w.token?MMS_E_UNSUPPORTED:MMS_E_FAILED;
        return !rc&&w.token&&!w.delivered&&!w.invalid?MMS_OK:MMS_E_FAILED;
    }
    const auto retired=w.token;
    if(const auto r=api.unsubscribe(api.context,retired))return r;
    w.token=0;
    MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
    return api.query(api.context,retired,&state)==MMS_E_NOT_FOUND?MMS_OK:MMS_E_FAILED;
}

extern "C" MmsResult MMS_CALL UiRowsCheck(uint32_t count,const MmsRowSelectionV1* view,const MmsObjectRef* selected){
    if(const auto r=Ready())return r;
    const auto& w=current->rowEvents;
    const auto& api=current->observations.api;
    if(w.invalid)return MMS_E_FAILED;
    if(w.token){
        MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
        if(api.query(api.context,w.token,&state)||!state.active||state.eventMask!=rowMask||
           state.deliveredCount!=w.delivered||state.lastSequence!=w.sequence||state.droppedCount)return MMS_E_FAILED;
    }
    if(w.delivered<count)return MMS_E_BUSY;
    if(w.delivered!=count)return MMS_E_CONFLICT;
    if(view&&(std::memcmp(&w.last,view,sizeof(w.last))||view->selectedCount!=w.selected.size()||
              (view->selectedCount&&(!selected||std::memcmp(w.selected.data(),selected,sizeof(*selected)*w.selected.size())))))
        return MMS_E_STALE;
    return MMS_OK;
}

extern "C" MmsResult MMS_CALL UiRowsWorker(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->selection;
        MmsRowSelectionV1 view{H<MmsRowSelectionV1>()};
        const auto before=view;
        MmsResult read=MMS_OK,write=MMS_OK;
        std::thread worker([&]{
            read=api.readRows(api.context,&view,nullptr,0);
            write=api.applyRows(api.context,&view,MMS_SELECTION_CLEAR,nullptr,0);
        });
        worker.join();
        return read==MMS_E_THREAD&&write==MMS_E_THREAD&&!std::memcmp(&view,&before,sizeof(view))?MMS_OK:MMS_E_FAILED;
    });
}
