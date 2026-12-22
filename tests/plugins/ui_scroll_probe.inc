// Ordinary plugins scroll the native timeline viewport through a direct ui.command.
namespace {
MmsResult InvokeScroll(Plugin& p){
    auto& request=p.scrollRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.timeline;
    const auto submit=[&]{
        return api.applyScroll(api.context,&request.expected,&request.request);
    };
    if(const auto r=submit())return r;
    if(submit()!=MMS_E_CONFLICT||
       p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY)
        return MMS_E_FAILED;
    // The host must own copies of expected and request before returning.
    request.expected.scrollRevision=0;
    request.expected.rowsRevision=0;
    request.request.mask=0;
    request.request.reserved=1;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiTimelineScroll(const MmsUiTimelineViewV1* expected,
                                               const MmsUiTimelineScrollV1* request,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!expected||!request)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.timeline.applyScroll(p.timeline.context,expected,request);
    if(p.scrollRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        p.scrollRequest={*expected,*request,plan,false};
        const auto rc=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.scrollRequest={};
        return rc;
    });
}

extern "C" MmsResult MMS_CALL UiTimelineScrollWorker(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->timeline;
        const MmsUiTimelineViewV1 expected{H<MmsUiTimelineViewV1>()};
        const MmsUiTimelineScrollV1 request{H<MmsUiTimelineScrollV1>(),MMS_UI_TIMELINE_SCROLL_FRAME,0,0,0};
        MmsResult result=MMS_OK;
        std::thread worker([&]{result=api.applyScroll(api.context,&expected,&request);});
        worker.join();
        return result==MMS_E_THREAD?MMS_OK:MMS_E_FAILED;
    });
}

namespace {
MmsResult InvokeSeek(Plugin& p){
    auto& request=p.seekRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.timeline;
    const auto submit=[&]{
        return api.seekFrame(api.context,&request.expected,request.targetFrame,request.flags);
    };
    if(const auto r=submit())return r;
    if(submit()!=MMS_E_CONFLICT||
       p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY)
        return MMS_E_FAILED;
    request.expected.scrollRevision=0;
    request.expected.rowsRevision=0;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiTimelineSeek(const MmsUiTimelineViewV1* expected,
                                             int32_t targetFrame,uint32_t flags,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!expected)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.timeline.seekFrame(p.timeline.context,expected,targetFrame,flags);
    if(p.seekRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        p.seekRequest={*expected,targetFrame,flags,plan,false};
        const auto rc=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.seekRequest={};
        return rc;
    });
}

extern "C" MmsResult MMS_CALL UiTimelineSeekWorker(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->timeline;
        const MmsUiTimelineViewV1 expected{H<MmsUiTimelineViewV1>()};
        MmsResult result=MMS_OK;
        std::thread worker([&]{result=api.seekFrame(api.context,&expected,0,0);});
        worker.join();
        return result==MMS_E_THREAD?MMS_OK:MMS_E_FAILED;
    });
}

namespace {
MmsResult InvokeEditMode(Plugin& p){
    auto& request=p.editModeRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.timeline;
    const auto submit=[&]{ return api.setEditMode(api.context,&request.expected,request.editMode); };
    if(const auto r=submit())return r;
    if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY)return MMS_E_FAILED;
    request.expected.scrollRevision=0;
    request.expected.rowsRevision=0;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
MmsResult InvokeSelectModel(Plugin& p){
    auto& request=p.selectModelRequest;
    if(request.invoking)return MMS_E_BUSY;
    request.invoking=true;
    const auto& api=p.timeline;
    const auto submit=[&]{ return api.selectActiveModel(api.context,&request.expected,request.hasModel?&request.model:nullptr); };
    if(const auto r=submit())return r;
    if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY)return MMS_E_FAILED;
    request.expected.scrollRevision=0;
    request.expected.rowsRevision=0;
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiTimelineSetEditMode(const MmsUiTimelineViewV1* expected,int32_t editMode,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!expected)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.timeline.setEditMode(p.timeline.context,expected,editMode);
    if(p.editModeRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        p.editModeRequest={*expected,editMode,plan,false};
        const auto rc=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.editModeRequest={};
        return rc;
    });
}

extern "C" MmsResult MMS_CALL UiTimelineSelectModel(const MmsUiTimelineViewV1* expected,const MmsObjectRef* model,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!expected)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.timeline.selectActiveModel(p.timeline.context,expected,model);
    if(p.selectModelRequest.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        p.selectModelRequest={*expected,model?*model:MmsObjectRef{},model!=nullptr,plan,false};
        const auto rc=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.selectModelRequest={};
        return rc;
    });
}
