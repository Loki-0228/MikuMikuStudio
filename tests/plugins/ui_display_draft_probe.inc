// The same editor can be activated by a grid cell or the plugin's own panel.
namespace {
MmsResult OpenDisplayEdit(){
    if(const auto r=Ready())return r;
    auto& table=current->display.api;
    if(table.beginDraft)return MMS_OK;
    const auto& host=current->host;
    const auto query=[&](uint32_t minor,uint32_t size,MmsUiDisplayEditApiV1& out){
        return host.queryService(host.context,S(MMS_UI_DISPLAY_EDIT_SERVICE),1,minor,size,&out);
    };
    const MmsUiDisplayEditApiV1 empty{H<MmsUiDisplayEditApiV1>()};
    auto api=empty;
    if(const auto r=query(0,sizeof(api),api))
        return std::memcmp(&api,&empty,sizeof(api))?MMS_E_FAILED:r;
    if(api.h.size!=sizeof(api)||api.h.major!=1||api.h.minor||!api.beginDraft||!api.updateDraft||
       !api.commitDraft||!api.cancelDraft||!api.readDraft||!api.readResult)return MMS_E_VERSION;
    auto denied=empty;
    if(query(1,sizeof(denied),denied)!=MMS_E_VERSION||
       query(0,offsetof(MmsUiDisplayEditApiV1,readResult),denied)!=MMS_E_ARGUMENT||
       std::memcmp(&denied,&empty,sizeof(denied)))return MMS_E_FAILED;
    table=api;
    return MMS_OK;
}

MmsResult DisplayPointer(Plugin& p,const MmsUiPointerEventV1& event){
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    auto& d=p.display;
    const auto& api=d.api;
    const char* check="capture and hit test";
    const auto reject=[&](){
        std::fprintf(stderr,"FAIL display gesture event=%u plan=%u check=%s\n",
                     unsigned(event.kind),unsigned(d.plan),check);
        ++p.trace.invalid;
        return MMS_E_FAILED;
    };
    auto delta=d.visible;
    MmsDisplayKeyModelEditV1 request{d.source,1,0,&delta};
    if(event.kind==MMS_UI_POINTER_DOWN){
        MmsHandle untouched=0xabc;
        if(!p.capture)return api.beginDraft(api.context,event.region,&request,&untouched)==MMS_E_NOT_READY&&
            untouched==0xabc?MMS_OK:reject();
        const bool panel=event.target.element==p.displayPanel;
        if(panel){
            if(!p.displayView||!event.target.instanceGeneration||event.target.projectEpoch!=d.source.projectEpoch)
                return reject();
        }else{
            const auto& timeline=p.timeline;
            MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
            MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
            if(timeline.readView(timeline.context,&event.target,event.geometryRevision,&view)||
               view.part!=MMS_UI_TIMELINE_GRID||view.modelSlot!=d.source.modelSlot||
               timeline.hitTest(timeline.context,&view,&event.localDip,&cell)||
               cell.kind!=MMS_TIMELINE_DISPLAY||cell.frame!=int32_t(delta.expected.frame)||
               timeline.bindPointer(timeline.context,&view,event.region))return reject();
        }
        d.origin=event.localDip.x;
        check="baseline validation";
        delta.after^=1;
        if(api.beginDraft(api.context,event.region,&request,&untouched)!=MMS_E_ARGUMENT||untouched!=0xabc)return reject();
        delta.after=delta.before;
        ++request.expected.object.generation;
        if(api.beginDraft(api.context,event.region,&request,&untouched)!=MMS_E_STALE||untouched!=0xabc)return reject();
        request.expected=d.source;
        check="exclusive draft";
        if(api.beginDraft(api.context,event.region,&request,&d.token)||!d.token)return reject();
        if(api.beginDraft(api.context,event.region,&request,&untouched)!=MMS_E_CONFLICT||untouched!=0xabc||
           p.timelineEdit.beginDraft(p.timelineEdit.context,event.region,&untouched)!=(panel?MMS_E_NOT_READY:MMS_E_CONFLICT)||
           untouched!=0xabc)return reject();
        return MMS_OK;
    }
    check="final update required";
    if(event.kind==MMS_UI_POINTER_UP&&d.plan==DraftPlan::MissingFinal)
        return api.commitDraft(api.context,d.token)==MMS_E_NOT_READY?MMS_OK:reject();
    const auto read=[&](MmsDisplayKeyPreviewV1& state){
        return api.readDraft(api.context,d.token,&state,d.ik.empty()?nullptr:d.ik.data(),uint32_t(d.ik.size()),
                             d.parents.empty()?nullptr:d.parents.data(),uint32_t(d.parents.size()));
    };
    check="applied preview";
    MmsDisplayKeyPreviewV1 applied{H<MmsDisplayKeyPreviewV1>()};
    if(!p.measuring&&read(applied))return reject();
    if(event.kind==MMS_UI_POINTER_MOVE&&!p.measuring){
        check="frozen identity and columns";
        // The other key is valid in the same model, but was never in the baseline.
        const auto stale=[&]{return api.updateDraft(api.context,d.token,&request)==MMS_E_STALE;};
        delta.expected=d.other;
        delta.before=delta.after=d.other.visible;
        if(!stale())return reject();
        delta=d.visible;
        ++request.expected.object.generation;
        if(!stale())return reject();
        request.expected=d.source;
        ++delta.index;
        if(!stale())return reject();
        delta=d.visible;
        delta.field=MMS_DISPLAY_EDIT_IK;
        if(!stale())return reject();
        delta=d.visible;
        delta.before^=1;
        if(!stale()||api.commitDraft(api.context,d.token)!=MMS_E_NOT_READY)return reject();
        delta=d.visible;
    }
    // The plugin toggles visibility only to the right of the original press.
    check="stage without publication";
    if(event.localDip.x>d.origin)delta.after=uint8_t(!delta.before);
    if(api.updateDraft(api.context,d.token,&request))return reject();
    if(!p.measuring){
        // A rejected replacement may neither erase the staged candidate nor
        // publish it before the pointer callback has returned successfully.
        ++request.expected.poolGeneration;
        if(api.updateDraft(api.context,d.token,&request)!=MMS_E_STALE)return reject();
        request.expected=d.source;
        MmsDisplayKeyPreviewV1 previous{H<MmsDisplayKeyPreviewV1>()};
        if(read(previous)||std::memcmp(&applied,&previous,sizeof(applied)))return reject();
    }
    if(event.kind!=MMS_UI_POINTER_UP||d.plan==DraftPlan::Omit)return MMS_OK;
    check="finish draft once";
    if(d.plan==DraftPlan::Cancel)return api.cancelDraft(api.context,d.token)?reject():MMS_OK;
    if(api.commitDraft(api.context,d.token)||api.commitDraft(api.context,d.token)!=MMS_E_CONFLICT||
       api.updateDraft(api.context,d.token,&request)!=MMS_E_CONFLICT)return reject();
    return d.plan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
}

// The panel does not synthesize input or borrow the host timeline HWND. The
// only native parent it sees is the mount supplied by the surface contract.
extern "C" MmsResult MMS_CALL UiDisplayPanel(uint32_t mount){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        auto& p=*current;
        MmsUiSurfaceApiV1 api{};
        if(const auto r=p.host.queryService(p.host.context,S("mms.ui.surface"),1,0,sizeof(api),&api))return r;
        if(api.h.size!=sizeof(api)||api.h.major!=1||api.h.minor||!api.registerSurface||!api.unregisterSurface)
            return MMS_E_VERSION;
        if(!mount){
            if(const auto r=p.ui.unregisterItem(p.ui.context,p.displayPanel))return r;
            p.displayPanel=0;
            if(p.displayView)return MMS_E_FAILED;
            if(const auto r=api.unregisterSurface(api.context,p.displaySurface))return r;
            p.displaySurface=0;
            return MMS_OK;
        }
        if(mount>3||p.displaySurface||p.displayPanel)return MMS_E_ARGUMENT;
        p.curveSurface=mount==2;
        p.timelineSurface=mount==3;
        const auto factory=p.id+".display-view",panel=p.id+".display-panel";
        MmsUiSurfaceDescV1 surface{H<MmsUiSurfaceDescV1>(),S(factory),&p};
        surface.minimumWidth=mount>1?124:64;surface.minimumHeight=mount>1?60:20;
        surface.preferredWidth=180;surface.preferredHeight=mount>1?72:36;
        surface.createView=[](void* user,const MmsUiMountV1* m,void** context,uintptr_t* child)->MmsResult{
            auto& owner=*static_cast<Plugin*>(user);
            const auto& b=m->bounds;
            const auto title=owner.timelineSurface?L"Drag timeline keys":
                owner.curveSurface?L"Drag curve handle":L"Drag model visibility";
            owner.displayView=CreateWindowExW(0,L"STATIC",title,WS_CHILD|SS_NOTIFY|SS_CENTER,
                b.x,b.y,b.width,b.height,reinterpret_cast<HWND>(m->parentWindow),nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!owner.displayView)return MMS_E_FAILED;
            owner.panelDpi=m->dpi;
            if(owner.curveSurface||owner.timelineSurface){
                if(!m->dpi||!SetWindowSubclass(owner.displayView,PanelEditorWindow,1,reinterpret_cast<DWORD_PTR>(user))){
                    DestroyWindow(owner.displayView);
                    owner.displayView=nullptr;
                    return MMS_E_FAILED;
                }
            }
            *context=user;*child=reinterpret_cast<uintptr_t>(owner.displayView);
            return MMS_OK;
        };
        surface.resizeView=[](void* user,const MmsUiRectV1* b,uint32_t dpi){
            auto& owner=*static_cast<Plugin*>(user);
            RECT before{};
            const bool changed=(owner.curveSurface||owner.timelineSurface)&&(owner.panelDpi!=dpi||!GetClientRect(owner.displayView,&before)||
                before.right!=LONG(b->width)||before.bottom!=LONG(b->height));
            owner.panelDpi=dpi;
            MoveWindow(owner.displayView,b->x,b->y,b->width,b->height,FALSE);
            if(changed&&owner.displayView)InvalidateRect(owner.displayView,nullptr,FALSE);
        };
        surface.showView=[](void* user,uint32_t show){
            ShowWindow(static_cast<Plugin*>(user)->displayView,show?SW_SHOWNA:SW_HIDE);
        };
        surface.focusView=[](void* user)->MmsResult{
            const auto child=static_cast<Plugin*>(user)->displayView;
            SetFocus(child);
            return GetFocus()==child?MMS_OK:MMS_E_FAILED;
        };
        surface.destroyView=[](void* user){
            auto& child=static_cast<Plugin*>(user)->displayView;
            if(child&&DestroyWindow(child))child=nullptr;
        };
        if(const auto r=api.registerSurface(api.context,&surface,&p.displaySurface))return r;
        MmsUiElementV1 element{H<MmsUiElementV1>()};
        element.id=S(panel);element.ownerPlugin=S(p.id);element.parentId=S("mms.workspace.tabs.extensions");
        element.kind=MMS_UI_PANEL;element.surfaceId=surface.id;
        element.label=S(p.timelineSurface?"Timeline keys":p.curveSurface?"Curve handle":"Model visibility");
        element.capabilities=MMS_UI_LAYOUT|MMS_UI_HIDE|MMS_UI_RESIZE;
        if(const auto r=p.ui.registerElement(p.ui.context,&element,&p.displayPanel)){
            if(!api.unregisterSurface(api.context,p.displaySurface))p.displaySurface=0;
            return r;
        }
        return MMS_OK;
    });
}

