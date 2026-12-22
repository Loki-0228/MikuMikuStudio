// Two ordinary clients occupy one tab group. Windows owns capture and
// produces the normal focus / visibility notifications on the private desktop.
namespace {
struct Handoff {
    PanelInputProbe probes[2];
    PanelRawInput raw[2];
    Factory peerFactory;
    Fixture f{false};
    UiClient peer{&f.registry,"example.handoff"};
    UiInputRouter& input=f.registry.Input();
    MmsHandle elements[2]{},regions[2]{};
    HWND tabs=nullptr;
    Factory& page(unsigned i){return i?peerFactory:f.factory;}
    UiClient& client(unsigned i){return i?peer:f.owner;}
    explicit Handoff(){
        peer.inputActive=f.owner.inputActive=true;
        auto factory=f.registry.SurfaceApi(peer);
        auto desc=peerFactory.Descriptor();
        desc.id=S("example.handoff.factory");
        MmsHandle surface=0;
        CHECK(!factory.registerSurface(factory.context,&desc,&surface));
        auto panel=f.Panel();
        panel.id=S("example.handoff.panel");panel.ownerPlugin=Text(peer.id);
        panel.label=S("Peer");panel.surfaceId=desc.id;
        auto ui=f.registry.Api(peer);
        elements[0]=f.panel;
        CHECK(!ui.registerElement(ui.context,&panel,&elements[1]));
        for(unsigned i:{0u,1u}){
            probes[i].api=input.Api(client(i));
            page(i).onCreate=[&,i](HWND root){
                CHECK(SetWindowSubclass(root,PanelRawInput::Observe,1,reinterpret_cast<DWORD_PTR>(&raw[i])));
            };
        }
        input.SetPanelDispatcher([&](HWND h,HWND p,UINT m,WPARAM w,LPARAM l){return input.Dispatch(h,m,w,l,true,p);});
        f.native=std::make_unique<NativeUi>(f.registry,f.host,Log{});
        f.Refresh();f.Layout();
        ShowWindow(f.host,SW_SHOWNA);SetActiveWindow(f.host);
        EnumChildWindows(f.host,[](HWND w,LPARAM p)->BOOL{
            wchar_t type[80]{};
            GetClassNameW(w,type,80);
            if(!std::wcscmp(type,WC_TABCONTROLW))*reinterpret_cast<HWND*>(p)=w;
            return TRUE;
        },reinterpret_cast<LPARAM>(&tabs));
        CHECK(tabs&&TabCtrl_GetItemCount(tabs)==2);
        if(!tabs)throw std::runtime_error("tabs");
        Select(1);Select(0);
        CHECK(f.registry.GeometryReady()&&page(0).Visible()&&!page(1).Visible());
    }
    ~Handoff(){
        f.changed={};
        for(unsigned i:{0u,1u})page(i).beforeShow={};
        f.native.reset();f.registry.Retire(peer);
    }
    int Index(unsigned i){
        for(int n=0;n<2;++n){
            TCITEMW item{};item.mask=TCIF_PARAM;
            CHECK(SendMessageW(tabs,TCM_GETITEMW,n,reinterpret_cast<LPARAM>(&item)));
            if(MmsHandle(item.lParam)==elements[i])return n;
        }
        throw std::runtime_error("missing panel");
    }
    void Select(unsigned i){
        TabCtrl_SetCurSel(tabs,Index(i));
        NMHDR notification{tabs,static_cast<UINT_PTR>(GetDlgCtrlID(tabs)),TCN_SELCHANGE};
        SendMessageW(GetParent(tabs),WM_NOTIFY,notification.idFrom,reinterpret_cast<LPARAM>(&notification));
    }
    void Bind(unsigned i){
        auto geometry=f.registry.Catalog().GeometryApi(client(i));
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
        CHECK(!geometry.resolve(geometry.context,S(i?"example.handoff.panel":"example.surfacefailure.panel"),&target));
        CHECK(!geometry.acquire(geometry.context,&target,0,&view));
        CHECK(!geometry.releaseSnapshot(geometry.context,view.handle));
        auto area=probes[i].Area(view);
        auto& api=probes[i].api;
        if(regions[i])CHECK(!api.updateRegion(api.context,regions[i],&area));
        else CHECK(!api.registerRegion(api.context,&area,&regions[i]));
    }
    void Send(unsigned i,UINT msg){
        SendMessageW(page(i).child,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(170,35));
    }
    void Press(unsigned i){
        Bind(i);Send(i,WM_LBUTTONDOWN);
        CHECK(input.Active()&&GetCapture()==f.host&&probes[i].last.kind==MMS_UI_POINTER_DOWN);
    }
    void CheckActive(unsigned i){
        CHECK(page(i).Visible()&&!page(1-i).Visible()&&TabCtrl_GetCurSel(tabs)==Index(i));
    }
    static LRESULT CALLBACK SelectOnRelease(HWND host,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
        if(msg==WM_CAPTURECHANGED){
            auto& h=*reinterpret_cast<Handoff*>(data);
            RemoveWindowSubclass(host,SelectOnRelease,id);
            CHECK(h.input.Busy());
            h.Select(1);
            CHECK(!h.page(1).Visible());
        }
        return DefSubclassProc(host,msg,wp,lp);
    }
};
void PanelHandoff(){
    BOOL interactive=TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_IO,&interactive,sizeof(interactive),nullptr));
    if(interactive)return;
    for(unsigned from:{0u,1u}){
        const unsigned to=1-from;
        Handoff h;
        if(from)h.Select(from);
        bool ready=false;
        h.page(to).beforeShow=[&]{
            ready=!GetCapture()&&!h.input.Active()&&h.probes[from].last.kind==MMS_UI_POINTER_CANCEL;
        };
        h.Press(from);
        h.Select(to);
        CHECK(ready&&!GetCapture()&&!h.input.Active());
        CHECK(h.probes[from].calls==2&&h.probes[from].last.kind==MMS_UI_POINTER_CANCEL);
        h.CheckActive(to);
        h.Send(to,WM_MOUSEMOVE);h.Send(to,WM_LBUTTONUP);
        CHECK(!h.raw[to].ups&&!h.raw[to].drags&&!h.probes[to].calls);
        h.Send(to,WM_LBUTTONDOWN);h.Send(to,WM_LBUTTONUP);
        CHECK(h.raw[to].downs==1&&h.raw[to].ups==1);
        h.Press(to);
        CHECK(h.input.Dispatch(h.f.host,WM_LBUTTONUP,0,MAKELPARAM(180,40),true));
        CHECK(!GetCapture()&&h.probes[to].last.kind==MMS_UI_POINTER_UP&&h.probes[from].calls==2);
    }
    for(unsigned from:{0u,1u})for(auto fault:{Fault::ThrowBefore,Fault::Ignore,Fault::ThrowAfter}){
        Handoff h;
        const unsigned to=1-from;
        if(from)h.Select(from);
        h.Press(from);
        const auto focuses=h.page(to).focuses;
        h.page(from).hide=fault;
        h.Select(to);
        CHECK(!GetCapture()&&!h.input.Active()&&h.probes[from].last.kind==MMS_UI_POINTER_CANCEL);
        CHECK(h.page(to).focuses==focuses&&!h.page(to).Visible());
        h.CheckActive(from);
        h.page(from).hide=Fault::None;
        h.f.Refresh();h.f.Layout();h.CheckActive(from);
        h.Select(to);h.CheckActive(to);
        h.Press(to);
    }
    for(auto bad:{Fault::ThrowBefore,Fault::Ignore,Fault::ThrowAfter,Fault::None}){
        Handoff h;
        const auto source=h.page(0).child;
        const auto calls=h.page(1).focuses;
        SetFocus(h.page(0).edit);
        CHECK(GetFocus()==h.page(0).edit);
        h.page(1).show=bad;
        if(bad==Fault::None)h.page(1).focusResult=MMS_E_FAILED;
        h.Select(1);
        h.CheckActive(0);
        CHECK(h.page(1).focuses==calls+unsigned(bad==Fault::None));
        CHECK(h.f.registry.GeometryReady()&&h.page(0).child==source&&!h.page(0).destroys);
        CHECK(!IsChild(h.page(1).child,GetFocus())&&GetFocus()!=h.page(1).child);
        wchar_t text[64]{};
        GetWindowTextW(h.page(0).edit,text,64);
        CHECK(!std::wcscmp(text,L"Unsubmitted surface text"));
        h.page(1).show=Fault::None;h.page(1).focusResult=MMS_OK;
        SetFocus(h.page(0).edit);h.Select(1);
        h.CheckActive(1);
        CHECK(GetFocus()!=source&&!IsChild(source,GetFocus()));
    }
    {
        Handoff h;
        h.Press(0);
        const auto seen=h.page(1).focuses;
        CHECK(SetWindowSubclass(h.f.host,Handoff::SelectOnRelease,1,reinterpret_cast<DWORD_PTR>(&h)));
        CHECK(h.input.Dispatch(h.f.host,WM_LBUTTONUP,0,MAKELPARAM(170,30),true));
        CHECK(!h.input.Active()&&!GetCapture()&&h.probes[0].last.kind==MMS_UI_POINTER_CANCEL);
        h.f.Refresh();h.f.Layout();
        h.CheckActive(0);
        CHECK(h.page(1).focuses==seen);
    }
    {
        Handoff h;
        h.Press(0);
        bool replaced=false;
        const auto calls=h.peerFactory.focuses;
        h.f.changed=[&]{
            if(replaced||h.f.registry.InCallback())return;
            replaced=true;
            auto api=h.f.registry.Api(h.peer);
            const auto stored=h.f.registry.elements.at("example.handoff.panel");
            CHECK(!api.updateElement(api.context,h.elements[1],&stored.desc));
        };
        h.Select(1);
        CHECK(replaced&&!h.input.Active()&&!GetCapture());
        h.f.Refresh();h.f.Layout();h.CheckActive(0);
        CHECK(h.peerFactory.focuses==calls&&h.peerFactory.destroys==1);
        h.Select(1);h.CheckActive(1);
        CHECK(h.peerFactory.creates==2&&h.peerFactory.focuses==calls+1);
    }
    {
        Handoff h;
        h.Press(0);
        UiClient alias{&h.f.registry,h.f.owner.id};
        auto api=h.f.registry.Api(alias);
        auto& q=h.f.queue;
        RefreshClient client{&q, alias.id, &alias};
        CHECK(!q.PropertyRefresh().BindClient(h.f.refreshClient,h.f.owner));
        CHECK(!q.PropertyRefresh().BindClient(client,alias));
        const auto peer=q.Api(client);
        MmsUiRefreshTargetV1 target{Header<MmsUiRefreshTargetV1>()};
        CHECK(!h.f.refresh.getTarget(h.f.refresh.context,h.f.panel,&target)&&target.ready);
        MmsUiRefreshTargetV1 denied{Header<MmsUiRefreshTargetV1>()};
        denied.geometryRevision=73;
        CHECK(peer.getTarget(peer.context,h.f.panel,&denied)==MMS_E_ARGUMENT&&denied.geometryRevision==73);
        MmsUiRefreshRequestV1 request{Header<MmsUiRefreshRequestV1>()};
        request.target=target.target;request.expectedGeometryRevision=target.geometryRevision;
        request.kinds=MMS_UI_REFRESH_REPAINT;request.scope=MMS_UI_REFRESH_SELF;
        request.dirtyRects={nullptr,0,sizeof(MmsUiDirtyRectV1),1};
        MmsHandle ticket=193;
        MmsResult result=MMS_E_FAILED;
        std::thread wrong([&]{result=peer.request(peer.context,&request,&ticket);});
        wrong.join();
        CHECK(result==MMS_E_ARGUMENT&&ticket==193);
        q.Retire(client);
        ticket=0;
        std::thread right([&]{result=h.f.refresh.request(h.f.refresh.context,&request,&ticket);});
        right.join();
        CHECK(result==MMS_OK&&ticket);
        CHECK(!h.f.refresh.cancel(h.f.refresh.context,ticket));
        CHECK(!h.f.refresh.release(h.f.refresh.context,ticket));
        CHECK(api.unregisterItem(api.context,h.f.panel)==MMS_E_ARGUMENT);
        h.f.registry.Retire(alias);
        CHECK(h.input.Active()&&GetCapture()==h.f.host&&h.f.factory.destroys==0);
        CHECK(h.input.Dispatch(h.f.host,WM_LBUTTONUP,0,MAKELPARAM(180,35),true));
        CHECK(h.probes[0].last.kind==MMS_UI_POINTER_UP);
    }
    std::puts("PANEL handoff: two owners, both orders, late release, remount, failed hide, show, focus and retry");
}
}
