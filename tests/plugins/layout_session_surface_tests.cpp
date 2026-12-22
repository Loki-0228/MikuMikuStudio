// Real native hosts and registered surface factories. Only pointer checks
// on a non-input desktop show the test host.
#include "../../src/plugins/native_ui.hpp"
#include "../../src/plugins/ui_property_refresh.hpp"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "../../src/plugins/ui_gesture_source.hpp"
#include "../../src/plugins/manager.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include <cmath>
#include <cstring>
namespace mikumikustudio { bool D3D12NativeAvailable() { return false; } }
#endif
#include <commctrl.h>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace mikumikustudio::plugins;
namespace {
unsigned checks=0,failures=0;
#define CHECK(x) do { ++checks; if(!(x)){++failures;std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);} } while(false)
MmsString S(const char* text){return {text,std::strlen(text)};}
enum class Fault {None,ThrowBefore,ThrowAfter,Ignore,Reveal};
struct Factory {
    HWND child=nullptr,edit=nullptr;
    unsigned creates=0,destroys=0,resizes=0,shows=0;
    bool failCreate=false;
    MmsResult createError=MMS_E_FAILED;
    Fault resize=Fault::None,hide=Fault::None,show=Fault::None;
    std::string calls;
    std::function<void(HWND)> onCreate;
    std::function<void()> beforeShow;
    unsigned focuses=0;
    MmsResult focusResult=MMS_OK;
    MmsUiSurfaceDescV1 Descriptor(){
        MmsUiSurfaceDescV1 desc{};desc.h=Header<MmsUiSurfaceDescV1>();desc.id=S("example.surfacefailure.factory");desc.context=this;
        desc.minimumWidth=20;desc.minimumHeight=20;desc.preferredWidth=160;desc.preferredHeight=80;
        desc.createView=[](void* p,const MmsUiMountV1* mount,void** out,uintptr_t* native)->MmsResult{
            auto& f=*static_cast<Factory*>(p);++f.creates;*out=nullptr;*native=0;
            if(f.failCreate)return f.createError;
            f.child=CreateWindowExW(WS_EX_CONTROLPARENT,L"STATIC",L"Failure recovery surface",WS_CHILD|SS_NOTIFY,
                mount->bounds.x,mount->bounds.y,mount->bounds.width,mount->bounds.height,
                reinterpret_cast<HWND>(mount->parentWindow),nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!f.child)return MMS_E_FAILED;
            f.edit=CreateWindowExW(0,L"EDIT",L"Unsubmitted surface text",WS_CHILD|WS_VISIBLE,
                2,2,130,22,f.child,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!f.edit){DestroyWindow(f.child);f.child=nullptr;return MMS_E_FAILED;}
            if(f.onCreate)f.onCreate(f.child);
            *out=&f;*native=reinterpret_cast<uintptr_t>(f.child);return MMS_OK;
        };
        desc.resizeView=[](void* p,const MmsUiRectV1* rect,uint32_t){
            auto& f=*static_cast<Factory*>(p);++f.resizes;f.calls+='R';
            if(f.resize==Fault::ThrowBefore)throw std::runtime_error("resize before mutation");
            if(f.resize!=Fault::Ignore)CHECK(MoveWindow(f.child,rect->x,rect->y,rect->width,rect->height,FALSE));
            if(f.resize==Fault::Reveal)ShowWindow(f.child,SW_SHOWNA);
            if(f.resize==Fault::ThrowAfter)throw std::runtime_error("resize after mutation");
        };
        desc.showView=[](void* p,uint32_t visible){
            auto& f=*static_cast<Factory*>(p);++f.shows;f.calls+=visible?'S':'H';
            const auto mode=visible?f.show:f.hide;
            if(mode==Fault::ThrowBefore)throw std::runtime_error("visibility before mutation");
            if(visible&&f.beforeShow)f.beforeShow();
            if(mode!=Fault::Ignore)ShowWindow(f.child,visible?SW_SHOWNA:SW_HIDE);
            if(mode==Fault::ThrowAfter)throw std::runtime_error("visibility after mutation");
        };
        desc.focusView=[](void* p)->MmsResult{auto& f=*static_cast<Factory*>(p);++f.focuses;return f.focusResult;};
        desc.destroyView=[](void* p){auto& f=*static_cast<Factory*>(p);++f.destroys;DestroyWindow(f.child);f.child=f.edit=nullptr;};
        return desc;
    }
    bool Visible()const{return child&&(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE)!=0;}
};
struct Fixture {
    std::function<void()> changed;
    UiRegistry registry{[this]{if(changed)changed();}};
    UiClient owner{&registry,"example.surfacefailure"};
    UiRefreshQueue& queue=registry.Refresh();RefreshClient refreshClient{&queue, owner.id, &owner};
    MmsUiApiV1 ui=registry.Api(owner);MmsUiSurfaceApiV1 surfaces=registry.SurfaceApi(owner);
    MmsUiRefreshApiV1 refresh=queue.Api(refreshClient);
    Factory factory;
    HWND host=nullptr;
    MmsHandle surface=0,panel=0;
    std::unique_ptr<NativeUi> native;
    MmsUiElementV1 Panel(){
        MmsUiElementV1 element{};element.h=Header<MmsUiElementV1>();element.id=S("example.surfacefailure.panel");
        element.ownerPlugin=Text(owner.id);element.parentId=S("mms.workspace.tabs.extensions");element.label=S("Surface recovery");
        element.surfaceId=S("example.surfacefailure.factory");element.kind=MMS_UI_PANEL;element.capabilities=MMS_UI_HIDE|MMS_UI_RESIZE|MMS_UI_LAYOUT;
        return element;
    }
    explicit Fixture(bool mount=true,bool failCreate=false){
        host=CreateWindowExW(0,L"STATIC",L"MMS surface contract hidden host",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            0,0,800,600,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);CHECK(host!=nullptr);
        auto desc=factory.Descriptor();factory.failCreate=failCreate;
        CHECK(surfaces.registerSurface(surfaces.context,&desc,&surface)==MMS_OK);
        auto element=Panel();
        CHECK(ui.registerElement(ui.context,&element,&panel)==MMS_OK);
        if(mount){native=std::make_unique<NativeUi>(registry,host,Log{});native->Refresh();native->Layout(0,400,260,true);}
    }
    ~Fixture(){native.reset();queue.Retire(refreshClient);registry.Retire(owner);if(host)DestroyWindow(host);}
    UiRegistry::SurfacePresentation View(){UiRegistry::SurfacePresentation view;CHECK(registry.ExistingSurface("example.surfacefailure.panel",view));return view;}
    void Identity(const UiRegistry::SurfacePresentation& before){const auto now=View();CHECK(now.window==before.window&&now.instance==before.instance&&factory.creates==1&&!factory.destroys);
        wchar_t text[80]{};GetWindowTextW(factory.edit,text,80);CHECK(std::wstring(text)==L"Unsubmitted surface text");CHECK(!IsWindowVisible(host));}
    void Ready(bool expected){CHECK(registry.GeometryReady()==expected);MmsUiRefreshTargetV1 target{};target.h=Header<MmsUiRefreshTargetV1>();
        const auto result=refresh.getTarget(refresh.context,panel,&target);
        if(!expected){
            // Direct ShowSurface has no NativeUi publication. A mounted view
            // retains its published identity, but is suspended, not removed.
            if(!native)CHECK(result==MMS_E_NOT_READY);
            else CHECK(result==MMS_OK&&!target.ready);
        }}
    void Persist(bool visible){MmsHandle tx=0;CHECK(ui.beginLayout(ui.context,registry.Revision(),&tx)==MMS_OK);
        MmsLayoutOpV1 op{};op.h=Header<MmsLayoutOpV1>();op.elementId=S("example.surfacefailure.panel");
        op.expectedGeneration=registry.elements.at("example.surfacefailure.panel").desc.generation;op.operation=MMS_LAYOUT_VISIBLE;op.value.visible=visible;
        CHECK(ui.applyLayout(ui.context,tx,&op)==MMS_OK&&ui.commitLayout(ui.context,tx)==MMS_OK);}
    void Size(float width,float height){MmsHandle tx=0;CHECK(ui.beginLayout(ui.context,registry.Revision(),&tx)==MMS_OK);
        MmsLayoutOpV1 op{};op.h=Header<MmsLayoutOpV1>();op.elementId=S("example.surfacefailure.panel");
        op.expectedGeneration=registry.elements.at("example.surfacefailure.panel").desc.generation;op.operation=MMS_LAYOUT_SIZE;op.value.size={width,height};
        CHECK(ui.applyLayout(ui.context,tx,&op)==MMS_OK&&ui.commitLayout(ui.context,tx)==MMS_OK);}
    void Refresh(){native->Refresh();}
    void Layout(){native->Layout(0,400,260,true);}
    void Recover(){factory.resize=factory.hide=factory.show=Fault::None;Refresh();Layout();Ready(true);}
};
void HiddenResizeOrdering(){
    Fixture f(false);MmsUiRectV1 initial{0,0,160,80},changed{2,3,240,120};
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,initial,96,true)==MMS_OK);
    const auto identity=f.View();f.factory.calls.clear();f.factory.resize=Fault::ThrowBefore;
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,changed,144,false)==MMS_E_FAILED);
    CHECK(f.factory.calls=="HR"&&!f.factory.Visible()&&!f.View().visible);f.Identity(identity);f.Ready(false);
    f.factory.resize=Fault::None;
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,changed,144,false)==MMS_OK);
    CHECK(!f.factory.Visible()&&f.View().dpi==144&&f.View().bounds.width==240);f.Identity(identity);
    changed.width=260;f.factory.resize=Fault::Reveal;
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,changed,144,false)==MMS_E_FAILED);
    CHECK(f.factory.Visible());f.Ready(false); // A violating callback is reported, never silently treated as hidden.
    f.factory.resize=Fault::None;
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,changed,144,false)==MMS_OK&&!f.factory.Visible());
    CHECK(f.registry.ShowSurface("example.surfacefailure.panel",f.host,changed,144,true)==MMS_OK&&f.factory.Visible());f.Identity(identity);
}
void NativeVisibilityFailures(){
    for(const auto mode:{Fault::ThrowBefore,Fault::ThrowAfter,Fault::Ignore}){
        Fixture f;const auto identity=f.View();f.Ready(true);CHECK(f.factory.Visible());
        f.factory.hide=mode;f.Persist(false);f.Refresh();f.Ready(false);
        CHECK(f.factory.Visible()==(mode!=Fault::ThrowAfter));f.Identity(identity);
        f.Layout();f.Ready(false);f.Identity(identity);
        f.Recover();CHECK(!f.factory.Visible()&&!f.View().visible);f.Identity(identity);
        f.factory.show=mode;f.Persist(true);f.Refresh();f.Ready(false);
        CHECK(f.factory.Visible()==(mode==Fault::ThrowAfter));f.Identity(identity);
        f.Layout();f.Ready(false);f.Recover();CHECK(f.factory.Visible()&&f.View().visible);f.Identity(identity);
    }
}
void NativeResizeFailures(){
    for(const auto mode:{Fault::ThrowBefore,Fault::ThrowAfter,Fault::Ignore}){
        Fixture f;const auto identity=f.View();f.factory.resize=mode;f.Size(550,140);
        f.Refresh();f.Ready(false);f.Identity(identity);
        f.Layout();f.Ready(false);f.Identity(identity);
        f.Recover();CHECK(f.View().bounds.width>=550&&f.factory.Visible());f.Identity(identity);
    }
}
void FocusLeavesCollapsedWorkspace(){
    Fixture f;
    const auto before=f.View();
    SetFocus(f.factory.edit);
    CHECK(GetFocus()==f.factory.edit);
    f.native->Layout(0,400,0,true);
    CHECK(!f.View().visible&&GetFocus()==f.host);
    f.Layout();
    CHECK(f.View().visible&&GetFocus()==f.host);
    f.Identity(before);
}
void InitialFailurePlaceholder(){
    Fixture f(true,true);CHECK(f.factory.creates>0&&!f.factory.child&&!f.factory.destroys);
    // The established first-create error placeholder remains a valid ordinary
    // workspace layout. It does not claim a successful surface presentation.
    CHECK(f.registry.GeometryReady());
    f.factory.createError=MMS_E_STALE;f.Refresh();f.Layout();
    CHECK(f.registry.GeometryReady());UiRegistry::SurfacePresentation absent;
    CHECK(!f.registry.ExistingSurface("example.surfacefailure.panel",absent));
    MmsUiRefreshTargetV1 target{};target.h=Header<MmsUiRefreshTargetV1>();
    CHECK(f.refresh.getTarget(f.refresh.context,f.panel,&target)!=MMS_OK);
    f.factory.failCreate=false;f.Refresh();f.Layout();CHECK(f.registry.GeometryReady()&&f.factory.Visible());
    const auto creates=f.factory.creates;const auto view=f.View();f.Refresh();f.Layout();
    CHECK(f.factory.creates==creates&&f.View().instance==view.instance&&!f.factory.destroys);
}
}
// A mounted surface has a readable geometry lease. A different plugin
// cannot intercept pointer events there by copying its target and revision.
struct PanelInputProbe {
    MmsUiInputApiV1 api{};
    MmsUiPointerEventV1 last{};
    unsigned calls=0;
    bool pass=false,capture=true,focus=true;
    HWND destroyOnMove=nullptr;
    static MmsResult MMS_CALL Pointer(void* user,const MmsUiPointerEventV1* event,uint32_t* disposition){
        auto& self=*static_cast<PanelInputProbe*>(user);
        self.last=*event;++self.calls;
        *disposition=self.pass?MMS_UI_INPUT_PASS:MMS_UI_INPUT_HANDLED;
        if(event->kind==MMS_UI_POINTER_MOVE&&self.destroyOnMove)CHECK(DestroyWindow(self.destroyOnMove));
        if(event->kind!=MMS_UI_POINTER_DOWN||!self.capture)return MMS_OK;
        if(self.focus)if(auto r=self.api.requestFocus(self.api.context,event->region))return r;
        return self.api.capturePointer(self.api.context,event->region);
    }
    MmsUiInputRegionV1 Area(const MmsUiGeometrySnapshotV1& view){
        return {Header<MmsUiInputRegionV1>(),view.target,view.geometryRevision,0,0,
                view.widthDip,view.heightDip,this,Pointer};
    }
};

