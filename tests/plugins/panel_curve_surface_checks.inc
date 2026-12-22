// Real mounted panel, isolated parameter provider. Intentionally omit the
// native plot factory so a panel cannot accidentally depend on a painted view.
namespace {
struct PanelCurveProbe {
    using Source=MmsUiCurveParametersV1;
    using Point=MmsUiGeometryPointV1;
    enum class End { CaptureLost, Stale, CallbackError, Revoke, HostBusy, Submit } end=End::CaptureLost;
    Fixture f;
    UiInputRouter& router=f.registry.Input();
    UiClient peer{&f.registry,f.owner.id};
    MmsUiInputApiV1 input=router.Api(f.owner);
    MmsUiCurveEditApiV1 edit=router.CurveEditApi(f.owner),other=router.CurveEditApi(peer);
    MmsHandle pass=0,region=0,token=0;
    Source source{Header<Source>()};
    unsigned passes=0,denials=0,opened=0,closed=0,writes=0;
    bool current=true,reenter=true;
    Point published{};

    struct Backend final : UiCurveDraft {
        PanelCurveProbe& probe;
        Point candidate{};
        explicit Backend(PanelCurveProbe& p):probe(p){++probe.opened;}
        ~Backend() override {++probe.closed;}
        bool Current() const noexcept override {return probe.current;}
        MmsResult Update(Point p,Point& effective) override {
            CHECK(!probe.f.registry.InCallback());
            effective=candidate=p;
            return MMS_OK;
        }
        void Paint() const noexcept override {}
        MmsResult Commit() override {
            CHECK(probe.router.Completing()&&!GetCapture()&&!probe.f.registry.InCallback());
            ++probe.writes;
            probe.published=candidate;
            return MMS_OK;
        }
    };

