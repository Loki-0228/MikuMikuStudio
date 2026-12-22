// The replacement panel submits model group identities, never native row numbers.
namespace {
MmsResult InvokeGroups(Plugin& p){
    auto& request=p.groupRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.selection;
    const auto submit=[&]{
        return api.applyModelGroups(api.context,&request.source,
            request.groups.empty()?nullptr:request.groups.data(),uint32_t(request.groups.size()));
    };
    if(const auto r=submit())return r;
    MmsModelSelectionV1 live{H<MmsModelSelectionV1>()};
    MmsModelTracksV1 tracks{H<MmsModelTracksV1>()};
    if(submit()!=MMS_E_CONFLICT||
       api.applyModelMembers(api.context,&request.source,MMS_SELECTION_CLEAR,nullptr,0)!=MMS_E_CONFLICT||
       p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY||
       api.readModelMembers(api.context,&live,nullptr,0)||std::memcmp(&live,&request.source,sizeof(live))||
       OpenSceneTimeline()||p.sceneTimeline.readModelTracks(p.sceneTimeline.context,&tracks,nullptr,0,nullptr,0)||
       tracks.rowsRevision!=live.rowsRevision||std::memcmp(&tracks.object,&live.object,sizeof(live.object)))
        return MMS_E_FAILED;
    // The host must own the source and the entire batch before returning.
    request.source.rowsRevision=0;
    for(auto& group:request.groups)group={0,2};
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiGroupsChoose(const MmsModelSelectionV1* source,
                                             const MmsModelGroupStateV1* groups,uint32_t count,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!source||(!groups&&count))return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.selection.applyModelGroups(p.selection.context,source,groups,count);
    if(p.groupRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        GroupRequest request{*source};
        request.plan=plan;
        if(count)request.groups.assign(groups,groups+count);
        p.groupRequest=std::move(request);
        const auto rc=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.groupRequest={};
        return rc;
    });
}

extern "C" MmsResult MMS_CALL UiGroupsWorker(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->selection;
        const MmsModelSelectionV1 source{H<MmsModelSelectionV1>()};
        const MmsModelGroupStateV1 group{2,0};
        MmsResult result=MMS_OK;
        std::thread worker([&]{result=api.applyModelGroups(api.context,&source,&group,1);});
        worker.join();
        return result==MMS_E_THREAD?MMS_OK:MMS_E_FAILED;
    });
}
