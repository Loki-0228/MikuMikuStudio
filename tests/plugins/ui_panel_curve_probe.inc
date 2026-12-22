// The panel chooses a grip in its own coordinate system. It obtains the
// business data during DOWN without binding the host's native plot.
namespace {
constexpr double panelWidth=120.,panelHeight=56.;
MmsUiGeometryPointV1 PanelCurveDip(const MmsUiCurveParametersV1& s,MmsUiGeometryPointV1 value){
    return {std::clamp((value.x-s.xMin)*panelWidth/(s.xMax-s.xMin),1.,panelWidth-1.),
            std::clamp((s.yMax-value.y)*panelHeight/(s.yMax-s.yMin),1.,panelHeight-1.)};
}
POINT PanelCurvePixel(MmsUiGeometryPointV1 dip,uint32_t dpi){
    const double scale=dpi/96.;
    return {std::lround(dip.x*scale),std::lround(dip.y*scale)};
}
void InvalidatePanelCurve(const Plugin& p){
    if(!p.curveSurface||!p.displayView)return;
    const auto end=PanelCurvePixel({panelWidth,panelHeight},p.panelDpi);
    const RECT plot{0,0,end.x,end.y};
    InvalidateRect(p.displayView,&plot,FALSE);
}
void ShowPanelControl(Plugin& p,MmsUiGeometryPointV1 point){
    auto& d=p.panelCurve;
    if(d.effective.x==point.x&&d.effective.y==point.y)return;
    d.effective=point;
    InvalidatePanelCurve(p);
}
void PaintPanelCurve(const Plugin& p,HDC dc,RECT client){
    if(!dc)return;
    const int saved=SaveDC(dc);
    if(!saved)return;
    const auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc,RGB(245,247,250));
    FillRect(dc,&client,brush);
    const auto& d=p.panelCurve;
    const auto& s=d.source;
    if(d.region&&p.panelDpi&&s.xMax>s.xMin&&s.yMax>s.yMin){
        const auto end=PanelCurvePixel({panelWidth,panelHeight},p.panelDpi);
        const RECT plot{0,0,end.x,end.y};
        IntersectClipRect(dc,0,0,end.x,end.y);
        SetDCBrushColor(dc,RGB(255,255,255));
        FillRect(dc,&plot,brush);
        const auto pixel=[&](MmsUiGeometryPointV1 value){
            return PanelCurvePixel(PanelCurveDip(s,value),p.panelDpi);
        };
        POINT path[]{pixel({s.xMin,s.startValue}),pixel(s.controls[0]),pixel(s.controls[1]),pixel({s.xMax,s.endValue})};
        path[d.grip]=pixel(d.effective);
        SelectObject(dc,GetStockObject(DC_PEN));
        SetDCPenColor(dc,RGB(150,159,177));
        Polyline(dc,path,2);
        Polyline(dc,path+2,2);
        SetDCPenColor(dc,RGB(48,57,85));
        PolyBezier(dc,path,4);
        const LONG radius=std::max(1L,std::lround(2.*p.panelDpi/96.));
        const auto mark=[&](POINT center,COLORREF color){
            const RECT square{center.x-radius,center.y-radius,center.x+radius+1,center.y+radius+1};
            SetDCBrushColor(dc,color);
            FillRect(dc,&square,brush);
        };
        mark(path[3-d.grip],RGB(24,124,169));
        mark(path[d.grip],RGB(219,61,130));
    }
    RestoreDC(dc,saved);
}
// Only the plugin's own child and copied parameter values participate in paint.
LRESULT CALLBACK PanelEditorWindow(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR user){
    auto& p=*reinterpret_cast<Plugin*>(user);
    if(msg==WM_NCDESTROY){
        RemoveWindowSubclass(hwnd,PanelEditorWindow,id);
        if(p.displayView==hwnd)p.displayView=nullptr;
    }else if(p.displayView==hwnd){
        if(msg==WM_ERASEBKGND)return 1;
        if(msg==WM_PAINT||msg==WM_PRINTCLIENT){
            PAINTSTRUCT paint{};
            const auto dc=msg==WM_PAINT?BeginPaint(hwnd,&paint):reinterpret_cast<HDC>(wp);
            RECT client{};
            if(GetClientRect(hwnd,&client)){
                if(p.timelineSurface&&p.marquee.panel)PaintPanelMarquee(p,dc,client);
                else if(p.timelineSurface)PaintPanelMove(p,dc,client);
                else PaintPanelCurve(p,dc,client);
            }
            if(msg==WM_PAINT)EndPaint(hwnd,&paint);
            return 0;
        }
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
}
MmsResult PanelCurvePointer(Plugin& p,const MmsUiPointerEventV1& event){
    auto& d=p.panelCurve;
    if(event.kind==MMS_UI_POINTER_CANCEL){
        ShowPanelControl(p,d.source.controls[d.grip-1]);
        return MMS_OK;
    }
    const auto& api=p.curveEdit;
    const auto reject=[&](const char* operation,MmsResult result=MMS_E_FAILED){
        std::fprintf(stderr,"FAIL panel curve %s rc=%d event=%u kind=%u mode=%u grip=%u dip=(%.6f,%.6f)\n",
                     operation,result,event.kind,d.source.kind,d.source.mode,d.grip,event.localDip.x,event.localDip.y);
        ++p.trace.invalid;
        return MMS_E_FAILED;
    };
    if(event.kind==MMS_UI_POINTER_DOWN){
        if(!p.curveSurface||!p.displayView||event.target.element!=p.displayPanel||!event.target.instanceGeneration||
           event.target.projectEpoch!=d.source.projectEpoch)return reject("panel identity");
        MmsHandle untouched=0xabc;
        const auto early=api.beginDraft(api.context,event.region,d.grip,&untouched);
        if(early!=MMS_E_NOT_READY||untouched!=0xabc)return reject("begin before readParameters",early);
        if(!p.capture)return MMS_OK;
        if(p.trace.capture!=MMS_OK)return reject("capturePointer",p.trace.capture);
        MmsUiCurveParametersV1 live{H<MmsUiCurveParametersV1>()};
        if(const auto r=api.readParameters(api.context,&live))return reject("readParameters",r);
        if(std::memcmp(&live,&d.source,sizeof(live)))return reject("parameter snapshot mismatch");
        d.source=live;
        d.effective=live.controls[d.grip-1];
        if(!(live.xMax>live.xMin&&live.yMax>live.yMin))return reject("invalid parameter bounds");
        const auto center=PanelCurveDip(live,d.effective);
        if(!(std::abs(event.localDip.x-center.x)<=2.&&std::abs(event.localDip.y-center.y)<=2.))
            return reject("press missed the source handle");
        const auto direct=api.applyParameter(api.context,&d.source,d.grip,&d.effective);
        if(direct!=MMS_E_NOT_READY)return reject("command-only applyParameter",direct);
        if(const auto r=api.beginDraft(api.context,event.region,d.grip,&p.draft))return reject("beginDraft",r);
        if(!p.draft)return reject("empty token");
        const auto duplicate=api.beginDraft(api.context,event.region,d.grip,&untouched);
        if(duplicate!=MMS_E_CONFLICT||untouched!=0xabc)return reject("duplicate beginDraft",duplicate);
        return MMS_OK;
    }
    const bool up=event.kind==MMS_UI_POINTER_UP;
    if(!up&&event.kind!=MMS_UI_POINTER_MOVE)return reject("unexpected event");
    if(!p.measuring){
        // The preceding callback has completed. Its projected control must
        // now agree with the host's independently applied draft.
        MmsUiGeometryPointV1 last{};
        if(const auto r=api.readDraft(api.context,p.draft,&last))return reject("readDraft",r);
        if(!(std::abs(last.x-d.effective.x)<1e-8&&std::abs(last.y-d.effective.y)<1e-8))
            return reject("readDraft disagrees with previewParameter");
    }
    // A queued submission has no final result yet. Restore the published
    // source until the next explicit parameter read confirms the new curve.
    if(up)ShowPanelControl(p,d.source.controls[d.grip-1]);
    if(up&&d.plan==DraftPlan::MissingFinal){
        const auto r=api.commitDraft(api.context,p.draft);
        return r==MMS_E_NOT_READY?MMS_OK:reject("commit without final sample",r);
    }
    const auto& s=d.source;
    MmsUiGeometryPointV1 point{
        s.xMin+(s.xMax-s.xMin)*std::clamp(event.localDip.x/panelWidth,0.,1.),
        s.yMax-(s.yMax-s.yMin)*std::clamp(event.localDip.y/panelHeight,0.,1.)};
    if(s.mode==MMS_UI_CURVE_RATE)point={std::round(point.x),std::round(point.y)};
    if(up&&d.plan==DraftPlan::Unchanged)point=s.controls[d.grip-1];
    MmsUiGeometryPointV1 effective{};
    if(const auto r=api.previewParameter(api.context,&s,d.grip,&point,&effective))
        return reject("previewParameter",r);
    if(const auto r=api.updateDraft(api.context,p.draft,&point))return reject("updateDraft",r);
    if(!up){ShowPanelControl(p,effective);return MMS_OK;}
    if(d.plan==DraftPlan::Omit)return MMS_OK;
    if(d.plan==DraftPlan::Cancel){
        if(const auto r=api.cancelDraft(api.context,p.draft))return reject("cancelDraft",r);
        return MMS_OK;
    }
    if(const auto r=api.commitDraft(api.context,p.draft))return reject("commitDraft",r);
    MmsResult outcome=61;
    const auto pending=api.readResult(api.context,p.draft,&outcome);
    if(pending!=MMS_E_BUSY||outcome!=61)return reject("premature readResult",pending);
    return d.plan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
}

extern "C" MmsResult MMS_CALL UiPanelCurvePlan(MmsHandle region,DraftPlan plan,uint32_t grip,
                                               const MmsUiCurveParametersV1* expected){
    if(const auto r=Ready())return r;
    auto& p=*current;
    auto& d=p.panelCurve;
    if(plan==DraftPlan::Off){
        if(region||grip||expected)return MMS_E_ARGUMENT;
        if(d.region)InvalidatePanelCurve(p);
        d={};
    }else{
        if(!region||!expected||plan>DraftPlan::Unchanged||
           (grip!=MMS_UI_CURVE_FIRST&&grip!=MMS_UI_CURVE_SECOND))return MMS_E_ARGUMENT;
        if(!p.curveSurface||!p.displayView)return MMS_E_NOT_READY;
        MmsUiCurveParametersV1 live{H<MmsUiCurveParametersV1>()};
        if(const auto r=p.curveEdit.readParameters(p.curveEdit.context,&live)){
            std::fprintf(stderr,"FAIL panel curve plan readParameters rc=%d\n",r);
            return r;
        }
        if(std::memcmp(&live,expected,sizeof(live))){
            std::fprintf(stderr,"FAIL panel curve plan source mismatch\n");
            return MMS_E_STALE;
        }
        const auto original=live.controls[grip-1];
        const bool changed=d.grip!=grip||std::memcmp(&live,&d.source,sizeof(live))||
                           d.effective.x!=original.x||d.effective.y!=original.y;
        d={region,plan,grip,live,original};
        if(changed)InvalidatePanelCurve(p);
    }
    p.draft=0;
    return MMS_OK;
}