    void RejectRead(const MmsUiCurveEditApiV1& api){
        Source marked{Header<Source>()};
        marked.curveRevision=991;
        CHECK(api.readParameters(api.context,&marked)!=MMS_OK&&marked.curveRevision==991);
    }
    void Install(){
        f.owner.inputActive=peer.inputActive=true;
        f.owner.curveEditAllowed=peer.curveEditAllowed=peer.curveParametersAllowed=true;
        router.SetPanelDispatcher([this](HWND host,HWND root,UINT message,WPARAM wp,LPARAM lp){
            return router.Dispatch(host,message,wp,lp,true,root);
        });
        router.SetCurveCommandGate([]{return true;});
        router.SetCurveParameters([this](Source& out,CurveRead){
            if(reenter){reenter=false;RejectRead(edit);}
            out.sceneRevision=11;out.curveRevision=17;
            out.mode=MMS_UI_CURVE_RATE;out.flags=MMS_UI_CURVE_EDITABLE|MMS_UI_CURVE_CONTROLS;
            out.kind=MMS_TIMELINE_CAMERA;out.ownerSlot=out.boneIndex=out.axis=UINT32_MAX;
            out.selectedCount=1;out.xMax=out.yMax=out.endValue=127;
            out.controls[0]={20,20};out.controls[1]={107,107};
            out.weights[0]=out.weights[1]=20./127;
            return MMS_OK;
        },[](const Source&,unsigned,Point p,Point& out){out=p;return MMS_OK;},
        [](const Source&,unsigned,Point,Point){CHECK(false);return MMS_E_FAILED;});
        router.SetParameterDraftFactory([this](const Source& baseline,unsigned grip,std::unique_ptr<UiCurveDraft>& out){
            CHECK(!GetCapture()&&!f.registry.InCallback()&&grip==MMS_UI_CURVE_FIRST);
            CHECK(!std::memcmp(&baseline,&source,sizeof(source)));
            out=std::make_unique<Backend>(*this);
            return MMS_OK;
        },[this]{return end==End::HostBusy&&router.Completing()?MMS_E_BUSY:MMS_OK;});
        ShowWindow(f.host,SW_SHOWNA);SetActiveWindow(f.host);
        auto geometry=f.registry.Catalog().GeometryApi(f.owner);
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
        CHECK(!geometry.resolve(geometry.context,S("example.surfacefailure.panel"),&target));
        CHECK(!geometry.acquire(geometry.context,&target,0,&view));
        CHECK(!geometry.releaseSnapshot(geometry.context,view.handle));
        MmsUiInputRegionV1 area{Header<MmsUiInputRegionV1>(),target,view.geometryRevision,
            0,0,view.widthDip,view.heightDip,this,Pointer};
        CHECK(!input.registerRegion(input.context,&area,&pass));
        CHECK(!input.registerRegion(input.context,&area,&region));
    }
    static MmsResult MMS_CALL Pointer(void* user,const MmsUiPointerEventV1* event,uint32_t* disposition){
        auto& p=*static_cast<PanelCurveProbe*>(user);
        *disposition=event->region==p.pass?MMS_UI_INPUT_PASS:MMS_UI_INPUT_HANDLED;
        return p.OnPointer(*event);
    }
    MmsResult OnPointer(const MmsUiPointerEventV1& e){
        constexpr unsigned first=MMS_UI_CURVE_FIRST;
        if(e.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
        if(e.kind==MMS_UI_POINTER_DOWN){
            if(!f.owner.curveParametersAllowed){
                RejectRead(edit);++denials;
                return MMS_OK;
            }
            CHECK(!input.capturePointer(input.context,e.region));
            MmsHandle marker=991;
            // The previous region read this exact source but returned PASS.
            CHECK(edit.beginDraft(edit.context,e.region,first,&marker)!=MMS_OK&&marker==991);
            RejectRead(other);
            CHECK(!f.registry.WithReadOnlyCallback([&]{RejectRead(edit);return MMS_OK;}));
            CHECK(!edit.readParameters(edit.context,&source));
            if(e.region==pass){++passes;return MMS_OK;}
            CHECK(other.beginDraft(other.context,e.region,first,&marker)!=MMS_OK&&marker==991);
            return edit.beginDraft(edit.context,e.region,first,&token);
        }
        const bool up=e.kind==MMS_UI_POINTER_UP;
        const Point next=up?Point{49,70}:Point{41,62};
        Point actual{-1,-1};
        CHECK(other.previewParameter(other.context,&source,first,&next,&actual)!=MMS_OK&&actual.x==-1);
        CHECK(edit.previewParameter(edit.context,&source,MMS_UI_CURVE_SECOND,&next,&actual)!=MMS_OK&&actual.x==-1);
        CHECK(!edit.previewParameter(edit.context,&source,first,&next,&actual)&&actual.x==next.x&&actual.y==next.y);
        CHECK(!edit.updateDraft(edit.context,token,&next));
        if(!up)return MMS_OK;
        CHECK(!edit.commitDraft(edit.context,token)&&!writes);
        if(end==End::Revoke)f.owner.curveParametersAllowed=false;
        return end==End::CallbackError?MMS_E_FAILED:MMS_OK;
    }
    ~PanelCurveProbe(){router.Retire(f.owner);}
};

void PanelCurveGestures(){
    BOOL interactive=TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_IO,&interactive,sizeof(interactive),nullptr));
    if(interactive)return;
    PanelCurveProbe p;
    p.Install();
    const auto press=[&]{SendMessageW(p.f.factory.child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(170,35));};
    press();
    CHECK(p.denials==2&&!GetCapture()&&!p.router.Active()&&!p.opened&&p.reenter);
    p.f.owner.curveParametersAllowed=true;
    using End=PanelCurveProbe::End;
    for(auto action:{End::CaptureLost,End::Stale,End::CallbackError,End::Revoke,End::HostBusy,End::Submit}){
        p.end=action;p.current=true;
        const auto old=p.token;
        press();
        CHECK(p.token&&p.token!=old&&GetCapture()==p.f.host&&p.router.Active()&&!p.reenter);
        CHECK(p.router.Dispatch(p.f.host,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(175,40),true));
        PanelCurveProbe::Point value{-1,-1};
        CHECK(p.other.readDraft(p.other.context,p.token,&value)!=MMS_OK&&value.x==-1);
        CHECK(!p.edit.readDraft(p.edit.context,p.token,&value)&&value.x==41&&value.y==62&&!p.writes);
        if(action==End::CaptureLost){
            SetCapture(p.f.factory.edit);
            value={-1,-2};
            CHECK(p.edit.readDraft(p.edit.context,p.token,&value)==MMS_E_STALE&&value.x==-1&&value.y==-2);
            CHECK(p.router.Dispatch(p.f.host,WM_CAPTURECHANGED,0,reinterpret_cast<LPARAM>(p.f.factory.edit),true));
            CHECK(GetCapture()==p.f.factory.edit);
            ReleaseCapture();
        }else{
            if(action==End::Stale)p.current=false;
            CHECK(p.router.Dispatch(p.f.host,WM_LBUTTONUP,0,MAKELPARAM(180,45),true));
        }
        p.f.owner.curveParametersAllowed=true;
        CHECK(!GetCapture()&&!p.router.Active()&&p.opened==p.closed);
        MmsResult outcome=MMS_E_BUSY;
        CHECK(!p.edit.readResult(p.edit.context,p.token,&outcome));
        if(action==End::HostBusy)CHECK(outcome==MMS_E_BUSY);
        if(action!=End::Submit)CHECK(outcome!=MMS_OK&&!p.writes);
        else CHECK(outcome==MMS_OK&&p.writes==1&&p.published.x==49&&p.published.y==70);
    }
    CHECK(p.passes==6&&p.opened==6);
    std::printf("PANEL curve: %u passes, %u drafts, %u closed, %u committed\n",p.passes,p.opened,p.closed,p.writes);
}
}