extern "C" MmsResult MMS_CALL UiDisplayDraftPlan(MmsHandle region,DraftPlan plan,const MmsObjectRef* object){
    if(const auto r=OpenDisplayEdit())return r;
    if((region==0)!=(plan==DraftPlan::Off)||bool(region)!=bool(object))return MMS_E_ARGUMENT;
    auto& d=current->display;
    d=DisplayGesture{d.api};
    if(!region)return MMS_OK;
    return Guard([&]() -> MmsResult {
        auto& source=d.source;
        source={H<MmsDisplayKeySetV1>(),*object};
        source.modelSlot=UINT32_MAX;
        if(auto r=UiDisplayKeys(&source,nullptr,0,nullptr,0,nullptr,0))return r;
        if(source.keyCount<2)return MMS_E_NOT_FOUND;
        std::vector<MmsRegisteredDisplayKeyV1> keys(source.keyCount);
        std::vector<uint8_t> ik(keys.size()*source.ikCount);
        std::vector<MmsDisplayParentV1> parents(keys.size()*source.parentCount);
        if(auto r=UiDisplayKeys(&source,keys.data(),source.keyCount,ik.empty()?nullptr:ik.data(),uint32_t(ik.size()),
                                parents.empty()?nullptr:parents.data(),uint32_t(parents.size())))return r;
        d.visible={keys[0],MMS_DISPLAY_EDIT_VISIBLE};
        d.visible.before=d.visible.after=keys[0].visible;
        d.other=keys[1];
        d.ik.resize(source.ikCount);
        d.parents.resize(source.parentCount);
        d.region=region;
        d.plan=plan;
        return MMS_OK;
    });
}
extern "C" MmsHandle MMS_CALL UiDisplayDraftId(){
    return Ready()==MMS_OK?current->display.token:0;
}
extern "C" MmsResult MMS_CALL UiDisplayDraftRead(MmsHandle token,MmsDisplayKeyPreviewV1* out,uint8_t* ik,
        uint32_t ikCapacity,MmsDisplayParentStateV1* parents,uint32_t parentCapacity){
    if(const auto r=OpenDisplayEdit())return r;
    const auto& api=current->display.api;
    return api.readDraft(api.context,token,out,ik,ikCapacity,parents,parentCapacity);
}
extern "C" MmsResult MMS_CALL UiDisplayDraftResult(MmsHandle token,MmsResult* outcome){
    if(const auto r=OpenDisplayEdit())return r;
    const auto& api=current->display.api;
    return api.readResult(api.context,token,outcome);
}
extern "C" MmsResult MMS_CALL UiDisplayDraftGuards(){
    if(const auto r=OpenDisplayEdit())return r;
    return Guard([&]() -> MmsResult {
        const auto& d=current->display;
        const auto& api=d.api;
        MmsDisplayKeyModelEditV1 request{d.source,1,0,&d.visible};
        MmsHandle token=0xabc;
        MmsResult outcome=52;
        MmsDisplayKeyPreviewV1 state{H<MmsDisplayKeyPreviewV1>(),UINT32_MAX};
        const auto saved=state;
        if(api.beginDraft(api.context,d.region,&request,&token)==MMS_OK||token!=0xabc||
           api.updateDraft(api.context,d.token,&request)==MMS_OK||api.commitDraft(api.context,d.token)==MMS_OK||
           api.cancelDraft(api.context,d.token)==MMS_OK)return MMS_E_FAILED;
        MmsResult results[6]{};
        std::thread worker([&]{
            results[0]=api.beginDraft(api.context,d.region,&request,&token);
            results[1]=api.updateDraft(api.context,d.token,&request);
            results[2]=api.commitDraft(api.context,d.token);
            results[3]=api.cancelDraft(api.context,d.token);
            results[4]=api.readDraft(api.context,d.token,&state,nullptr,0,nullptr,0);
            results[5]=api.readResult(api.context,d.token,&outcome);
        });
        worker.join();
        for(const auto result:results)if(result!=MMS_E_THREAD)return MMS_E_FAILED;
        return token==0xabc&&outcome==52&&!std::memcmp(&state,&saved,sizeof(state))?MMS_OK:MMS_E_FAILED;
    });
}
