// A plugin-defined camera Rate editor. Its plot occupies the top part of the
// replacement canvas. Both painting and hit testing use the same DIP mapping.
namespace {
MmsUiGeometryPointV1 RatePosition(const WorkspaceRate& d,MmsUiGeometryPointV1 p){
    return {d.width*(1+6*p.x/127.)/8,d.height*(4-3*p.y/127.)/8};
}
MmsUiGeometryPointV1 RateRequest(const WorkspaceRate& d,MmsUiGeometryPointV1 dip){
    const auto snap=[](double t){return std::clamp(16*std::round(t*127/16),0.,127.);};
    return {snap((8*dip.x/d.width-1)/6),snap((4-8*dip.y/d.height)/3)};
}
MmsUiCanvasPartV1 RatePart(const WorkspaceRate& d,uint32_t id){
    const auto p=RatePosition(d,d.grip==id?d.effective:d.source.controls[id-1]);
    return {id,0,p,p.x-2,p.y-2,p.x+2,p.y+2};
}
struct RateFrame {
    static constexpr unsigned segments=16;
    MmsUiPaintCommandV1 commands[segments+6]{};
    MmsUiCanvasPartV1 parts[2];
    MmsUiCanvasFrameV1 frame;
    RateFrame(const WorkspaceRate& d,const MmsUiTargetRefV1& target,uint64_t geometry)
        :parts{RatePart(d,MMS_UI_CURVE_FIRST),RatePart(d,MMS_UI_CURVE_SECOND)},
         frame{H<MmsUiCanvasFrameV1>(),{H<MmsUiPaintListV1>(),target,geometry,commands,0},d.contentRevision,parts,2}{
        auto& list=frame.paint;
        constexpr uint32_t opaque=0xff000000u;
        const auto line=[&](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b,COLORREF color){
            commands[list.count++]={MMS_UI_PAINT_LINE,opaque|color,a.x,a.y,b.x,b.y};
        };
        const auto box=[&](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b,COLORREF color){
            commands[list.count++]={MMS_UI_PAINT_FILL_RECT,opaque|color,a.x,a.y,b.x,b.y};
        };
        const auto marker=[&](const MmsUiCanvasPartV1& p,COLORREF color){
            box({p.left,p.top},{p.right,p.bottom},color);
        };
        const auto start=RatePosition(d,{0,0}),end=RatePosition(d,{127,127});
        const auto a=parts[0].center,b=parts[1].center;
        box({0,0},{d.width,d.height},RGB(248,249,251));
        box({start.x,end.y},{end.x,start.y},RGB(230,236,245));
        line(start,a,RGB(132,141,158));
        line(end,b,RGB(132,141,158));
        auto previous=start;
        for(unsigned i=1;i<=segments;++i){
            const double t=double(i)/segments,u=1-t;
            const MmsUiGeometryPointV1 p{u*u*u*start.x+3*u*u*t*a.x+3*u*t*t*b.x+t*t*t*end.x,
                                         u*u*u*start.y+3*u*u*t*a.y+3*u*t*t*b.y+t*t*t*end.y};
            line(previous,p,RGB(57,66,97));
            previous=p;
        }
        marker(parts[0],RGB(217,45,122));
        marker(parts[1],RGB(14,140,156));
    }
};
MmsResult MMS_CALL WorkspaceRatePointer(void* user,const MmsUiPointerEventV1* event,uint32_t* disposition){
    if(!current||user!=current||!event||!disposition||GetCurrentThreadId()!=current->thread)return MMS_E_ARGUMENT;
    auto& p=*current;
    auto& d=p.workspaceRate;
    auto& trace=p.trace;
    const auto& api=p.curveEdit;
    const auto fail=[&](const char* action,MmsResult result){
        ++trace.invalid;
        std::fprintf(stderr,"FAIL workspace Rate %s result=%d kind=%u\n",action,result,event->kind);
        return MMS_E_FAILED;
    };
    if(event->region!=d.region||event->target.projectEpoch!=d.source.projectEpoch||
       trace.count>=_countof(trace.events))return fail("event identity",MMS_E_STALE);
    if(p.measuring&&event->kind==MMS_UI_POINTER_MOVE)++p.moves;
    else trace.events[trace.count++]=*event;
    *disposition=MMS_UI_INPUT_HANDLED;
    if(event->kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    if(event->kind==MMS_UI_POINTER_DOWN){
        d.grip=0;
        p.draft=0;
        uint32_t match=0;
        for(const auto id:{MMS_UI_CURVE_FIRST,MMS_UI_CURVE_SECOND}){
            const auto part=RatePart(d,id);
            const auto pt=event->localDip;
            if(pt.x>=part.left&&pt.x<part.right&&pt.y>=part.top&&pt.y<part.bottom){
                if(match){*disposition=MMS_UI_INPUT_PASS;return MMS_OK;}
                match=id;
            }
        }
        d.grip=match;
        if(!d.grip){*disposition=MMS_UI_INPUT_PASS;return MMS_OK;}
        trace.capture=p.input.capturePointer(p.input.context,d.region);
        if(trace.capture)return fail("capturePointer",trace.capture);
        MmsUiCurveParametersV1 live{H<MmsUiCurveParametersV1>()};
        if(const auto r=api.readParameters(api.context,&live))return fail("readParameters",r);
        if(std::memcmp(&live,&d.source,sizeof(live)))return fail("changed source",MMS_E_STALE);
        d.effective=live.controls[d.grip-1];
        if(const auto r=api.beginDraft(api.context,d.region,d.grip,&p.draft))return fail("beginDraft",r);
        return MMS_OK;
    }
    if(event->kind!=MMS_UI_POINTER_MOVE&&event->kind!=MMS_UI_POINTER_UP)return fail("event kind",MMS_E_ARGUMENT);
    const auto request=RateRequest(d,event->localDip);
    if(const auto r=api.previewParameter(api.context,&d.source,d.grip,&request,&d.effective))
        return fail("previewParameter",r);
    if(const auto r=api.updateDraft(api.context,p.draft,&request))return fail("updateDraft",r);
    if(event->kind==MMS_UI_POINTER_UP){
        if(const auto r=api.commitDraft(api.context,p.draft))return fail("commitDraft",r);
    }else{
        // Redraw the complete plot so the previous marker cannot bleed through.
        const RateFrame frame(d,event->target,event->geometryRevision);
        if(const auto r=p.workspace.previewCanvas(p.workspace.context,d.region,&frame.frame))return fail("previewCanvas",r);
    }
    return MMS_OK;
}
}
extern "C" MmsResult MMS_CALL UiWorkspaceRate(const MmsUiTargetRefV1* target,uint64_t geometry,MmsHandle* out){
    if(const auto r=Ready())return r;
    auto& p=*current;
    if(!out||!p.workspace.mountCanvas)return MMS_E_ARGUMENT;
    MmsUiCanvasStateV1 state{H<MmsUiCanvasStateV1>()};
    if(const auto r=p.workspace.queryCanvas(p.workspace.context,target,geometry,&state))return r;
    if(state.status!=MMS_UI_CANVAS_AVAILABLE)return MMS_E_BUSY;
    WorkspaceRate d{};
    d.contentRevision=state.contentRevision;
    d.source.h=H<MmsUiCurveParametersV1>();
    if(const auto r=p.curveEdit.readParameters(p.curveEdit.context,&d.source))return r;
    if(d.source.mode!=MMS_UI_CURVE_RATE||d.source.kind!=MMS_TIMELINE_CAMERA)return MMS_E_UNSUPPORTED;
    MmsUiGeometrySnapshotV1 snapshot{H<MmsUiGeometrySnapshotV1>()};
    if(const auto r=p.geometry.acquire(p.geometry.context,target,geometry,&snapshot))return r;
    d.width=snapshot.widthDip;
    d.height=snapshot.heightDip;
    if(const auto r=p.geometry.releaseSnapshot(p.geometry.context,snapshot.handle))return r;
    if(!(d.width>0&&d.height>0))return MMS_E_NOT_READY;
    const RateFrame frame(d,*target,geometry);
    if(const auto r=p.workspace.mountCanvas(p.workspace.context,&frame.frame,&p,
                                           WorkspaceRatePointer,&d.region))return r;
    p.workspaceRate=d;
    *out=d.region;
    return MMS_OK;
}

extern "C" MmsResult MMS_CALL UiCanvasReadMap(const MmsUiTargetRefV1* target,uint64_t geometry,
                                             uint64_t content,MmsUiCanvasMapV1* out){
    if(const auto r=Ready())return r;
    const auto& map=current->canvasGeometry;
    return map.readMap?map.readMap(map.context,target,geometry,content,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasLocate(const MmsUiCanvasMapV1* snapshot,uint32_t id,MmsUiCanvasPartV1* out){
    if(const auto r=Ready())return r;
    const auto& map=current->canvasGeometry;
    return map.locate?map.locate(map.context,snapshot,id,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasHit(const MmsUiCanvasMapV1* snapshot,const MmsUiGeometryPointV1* local,
                                         MmsUiCanvasPartV1* out){
    if(const auto r=Ready())return r;
    const auto& map=current->canvasGeometry;
    return map.hitTest?map.hitTest(map.context,snapshot,local,out):MMS_E_NOT_READY;
}