struct PanelRawInput {
    unsigned downs=0,ups=0,wheels=0,hWheels=0,drags=0;
    static LRESULT CALLBACK Observe(HWND window,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
        auto& counts=*reinterpret_cast<PanelRawInput*>(data);
        if(msg==WM_LBUTTONDOWN||msg==WM_LBUTTONDBLCLK)++counts.downs;
        if(msg==WM_LBUTTONUP)++counts.ups;
        if(msg==WM_MOUSEMOVE&&(wp&MK_LBUTTON))++counts.drags;
        if(msg==WM_MOUSEWHEEL){++counts.wheels;return 0;}
        if(msg==WM_MOUSEHWHEEL){++counts.hWheels;return 0;}
        if(msg==WM_NCDESTROY)RemoveWindowSubclass(window,Observe,id);
        return DefSubclassProc(window,msg,wp,lp);
    }
};

static void PanelInputLifetime(){
    BOOL interactive=TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_IO,&interactive,sizeof(interactive),nullptr));
    if(interactive)return;
    PanelRawInput raw;
    PanelInputProbe probe;
    Fixture f(false);
    f.factory.onCreate=[&](HWND root){
        CHECK(SetWindowSubclass(root,PanelRawInput::Observe,1,reinterpret_cast<DWORD_PTR>(&raw)));
    };
    f.native=std::make_unique<NativeUi>(f.registry,f.host,Log{});
    f.Refresh();f.Layout();
    auto& input=f.registry.Input();
    input.SetPanelDispatcher([&](HWND h,HWND p,UINT m,WPARAM w,LPARAM l){return input.Dispatch(h,m,w,l,true,p);});
    f.owner.inputActive=true;
    auto geometry=f.registry.Catalog().GeometryApi(f.owner);
    auto& api=probe.api;api=input.Api(f.owner);
    ShowWindow(f.host,SW_SHOWNA);SetActiveWindow(f.host);
    const auto root=f.factory.child;
    MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
    MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
    CHECK(!geometry.resolve(geometry.context,S("example.surfacefailure.panel"),&target));
    CHECK(!geometry.acquire(geometry.context,&target,0,&view));
    CHECK(!geometry.releaseSnapshot(geometry.context,view.handle));
    auto area=probe.Area(view);
    MmsHandle a=0,b=0;
    CHECK(!api.registerRegion(api.context,&area,&a));
    const auto click=[&](UINT msg){SendMessageW(root,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(170,35));};
    probe.pass=true;
    click(WM_LBUTTONDOWN);click(WM_LBUTTONUP);
    CHECK(raw.downs==1&&raw.ups==1&&probe.calls==1&&!GetCapture()&&!input.Active());
    probe.pass=false;probe.capture=false;
    click(WM_LBUTTONDBLCLK);click(WM_LBUTTONUP);
    CHECK(raw.downs==1&&raw.ups==1&&probe.calls==2&&!input.Active()&&!GetCapture()&&
          (probe.last.modifiers&MMS_UI_POINTER_DOUBLE));
    CHECK(!api.registerRegion(api.context,&area,&b)&&!api.unregisterRegion(api.context,a));
    probe.capture=true;
    probe.focus=false;
    SetFocus(root);
    // A custom slider can leave the keyboard focus on its root while the
    // host owns capture. The raw wheel handler must not edit it mid-drag.
    POINT point{170,35};
    CHECK(ClientToScreen(root,&point));
    const auto checkWheels=[&](bool dragging){
        const auto vertical=raw.wheels,horizontal=raw.hWheels,calls=probe.calls;
        for(int delta:{-WHEEL_DELTA,WHEEL_DELTA}){
            const auto wp=MAKEWPARAM(dragging?MK_LBUTTON:0,static_cast<WORD>(delta));
            SendMessageW(root,WM_MOUSEWHEEL,wp,MAKELPARAM(point.x,point.y));
            SendMessageW(root,WM_MOUSEHWHEEL,wp,MAKELPARAM(point.x,point.y));
        }
        CHECK(raw.wheels-vertical==(dragging?0u:2u));
        CHECK(raw.hWheels-horizontal==(dragging?0u:2u));
        CHECK(probe.calls==calls&&GetFocus()==root&&input.Active()==dragging&&
              GetCapture()==(dragging?f.host:nullptr));
    };
    checkWheels(false);
    click(WM_LBUTTONDOWN);
    CHECK(GetFocus()==root&&GetCapture()==f.host&&input.Active());
    checkWheels(true);
    SetFocus(f.host);
    CHECK(!GetCapture()&&!input.Active()&&probe.last.kind==MMS_UI_POINTER_CANCEL&&
          probe.last.cancelReason==MMS_UI_CANCEL_FOCUS);
    click(WM_LBUTTONUP);
    probe.focus=true;
    SetFocus(root);
    checkWheels(false);
    click(WM_LBUTTONDOWN);
    CHECK(GetFocus()==f.host&&GetCapture()==f.host&&probe.last.region==b);
    SetCapture(f.factory.edit);
    CHECK(input.Dispatch(f.host,WM_CAPTURECHANGED,0,reinterpret_cast<LPARAM>(f.factory.edit),true));
    CHECK(GetCapture()==f.factory.edit&&!input.Active()&&probe.last.kind==MMS_UI_POINTER_CANCEL&&
          probe.last.cancelReason==MMS_UI_CANCEL_CAPTURE);
    ReleaseCapture();
    click(WM_LBUTTONUP);
    click(WM_LBUTTONDOWN);
    CHECK(GetCapture()==f.host&&input.Active());
    probe.destroyOnMove=root;
    const auto calls=probe.calls;
    CHECK(input.Dispatch(f.host,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(180,45),true));
    CHECK(!IsWindow(root)&&!GetCapture()&&!input.Active()&&probe.calls==calls+2&&probe.last.kind==MMS_UI_POINTER_CANCEL);
    MmsUiGeometrySnapshotV1 stale{Header<MmsUiGeometrySnapshotV1>()};
    const auto read=geometry.acquire(geometry.context,&target,0,&stale);
    CHECK(read==MMS_E_NOT_READY||read==MMS_E_STALE);
    if(!read)geometry.releaseSnapshot(geometry.context,stale.handle);
    CHECK(api.updateRegion(api.context,b,&area)!=MMS_OK);
    f.Refresh();f.Layout();
    MmsUiTargetRefV1 rebuilt{Header<MmsUiTargetRefV1>()};
    CHECK(!geometry.resolve(geometry.context,S("example.surfacefailure.panel"),&rebuilt));
    CHECK(f.factory.creates==2&&f.factory.destroys==1&&rebuilt.instanceGeneration!=target.instanceGeneration);
    MmsUiGeometrySnapshotV1 fresh{Header<MmsUiGeometrySnapshotV1>()};
    CHECK(!geometry.acquire(geometry.context,&rebuilt,0,&fresh));
    CHECK(!geometry.releaseSnapshot(geometry.context,fresh.handle));
    // A replacement can receive the tail of the old gesture before it has
    // registered any regions. It must still receive its own first raw click.
    const auto tail=[&](UINT msg){SendMessageW(f.factory.child,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(170,35));};
    const auto rawUps=raw.ups,rawDowns=raw.downs;
    tail(WM_MOUSEMOVE);tail(WM_LBUTTONUP);
    CHECK(!raw.drags&&raw.ups==rawUps&&probe.calls==calls+2);
    tail(WM_LBUTTONDOWN);tail(WM_LBUTTONUP);
    CHECK(raw.downs==rawDowns+1&&raw.ups==rawUps+1&&probe.calls==calls+2);
    area=probe.Area(fresh);
    CHECK(!api.updateRegion(api.context,b,&area));
    SendMessageW(f.factory.child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(170,35));
    CHECK(GetCapture()==f.host&&input.Active()&&probe.last.region==b);
    const auto newPress=probe.calls;
    tail(WM_MOUSEMOVE);tail(WM_LBUTTONUP);
    CHECK(!raw.drags&&raw.ups==rawUps+1&&probe.calls==newPress&&GetCapture()==f.host&&input.Active());
    CHECK(input.Dispatch(f.host,WM_LBUTTONUP,0,MAKELPARAM(180,35),true));
    CHECK(probe.last.kind==MMS_UI_POINTER_UP&&!GetCapture()&&!input.Active());
    tail(WM_LBUTTONDOWN);
    CHECK(GetCapture()==f.host&&input.Active()&&probe.last.region==b);
    const auto beforeStop=probe.calls;
    f.owner.stopping=true;
    f.registry.Retire(f.owner);
    CHECK(!GetCapture()&&!input.Active()&&probe.calls==beforeStop&&f.factory.destroys==2);
    CHECK(api.unregisterRegion(api.context,b)==MMS_E_NOT_FOUND);
    std::printf("PANEL lifetime: pass-through, no capture, focus, transfer, destroy, retire, read=%d creates=%u\n",read,f.factory.creates);
}

