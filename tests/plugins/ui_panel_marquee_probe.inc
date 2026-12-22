// A workspace child owns the row layout and pointer-to-cell conversion.
// Only business identities and signed frame bounds cross the selection ABI.
namespace {
MmsResult PanelMarqueePointer(Plugin& p,const MmsUiPointerEventV1& event){
    auto& state=p.marquee;
    const auto& api=p.selection;
    const bool model=state.bone!=UINT32_MAX;
    const auto reject=[&](const char* step,MmsResult r=MMS_E_FAILED){
        std::fprintf(stderr,"FAIL panel marquee %s event=%u result=%d\n",step,event.kind,r);
        ++p.trace.invalid;
        return MMS_E_FAILED;
    };
    if(p.displayView)InvalidateRect(p.displayView,nullptr,FALSE);
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    const MmsTimelineRangeV1 bounds=model?MmsTimelineRangeV1{-10,15,1,1}:MmsTimelineRangeV1{0,8,0,2};
    const auto frame=int32_t(std::clamp(std::lround(model?(event.localDip.x-16.)/4.-10.:(event.localDip.x-12.)/8.),
                                        long(bounds.firstFrame),long(bounds.lastFrame)));
    const auto row=model?1u:uint32_t(std::clamp(std::lround((event.localDip.y-10.)/16.),0L,2L));
    if(event.kind==MMS_UI_POINTER_DOWN){
        state.source={H<MmsTimelineSelectionV1>()};
        if(auto r=api.readTimeline(api.context,&state.source,nullptr,0))return reject("read source",r);
        const auto slot=state.source.modelSlot;
        if(model!=(slot!=UINT32_MAX))return reject("mode");
        MmsTimelinePanelTrackV1 tracks[]{
            {MMS_TIMELINE_SHADOW,UINT32_MAX,UINT32_MAX,2},
            {MMS_TIMELINE_CAMERA,UINT32_MAX,UINT32_MAX,0},
            {MMS_TIMELINE_LIGHT,UINT32_MAX,UINT32_MAX,1},
            {MMS_TIMELINE_CAMERA,UINT32_MAX,UINT32_MAX,0},
            {MMS_TIMELINE_GRAVITY,UINT32_MAX,UINT32_MAX,0}};
        if(model)tracks[0]={MMS_TIMELINE_BONE,slot,state.bone,1};
        if(state.folded){
            tracks[0].row=tracks[2].row=0;
            tracks[3].row=2;
        }
        // Query the complete local view, including unselected keys and roots.
        const auto n=model?1u:state.folded?5u:4u;
        state.trackCount=n;
        std::copy_n(tracks,n,state.tracks.begin());
        uint32_t count=99;
        if(auto r=api.readPanelRange(api.context,&state.source,tracks,n,&bounds,state.candidates.data(),
                                     uint32_t(state.candidates.size()),&count))return reject("range",r);
        if(count!=(model?4u:state.folded?8u:7u))return reject("local key count",MmsResult(count));
        MmsHandle untouched=19;
        if(api.beginMarquee(api.context,event.region,&state.source,state.operation,&untouched)!=MMS_E_NOT_READY||
           untouched!=19)return reject("native grid");
        if(auto r=api.beginPanelMarquee(api.context,event.region,&state.source,tracks,n,&bounds,
                                         frame,row,state.operation,&state.token))return reject("begin",r);
        for(auto& track:tracks)track={};
    }else{
        if(event.kind==MMS_UI_POINTER_UP){
            if(api.commitMarquee(api.context,state.token)!=MMS_E_NOT_READY)return reject("missing final sample");
            if(state.plan==DraftPlan::MissingFinal)return MMS_OK;
        }
        if(auto r=api.updatePanelMarquee(api.context,state.token,frame,row))return reject("sample",r);
    }
    if(auto r=api.readMarquee(api.context,state.token,&state.box,state.candidates.data(),
                               uint32_t(state.candidates.size()),&state.count))return reject("private keys",r);
    if(event.kind!=MMS_UI_POINTER_UP||state.plan==DraftPlan::Omit)return MMS_OK;
    if(state.plan==DraftPlan::Cancel)return api.cancelMarquee(api.context,state.token);
    if(auto r=api.commitMarquee(api.context,state.token))return reject("submit",r);
    MmsTimelineSelectionV1 before{H<MmsTimelineSelectionV1>()};
    if(api.readTimeline(api.context,&before,nullptr,0)||std::memcmp(&before,&state.source,sizeof(before)))
        return reject("early publication");
    return state.plan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
void PaintPanelMarquee(const Plugin& p,HDC dc,RECT client){
    if(!dc)return;
    const auto& state=p.marquee;
    const auto& api=p.selection;
    const auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto prior=SetDCBrushColor(dc,RGB(245,247,250));
    FillRect(dc,&client,brush);
    MmsResult outcome{};
    if(state.token&&api.readMarqueeResult(api.context,state.token,&outcome)==MMS_E_BUSY){
        const double scale=p.panelDpi/96.;
        const auto px=[&](double dip){return std::lround(dip*scale);};
        const bool model=state.bone!=UINT32_MAX;
        const auto x=[&](int frame){return model?16.+4.*(frame+10.):12.+8.*frame;};
        const auto half=model?2.:4.;
        RECT box{px(x(state.box.firstFrame)-half),px(2.+16.*state.box.firstRow),
                 px(x(state.box.lastFrame)+half),px(18.+16.*state.box.lastRow)};
        SetDCBrushColor(dc,RGB(201,225,244));
        FillRect(dc,&box,brush);
        SetDCBrushColor(dc,RGB(219,61,130));
        for(uint32_t i=0;i<state.count;++i){
            const auto& k=state.candidates[i];
            const auto cx=px(x(k.frame));
            for(uint32_t j=0;j<state.trackCount;++j){
                const auto& t=state.tracks[j];
                if(t.kind!=k.kind||t.ownerSlot!=k.ownerSlot||t.index!=k.index||
                   t.row<state.box.firstRow||t.row>state.box.lastRow)continue;
                const auto cy=px(10.+16.*t.row);
                RECT mark{cx-1,cy-1,cx+2,cy+2};
                FillRect(dc,&mark,brush);
            }
        }
    }
    SetDCBrushColor(dc,prior);
}
}
extern "C" MmsResult MMS_CALL UiPanelMarqueePlan(MmsHandle region,uint32_t operation,DraftPlan plan,uint32_t bone,uint32_t folded){
    if(const auto r=Ready())return r;
    if(!region||!current->timelineSurface||!current->displayView||plan==DraftPlan::Off)return MMS_E_ARGUMENT;
    current->marquee={region,0,operation,0,plan};
    current->marquee.panel=true;
    current->marquee.bone=bone;
    current->marquee.folded=folded!=0;
    return MMS_OK;
}
