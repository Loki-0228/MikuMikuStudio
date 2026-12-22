// Independent editor fixture. The DLL reads registered motion and maps
// business keys to its own pixels without a native grid handle.
namespace {
MmsResult ReadPanelTracks(Plugin& p,PanelMoveGesture& d,uint32_t bone){
    using namespace mms::sdk;
    const auto& api=p.selection;
    d.source={H<MmsTimelineSelectionV1>()};
    if(auto r=api.readTimeline(api.context,&d.source,nullptr,0))return r;
    if(d.model){
        if(d.source.modelSlot==UINT32_MAX)return MMS_E_NOT_READY;
        EvaluationBoneMotionServices service;
        EvaluationBoneMotionSource source;
        if(auto r=service.Query(p.host,service))return r;
        if(auto r=service.Capture(source))return r;
        MmsBoneMotionInfoV1 info{};
        MmsBoneMotionTrackV1 track{};
        if(auto r=source.Info(info))return r;
        if(auto r=source.TrackAt(bone,track))return r;
        std::vector<MmsBoneMotionKeyV1> keys;
        if(auto r=source.ReadKeys(track.firstKey,track.keyCount,keys))return r;
        if(auto r=source.Release())return r;
        if(info.sceneRevision!=d.source.sceneRevision)return MMS_E_STALE;
        // Leave the intermediate key as a collision constraint.
        for(const auto& k:keys)if(k.frame==-10||k.frame==12)
            d.keys.push_back({MMS_TIMELINE_BONE,d.source.modelSlot,bone,k.frame});
        return d.keys.size()==2?MMS_OK:MMS_E_NOT_FOUND;
    }
    if(d.source.modelSlot!=UINT32_MAX)return MMS_E_NOT_READY;
    EvaluationCameraMotionServices camera;
    EvaluationCameraMotionSource motion;
    if(auto r=camera.Query(p.host,camera))return r;
    if(auto r=camera.Capture(motion))return r;
    MmsCameraMotionInfoV1 info{};
    std::vector<MmsCameraMotionKeyV1> keys;
    if(auto r=motion.Describe(info))return r;
    if(auto r=motion.ReadKeys(0,info.keyCount,keys))return r;
    if(auto r=motion.Release())return r;
    if(info.sceneRevision!=d.source.sceneRevision)return MMS_E_STALE;
    for(const auto& k:keys)if(k.frame)d.keys.push_back({MMS_TIMELINE_CAMERA,UINT32_MAX,UINT32_MAX,k.frame});
    EvaluationEnvironmentMotionServices environment;
    EvaluationEnvironmentMotionSource source;
    if(auto r=environment.Query(p.host,environment))return r;
    if(auto r=environment.Capture(source))return r;
    MmsEnvironmentMotionInfoV1 scene{};
    if(auto r=source.Describe(scene))return r;
    if(scene.sceneRevision!=d.source.sceneRevision)return MMS_E_STALE;
    for(auto track:{MMS_ENVIRONMENT_LIGHT,MMS_ENVIRONMENT_SHADOW}){
        std::vector<MmsEnvironmentMotionKeyV1> values;
        if(auto r=source.ReadKeys(track,0,scene.keyCounts[track],values))return r;
        const auto kind=track==MMS_ENVIRONMENT_LIGHT?MMS_TIMELINE_LIGHT:MMS_TIMELINE_SHADOW;
        for(const auto& k:values)if(k.frame)d.keys.push_back({kind,UINT32_MAX,UINT32_MAX,k.frame});
    }
    if(auto r=source.Release())return r;
    return d.keys.size()==4?MMS_OK:MMS_E_NOT_FOUND;
}
MmsUiGeometryPointV1 PanelKeyPoint(const PanelMoveGesture::Layout& layout,const MmsSelectionKeyV1& key,int32_t offset){
    const double frame=double(key.frame)+offset;
    if(key.kind==MMS_TIMELINE_BONE)return {16.+4.*(frame+10.),26.};
    return {layout.left+layout.step*(frame-layout.first),10.+16.*layout.rows.at(key.kind)};
}
void PaintPanelMove(const Plugin& p,HDC dc,RECT client){
    if(!dc)return;
    const auto& d=p.panelMove;
    const auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto prior=SetDCBrushColor(dc,RGB(245,247,250));
    FillRect(dc,&client,brush);
    int32_t effective=d.anchor;
    // Read after input dispatch, when the shared planner has constrained
    // the latest sample. A submitted request is not proof of its result.
    if(p.move&&p.timelineEdit.readDraft(p.timelineEdit.context,p.move,&effective)==MMS_E_STALE)
        p.timelineEdit.readCommittedFrame(p.timelineEdit.context,p.move,&effective);
    const double scale=p.panelDpi/96.;
    const auto radius=std::max(1L,std::lround(1.5*scale));
    SetDCBrushColor(dc,RGB(219,61,130));
    for(const auto& key:d.keys){
        const auto pt=PanelKeyPoint(d.layout,key,effective-d.anchor);
        const LONG x=std::lround(pt.x*scale),y=std::lround(pt.y*scale);
        RECT mark{x-radius,y-radius,x+radius+1,y+radius+1};
        FillRect(dc,&mark,brush);
    }
    SetDCBrushColor(dc,prior);
}
MmsResult PanelMovePointer(Plugin& p,const MmsUiPointerEventV1& event){
    auto& d=p.panelMove;
    const auto& api=p.timelineEdit;
    const auto reject=[&](const char* op,MmsResult r){
        std::fprintf(stderr,"FAIL panel move %s rc=%d kind=%u x=%.3f y=%.3f\n",
                     op,r,event.kind,event.localDip.x,event.localDip.y);
        ++p.trace.invalid;
        return MMS_E_FAILED;
    };
    if(p.displayView)InvalidateRect(p.displayView,nullptr,FALSE);
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    if(event.kind==MMS_UI_POINTER_DOWN){
        const auto it=std::find_if(d.keys.begin(),d.keys.end(),[&](const auto& key){
            const auto point=PanelKeyPoint(d.layout,key,0);
            return std::abs(point.x-event.localDip.x)<2.&&std::abs(point.y-event.localDip.y)<3.;
        });
        if(it==d.keys.end())return reject("local hit",MMS_E_NOT_FOUND);
        const auto& s=p.selection;
        MmsHandle untouched=19;
        const auto native=s.beginTimelineMove(s.context,event.region,&d.source,MMS_SELECTION_REPLACE,
            d.keys.data(),uint32_t(d.keys.size()),&untouched);
        if(native!=MMS_E_NOT_READY||untouched!=19)return reject("native grid accepted panel",native);
        d.anchor=it->frame;
        // The global panel starts with the clicked key already selected.
        // Its anchor is deliberately absent from the three additions.
        std::array<MmsSelectionKeyV1,3> additions{};
        if(!d.model){
            const auto removed=s.beginPanelMove(s.context,event.region,&d.source,&*it,MMS_SELECTION_REMOVE,
                &*it,1,&untouched);
            if(removed!=MMS_E_CONFLICT||untouched!=19)return reject("removed anchor",removed);
            if(d.keys.size()!=additions.size()+1)return reject("unexpected group size",MMS_E_ARGUMENT);
            std::copy(it+1,d.keys.end(),std::copy(d.keys.begin(),it,additions.begin()));
        }
        const auto rc=s.beginPanelMove(s.context,event.region,&d.source,&*it,
            d.model?MMS_SELECTION_REPLACE:MMS_SELECTION_ADD,d.model?d.keys.data():additions.data(),
            uint32_t(d.model?d.keys.size():additions.size()),&p.move);
        if(rc||!p.move)return reject("beginPanelMove",rc);
        return MMS_OK;
    }
    const auto target=int32_t(std::lround(d.model?(event.localDip.x-16.)/4.-10.:
                                         (event.localDip.x-d.layout.left)/d.layout.step+d.layout.first));
    if(auto r=api.updateDraft(api.context,p.move,target))return reject("updateDraft",r);
    if(event.kind!=MMS_UI_POINTER_UP||d.plan==DraftPlan::Omit)return MMS_OK;
    if(d.plan==DraftPlan::Cancel)return api.cancelDraft(api.context,p.move);
    if(auto r=api.commitDraft(api.context,p.move))return reject("commitDraft",r);
    return d.plan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
MmsResult SetupPanelMove(MmsHandle region,DraftPlan plan,bool model,uint32_t bone){
    if(const auto r=Ready())return r;
    if((region==0)!=(plan==DraftPlan::Off))return MMS_E_ARGUMENT;
    auto& p=*current;
    return Guard([&]() -> MmsResult {
        PanelMoveGesture d{};
        if(region){
            if(!p.timelineSurface||!p.displayView)return MMS_E_NOT_READY;
            d.region=region;
            if(region==p.panelMove.region&&!model)d.layout=p.panelMove.layout;
            d.plan=plan;
            d.model=model;
            if(auto r=ReadPanelTracks(p,d,bone)){
                std::fprintf(stderr,"FAIL panel motion source model=%d rc=%d keys=%zu\n",int(model),r,d.keys.size());
                return r;
            }
        }
        p.panelMove=std::move(d);
        p.move=0;
        if(p.displayView)InvalidateRect(p.displayView,nullptr,FALSE);
        return MMS_OK;
    });
}
}
extern "C" MmsResult MMS_CALL UiPanelMovePlan(MmsHandle region,DraftPlan plan){
    return SetupPanelMove(region,plan,false,0);
}
extern "C" MmsResult MMS_CALL UiPanelBoneMovePlan(MmsHandle region,DraftPlan plan,uint32_t bone){
    return SetupPanelMove(region,plan,true,bone);
}