static void ShiftBack(HWND window){
    RECT r{};
    CHECK(GetWindowRect(window,&r));
    MapWindowPoints(nullptr,GetParent(window),reinterpret_cast<POINT*>(&r),2);
    for(int offset:{-28,0})
        CHECK(SetWindowPos(window,nullptr,r.left+offset,r.top,0,0,SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE));
}

static LRESULT CALLBACK OwnPosition(HWND root,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(msg==WM_WINDOWPOSCHANGED)return 0;
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(root,OwnPosition,id);
    return DefSubclassProc(root,msg,wp,lp);
}

static void PanelReflow(){
    BOOL interactive=TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_IO,&interactive,sizeof(interactive),nullptr));
    if(interactive)return;
    PanelInputProbe probe;
    Fixture f(false);
    f.factory.onCreate=[](HWND h){CHECK(SetWindowSubclass(h,OwnPosition,1,0));};
    f.native=std::make_unique<NativeUi>(f.registry,f.host,Log{});
    auto& input=f.registry.Input();
    input.SetPanelDispatcher([&](HWND h,HWND p,UINT m,WPARAM w,LPARAM l){return input.Dispatch(h,m,w,l,true,p);});
    f.owner.inputActive=true;
    ShowWindow(f.host,SW_SHOWNA);SetActiveWindow(f.host);
    auto geometry=f.registry.Catalog().GeometryApi(f.owner);
    auto& api=probe.api;api=input.Api(f.owner);
    f.Size(640,160);f.Refresh();f.Layout();
    const auto root=f.factory.child,body=GetParent(root),workspace=GetParent(body);
    const auto down=[&]{SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(170,35));};
    MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
    CHECK(!geometry.resolve(geometry.context,S("example.surfacefailure.panel"),&target));
    const auto snapshot=[&]{
        MmsUiGeometrySnapshotV1 g{Header<MmsUiGeometrySnapshotV1>()};
        CHECK(!geometry.acquire(geometry.context,&target,0,&g));
        CHECK(!geometry.releaseSnapshot(geometry.context,g.handle));
        return g;
    };
    auto area=probe.Area(snapshot());
    MmsHandle handle=0;
    CHECK(!api.registerRegion(api.context,&area,&handle));
    const auto retire=[&](auto ref,uint64_t rev){
        return api.invalidatePanelMapping(api.context,&ref,rev);
    };
    auto wrong=target;++wrong.projectEpoch;
    CHECK(retire(wrong,area.geometryRevision)==MMS_E_STALE);
    wrong=target;++wrong.instanceGeneration;
    CHECK(retire(wrong,area.geometryRevision)==MMS_E_STALE);
    CHECK(retire(target,0)==MMS_E_ARGUMENT&&retire(target,area.geometryRevision+1)==MMS_E_STALE);
    CHECK(f.registry.WithReadOnlyCallback([&]{return retire(target,area.geometryRevision);})==MMS_E_BUSY);
    f.Layout();
    CHECK(snapshot().geometryRevision==area.geometryRevision);
    MmsHandle other=0;
    CHECK(!api.registerRegion(api.context,&area,&other));
    down();CHECK(GetCapture()==f.host&&input.Active());
    CHECK(!retire(target,area.geometryRevision));
    CHECK(!GetCapture()&&!input.Active()&&probe.last.kind==MMS_UI_POINTER_CANCEL&&
          probe.last.cancelReason==MMS_UI_CANCEL_STALE);
    CHECK(retire(target,area.geometryRevision)==MMS_E_STALE);
    const auto calls=probe.calls;
    down();CHECK(probe.calls==calls&&!GetCapture());
    const auto mapping=snapshot();
    f.Layout();
    CHECK(mapping.geometryRevision!=area.geometryRevision&&snapshot().geometryRevision==mapping.geometryRevision);
    area=probe.Area(mapping);
    CHECK(!api.updateRegion(api.context,other,&area));
    down();CHECK(probe.last.region==other&&GetCapture()==f.host);
    CHECK(!api.unregisterRegion(api.context,other));
    CHECK(!api.updateRegion(api.context,handle,&area));
    enum class Change{Root,Hide,Body,Workspace,Clip,Repair};
    for(auto change:{Change::Root,Change::Hide,Change::Body,Change::Workspace,Change::Clip,Change::Repair}){
        const bool dragging=change==Change::Body||change==Change::Workspace||change==Change::Clip;
        if(dragging){
            down();
            CHECK(GetCapture()==f.host&&input.Active());
            ShiftBack(f.factory.edit);
            CHECK(GetCapture()==f.host&&input.Active());
        }
        if(change==Change::Hide){ShowWindow(root,SW_HIDE);ShowWindow(root,SW_SHOWNA);}
        else if(change==Change::Clip){
            f.native->Layout(0,400,1,true);
            RECT clip{};
            CHECK(GetClientRect(body,&clip)&&IsRectEmpty(&clip));
            f.Layout();
        }else if(change==Change::Repair){
            f.factory.resize=Fault::ThrowAfter;
            f.native->Layout(0,745,260,true);
            CHECK(!f.registry.GeometryReady());
            f.factory.resize=Fault::None;
        }else ShiftBack(change==Change::Root?root:change==Change::Body?body:workspace);
        if(dragging){
            CHECK(!input.Active()&&!GetCapture()&&probe.last.kind==MMS_UI_POINTER_CANCEL);
            CHECK(input.Dispatch(f.host,WM_LBUTTONUP,0,MAKELPARAM(170,35),true));
        }
        const auto before=probe.calls;
        down();
        CHECK(probe.calls==before&&!input.Active());
        if(input.Active())input.Cancel(MMS_UI_CANCEL_HOST);
        f.Layout();
        const auto fresh=snapshot();
        CHECK(fresh.geometryRevision!=area.geometryRevision);
        CHECK(api.updateRegion(api.context,handle,&area)==MMS_E_STALE);
        area=probe.Area(fresh);
        CHECK(!api.updateRegion(api.context,handle,&area));
        down();CHECK(GetCapture()==f.host&&input.Active());
        CHECK(!api.releasePointer(api.context,handle));
        SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(170,35));
    }
    CHECK(!api.unregisterRegion(api.context,handle));
    std::printf("PANEL reflow: root, hide, scroll body, workspace, failed resize repair\n");
}

static void PanelInputOwnership(){
    PanelInputProbe probe;
    Fixture f;
    auto& input=f.registry.Input();
    input.SetPanelDispatcher([&](HWND host,HWND panel,UINT msg,WPARAM wp,LPARAM lp){
        CHECK(host==f.host&&panel==f.factory.child);
        return input.Dispatch(host,msg,wp,lp,true,panel);
    });
    f.owner.inputActive=true;
    auto& api=probe.api;
    api=input.Api(f.owner);
    auto geometry=f.registry.Catalog().GeometryApi(f.owner);
    const auto snapshot=[&](MmsString id){
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        CHECK(geometry.resolve(geometry.context,id,&target)==MMS_OK&&target.instanceGeneration);
        MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
        CHECK(geometry.acquire(geometry.context,&target,0,&view)==MMS_OK);
        CHECK(view.geometryRevision&&view.widthDip>0&&view.heightDip>0&&view.targetDpi);
        CHECK(geometry.releaseSnapshot(geometry.context,view.handle)==MMS_OK);
        return view;
    };
    const auto id=S("example.surfacefailure.panel");
    const auto initial=snapshot(id);
    CHECK(initial.target.element==f.panel);
    auto area=probe.Area(initial);
    MmsHandle region=0;
    const auto owner=api.registerRegion(api.context,&area,&region);
    const auto denied=[&](UiClient& client){
        client.inputActive=true;
        auto foreign=input.Api(client);
        MmsHandle copied=0;
        const auto result=foreign.registerRegion(foreign.context,&area,&copied);
        CHECK(result==MMS_E_UNSUPPORTED&&!copied);
        if(copied)foreign.unregisterRegion(foreign.context,copied);
        CHECK(foreign.updateRegion(foreign.context,region,&area)==MMS_E_ARGUMENT);
        CHECK(foreign.unregisterRegion(foreign.context,region)==MMS_E_ARGUMENT);
        CHECK(foreign.invalidatePanelMapping(foreign.context,&area.target,area.geometryRevision)==MMS_E_UNSUPPORTED);
        return result;
    };
    UiClient other{&f.registry,"example.surfaceobserver"},alias{&f.registry,f.owner.id};
    const auto foreign=denied(other),sameName=denied(alias);
    std::printf("PANEL input: lease=%llu extent=%.0fx%.0f owner=%d foreign=%d sameName=%d\n",
                static_cast<unsigned long long>(initial.geometryRevision),initial.widthDip,initial.heightDip,owner,foreign,sameName);
    CHECK(owner==MMS_OK&&region);
    if(!region)return;

    BOOL interactive=TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_IO,&interactive,sizeof(interactive),nullptr));
    if(!interactive){
        ShowWindow(f.host,SW_SHOWNA);SetActiveWindow(f.host);
        CHECK(IsWindowVisible(f.factory.child)&&GetActiveWindow()==f.host);
        constexpr auto press=MAKELPARAM(170,35);
        POINT client{170,35};
        MapWindowPoints(f.factory.child,f.host,&client,1);
        const auto down=[&]{SendMessageW(f.factory.child,WM_LBUTTONDOWN,MK_LBUTTON|MK_SHIFT,press);};
        const auto captured=[&]{return GetCapture()==f.host&&probe.last.kind==MMS_UI_POINTER_DOWN&&probe.last.region==region;};
        const auto cancelled=[&]{return !GetCapture()&&probe.last.kind==MMS_UI_POINTER_CANCEL&&probe.last.cancelReason;};

        // Main-client coordinates alone never authorize a panel click. A child
        // edit owns its own click even if a duplicate press reaches its parent.
        CHECK(!input.Dispatch(f.host,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(client.x,client.y),true));
        SendMessageW(f.factory.edit,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(8,8));
        SendMessageW(f.factory.edit,WM_LBUTTONUP,0,MAKELPARAM(8,8));
        SendMessageW(f.factory.child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(10,10));
        CHECK(GetFocus()==f.factory.edit&&!GetCapture()&&!probe.calls);
        down();
        const auto& event=probe.last;
        CHECK(captured()&&probe.calls==1&&GetFocus()==f.host&&event.modifiers==MMS_UI_POINTER_SHIFT);
        CHECK(event.clientPx.x==client.x&&event.clientPx.y==client.y&&event.geometryRevision==initial.geometryRevision);
        CHECK(event.localDip.x==170/(initial.targetDpi/96.)&&event.localDip.y==35/(initial.targetDpi/96.));
        CHECK(api.updateRegion(api.context,region,&area)==MMS_E_BUSY);
        CHECK(input.Dispatch(f.host,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(-4,-9),true));
        CHECK(event.kind==MMS_UI_POINTER_MOVE&&event.clientPx.x==-4&&event.clientPx.y==-9&&event.localDip.y<0);
        CHECK(input.Dispatch(f.host,WM_LBUTTONUP,0,MAKELPARAM(-6,-11),true));
        CHECK(event.kind==MMS_UI_POINTER_UP&&event.clientPx.x==-6&&!GetCapture()&&probe.calls==3);

        f.Size(640,160);f.Refresh();f.Layout();
        down();
        CHECK(probe.calls==3&&!GetCapture()&&api.updateRegion(api.context,region,&area)==MMS_E_STALE);
        area=probe.Area(snapshot(id));
        CHECK(api.updateRegion(api.context,region,&area)==MMS_OK);
        SendMessageW(f.factory.child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(460,35));
        CHECK(probe.calls==3&&!GetCapture()); // inside panel and host, clipped by the scrolling body
        SendMessageW(GetParent(f.factory.child),WM_HSCROLL,SB_LINERIGHT,0);
        const auto scrolled=snapshot(id);
        CHECK(scrolled.originPx.x<0&&scrolled.geometryRevision!=area.geometryRevision);
        down();
        CHECK(probe.calls==3&&!GetCapture());
        area=probe.Area(scrolled);
        CHECK(api.updateRegion(api.context,region,&area)==MMS_OK);
        down();
        CHECK(captured()&&event.clientPx.x==scrolled.originPx.x+170&&event.localDip.x==170/(scrolled.targetDpi/96.));
        CHECK(input.Dispatch(f.host,WM_KEYDOWN,VK_ESCAPE,0,true)&&cancelled()&&event.cancelReason==MMS_UI_CANCEL_ESCAPE);

        down();CHECK(captured());
        f.native->Layout(0,400,0,true);
        CHECK(cancelled()&&!f.factory.Visible());
        f.Layout();
        area=probe.Area(snapshot(id));
        CHECK(api.updateRegion(api.context,region,&area)==MMS_OK);
        down();CHECK(captured());
        auto replacement=f.Panel();
        CHECK(f.ui.updateElement(f.ui.context,f.panel,&replacement)==MMS_OK);
        f.Refresh();f.Layout();
        CHECK(cancelled()&&f.factory.creates==2&&f.factory.destroys==1);
        const auto rebuilt=snapshot(id);
        CHECK(rebuilt.target.element==f.panel&&rebuilt.target.instanceGeneration!=area.target.instanceGeneration);
        const auto before=probe.calls;
        down();
        CHECK(probe.calls==before&&!GetCapture()&&api.updateRegion(api.context,region,&area)==MMS_E_STALE);
        area=probe.Area(rebuilt);
        CHECK(api.updateRegion(api.context,region,&area)==MMS_OK);
        down();CHECK(captured());
        std::printf("PANEL root: child, capture, scroll, hide, rebuild, callbacks=%u\n",probe.calls);
    }
    CHECK(api.unregisterRegion(api.context,region)==MMS_OK);
    if(!interactive)CHECK(!GetCapture()&&probe.last.kind==MMS_UI_POINTER_CANCEL&&probe.last.cancelReason==MMS_UI_CANCEL_RELEASE);

    // An erroneous provider must not take ownership of an already mounted
    // root, even when it is handed the same workspace parent.
    Factory duplicate;
    UiClient invalid{&f.registry,"example.duplicate"};
    auto surfaces=f.registry.SurfaceApi(invalid);
    auto ui=f.registry.Api(invalid);
    auto factory=duplicate.Descriptor();
    factory.id=S("example.duplicate.factory");
    factory.createView=[](void* p,const MmsUiMountV1*,void** out,uintptr_t* child)->MmsResult{
        auto& v=*static_cast<Factory*>(p);
        ++v.creates;*out=p;*child=reinterpret_cast<uintptr_t>(v.child);return MMS_OK;
    };
    factory.destroyView=[](void* p){++static_cast<Factory*>(p)->destroys;};
    auto panel=f.Panel();
    panel.id=S("example.duplicate.panel");panel.ownerPlugin=Text(invalid.id);panel.surfaceId=factory.id;
    MmsHandle surface=0,element=0;
    CHECK(surfaces.registerSurface(surfaces.context,&factory,&surface)==MMS_OK);
    CHECK(ui.registerElement(ui.context,&panel,&element)==MMS_OK);
    f.Refresh();f.Layout();
    const auto original=f.View();
    duplicate.child=original.window;
    area=probe.Area(snapshot(id));
    CHECK(api.registerRegion(api.context,&area,&region)==MMS_OK);
    CHECK(f.registry.ShowSurface("example.duplicate.panel",GetParent(original.window),original.bounds,
        original.dpi,true)==MMS_E_CONFLICT);
    UiRegistry::SurfacePresentation missing;
    CHECK(!f.registry.ExistingSurface("example.duplicate.panel",missing)&&duplicate.creates==1&&!duplicate.destroys);
    CHECK(invalid.unsafeToUnload&&f.View().instance==original.instance&&f.factory.child==original.window);
    CHECK(api.updateRegion(api.context,region,&area)==MMS_OK);
    CHECK(api.unregisterRegion(api.context,region)==MMS_OK);
    f.registry.Retire(invalid);

    // A published, plugin-owned toolbar control is still a native control.
    MmsUiElementV1 separator{Header<MmsUiElementV1>()};
    separator.id=S("example.surfacefailure.separator");separator.ownerPlugin=Text(f.owner.id);
    separator.parentId=S("mms.toolbar.main.extensions");separator.kind=MMS_UI_SEPARATOR;
    MmsHandle control=0;
    CHECK(f.ui.registerElement(f.ui.context,&separator,&control)==MMS_OK);
    f.Refresh();f.Layout();
    area=probe.Area(snapshot(separator.id));
    MmsHandle rejected=0;
    CHECK(area.target.element==control&&api.registerRegion(api.context,&area,&rejected)==MMS_E_UNSUPPORTED&&!rejected);
}
#include "panel_handoff_checks.inc"
#include "panel_curve_surface_checks.inc"
#include "panel_timeline_surface_checks.inc"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "panel_gesture_checks.inc"

int main(int argc, char** argv){
#else
int main(){
#endif
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_TAB_CLASSES|ICC_BAR_CLASSES};
    if(!InitCommonControlsEx(&controls))return 2;
    try{
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if(argc==3&&!std::strcmp(argv[1],"--gestures-only")) PanelGestureReplay(argv[2]);
        else
#endif
        {
            PanelInputOwnership();PanelInputLifetime();PanelReflow();PanelHandoff();PanelCurveGestures();PanelTimelineGestures();
            HiddenResizeOrdering();NativeVisibilityFailures();NativeResizeFailures();FocusLeavesCollapsedWorkspace();InitialFailurePlaceholder();
        }
    }
    catch(...){CHECK(false);}
    std::printf("layout_session_surface_tests: %u checks, %u failures\n",checks,failures);return failures?1:0;
}
