#include "../../src/plugins/ui_registry.hpp"
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
using namespace mikumikustudio::plugins;
namespace {
unsigned checks=0,failures=0;
#define CHECK(x) do {++checks;if(!(x)){++failures;std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);}} while(false)
MmsString S(const char* s){return {s,std::strlen(s)};}
template<class T> MmsSpan Span(const T* p,size_t n=1){return {p,n,sizeof(T),1};}
template<class T> T Record(){T v{};v.h=Header<T>();return v;}
template<class T> T Sentinel(){T v;std::memset(&v,0x5a,sizeof(v));v.h=Header<T>();return v;}
template<class T> bool Same(const T& a,const T& b){return !std::memcmp(&a,&b,sizeof(T));}
MmsUiLayoutSessionTargetV1 Target(MmsHandle element,MmsHandle parent,uint32_t fields=PreviewParent){
    auto v=Record<MmsUiLayoutSessionTargetV1>();v.element=element;v.parent=parent;v.fields=fields;return v;
}
MmsUiLayoutSessionValueV1 Value(MmsHandle element,MmsHandle parent,uint32_t fields=PreviewParent){
    auto v=Record<MmsUiLayoutSessionValueV1>();v.element=element;v.parent=parent;v.fields=fields;return v;
}
struct Fixture {
    UiRegistry registry;
    UiClient owner{&registry,"p"},other{&registry,"q"};
    MmsUiApiV1 ui=registry.Api(owner);
    MmsUiLayoutSessionApiV1 api=registry.LayoutSessionApi(owner),foreign=registry.LayoutSessionApi(other);
    MmsUiLayoutSessionApiV1 primary=registry.LayoutSessionApi(owner);
    MmsHandle a=0,b=0,item=0,foreignGroup=0,limited=0,root=0,otherRoot=0,panel=0;
    Fixture(){
        a=Element(owner,"p.a","mms.toolbar.main.extensions",MMS_UI_GROUP);
        b=Element(owner,"p.b","mms.toolbar.main.extensions",MMS_UI_GROUP);
        item=Element(owner,"p.item","p.a");
        foreignGroup=Element(other,"q.group","mms.toolbar.main.extensions",MMS_UI_GROUP);
        limited=Element(owner,"p.onlymove","p.a",MMS_UI_SEPARATOR,MMS_UI_MOVE);
        root=registry.elements.at("mms.toolbar.main.extensions").handle;
        otherRoot=registry.elements.at("mms.properties.main.extensions").handle;
        auto surfaces=registry.SurfaceApi(owner);MmsUiSurfaceDescV1 surface{};surface.h=Header<MmsUiSurfaceDescV1>();surface.id=S("p.surface");
        surface.createView=[](void*,const MmsUiMountV1*,void**,uintptr_t*)->MmsResult{CHECK(false);return MMS_E_FAILED;};
        surface.resizeView=[](void*,const MmsUiRectV1*,uint32_t){CHECK(false);};surface.showView=[](void*,uint32_t){CHECK(false);};
        surface.focusView=[](void*)->MmsResult{CHECK(false);return MMS_E_FAILED;};surface.destroyView=[](void*){CHECK(false);};
        MmsHandle handle=0;CHECK(surfaces.registerSurface(surfaces.context,&surface,&handle)==MMS_OK);
        MmsUiElementV1 desc{};desc.h=Header<MmsUiElementV1>();desc.id=S("p.panel");desc.ownerPlugin=S("p");
        desc.parentId=S("mms.workspace.tabs.extensions");desc.kind=MMS_UI_PANEL;desc.surfaceId=S("p.surface");
        desc.capabilities=MMS_UI_MOVE|MMS_UI_HIDE|MMS_UI_RESIZE|MMS_UI_LAYOUT;CHECK(ui.registerElement(ui.context,&desc,&panel)==MMS_OK);
    }
    MmsHandle Element(UiClient& c,const char* id,const char* parent,uint32_t kind=MMS_UI_SEPARATOR,
                      uint32_t caps=MMS_UI_MOVE|MMS_UI_HIDE|MMS_UI_RESIZE|MMS_UI_LAYOUT){
        auto table=registry.Api(c);MmsUiElementV1 e{};e.h=Header<MmsUiElementV1>();e.id=S(id);e.parentId=S(parent);
        e.ownerPlugin=Text(c.id);e.kind=kind;e.capabilities=caps|(kind==MMS_UI_GROUP?MMS_UI_CONTAINER:0);
        MmsHandle h=0;CHECK(table.registerElement(table.context,&e,&h)==MMS_OK);return h;
    }
    MmsHandle Begin(const MmsUiLayoutSessionTargetV1& target){MmsHandle h=0;CHECK(api.beginEx(api.context,Span(&target),&h)==MMS_OK&&h);return h;}
    MmsUiLayoutSessionInfoV1 Info(MmsHandle h){auto i=Record<MmsUiLayoutSessionInfoV1>();CHECK(primary.query(primary.context,h,&i)==MMS_OK);return i;}
    std::string Parent(){return String(registry.EffectiveParent(registry.elements.at("p.item")));}
    void MoveSaved(){
        MmsHandle tx=0;CHECK(ui.beginLayout(ui.context,registry.Revision(),&tx)==MMS_OK);
        MmsLayoutOpV1 op{};op.h=Header<MmsLayoutOpV1>();op.operation=MMS_LAYOUT_MOVE;op.elementId=S("p.item");op.parentId=S("p.a");
        op.expectedGeneration=registry.elements.at("p.item").desc.generation;
        CHECK(ui.applyLayout(ui.context,tx,&op)==MMS_OK&&ui.commitLayout(ui.context,tx)==MMS_OK);
    }
};
void CapabilitiesAndIdentity(){
    Fixture f;CHECK(f.api.h.size==128&&f.api.h.major==1&&!f.api.h.minor);
    CHECK(Same(f.primary.h,f.api.h)&&f.primary.context==f.api.context);
    CHECK(f.api.queryCapabilitiesEx==f.primary.queryCapabilities&&f.api.queryTargetEx==f.primary.queryTarget&&
          f.api.beginEx==f.primary.begin&&f.api.applyEx==f.primary.apply&&f.api.queryClaimEx==f.primary.queryClaim);
    auto caps=Sentinel<MmsUiLayoutSessionCapsV1>();CHECK(f.api.queryCapabilitiesEx(f.api.context,&caps)==MMS_OK&&caps.fields==15&&caps.mounts==31&&!caps.h.minor);
    const auto expectedCaps=caps;
    CHECK(f.api.queryCapabilities(f.api.context,&caps)==MMS_OK&&Same(caps,expectedCaps));
    CHECK(f.primary.queryCapabilities(f.primary.context,&caps)==MMS_OK&&Same(caps,expectedCaps));
    auto info=Sentinel<MmsUiLayoutSessionTargetInfoV1>();CHECK(f.api.queryTargetEx(f.api.context,f.item,&info)==MMS_OK&&info.fields==15&&info.mount==1);
    CHECK(f.api.queryTargetEx(f.api.context,f.limited,&info)==MMS_OK&&info.fields==PreviewParent);
    const auto before=info;CHECK(f.primary.queryTarget(f.primary.context,f.limited,&info)==MMS_OK&&Same(before,info));
    CHECK(f.foreign.queryTarget(f.foreign.context,f.limited,&info)==MMS_E_ARGUMENT&&Same(before,info));
    CHECK(f.api.queryTargetEx(f.api.context,f.panel,&info)==MMS_OK&&info.fields==7&&info.mount==16);
    const auto panelMove=Target(f.panel,f.root);MmsHandle rejected=919;
    CHECK(f.primary.begin(f.primary.context,Span(&panelMove),&rejected)==MMS_E_UNSUPPORTED&&rejected==919);
    const auto saved=f.registry.ExportPreferences();const auto target=Target(f.item,f.b);const auto h=f.Begin(target);
    CHECK(f.Parent()=="p.a"&&f.registry.ExportPreferences()==saved);
    auto claim=Record<MmsUiLayoutSessionTargetV1>();CHECK(f.api.queryClaimEx(f.api.context,h,1,0,&claim)==MMS_OK&&claim.parent==f.b&&claim.fields==PreviewParent);
    auto primaryClaim=Sentinel<MmsUiLayoutSessionTargetV1>();
    CHECK(f.primary.queryClaim(f.primary.context,h,1,0,&primaryClaim)==MMS_OK&&Same(primaryClaim,claim));
    primaryClaim.h.minor=2;const auto untouched=primaryClaim;
    CHECK(f.primary.queryClaim(f.primary.context,h,1,0,&primaryClaim)==MMS_E_VERSION&&Same(primaryClaim,untouched));
    auto value=Value(f.item,f.b);CHECK(f.api.applyEx(f.api.context,h,1,Span(&value))==MMS_OK&&f.Parent()=="p.b"&&f.registry.ExportPreferences()==saved);
    const auto revision=f.Info(h).revision;CHECK(revision==2);
    auto missingParent=Value(f.item,0);
    CHECK(f.primary.apply(f.primary.context,h,revision,Span(&missingParent))==MMS_E_ARGUMENT&&f.Info(h).revision==revision&&f.Parent()=="p.b");
    CHECK(f.primary.rollback(f.primary.context,h,revision)==MMS_OK&&f.Parent()=="p.a");
    CHECK(f.api.queryClaimEx(f.api.context,h,f.Info(h).revision,0,&claim)==MMS_OK&&!claim.fields&&!claim.parent);
    CHECK(f.primary.release(f.primary.context,h)==MMS_OK);
    const auto commit=f.Begin(target);CHECK(f.primary.apply(f.primary.context,commit,1,Span(&value))==MMS_OK);
    auto history=f.registry.LayoutApi(f.owner);MmsUiLayoutHistoryInfoV1 prior{};prior.h=Header<MmsUiLayoutHistoryInfoV1>();
    CHECK(history.queryHistory(history.context,&prior)==MMS_OK);
    CHECK(f.primary.commit(f.primary.context,commit,f.Info(commit).revision)==MMS_OK&&f.Parent()=="p.b");
    MmsUiLayoutHistoryInfoV1 after{};after.h=Header<MmsUiLayoutHistoryInfoV1>();CHECK(history.queryHistory(history.context,&after)==MMS_OK&&after.undoDepth==prior.undoDepth+1);
    CHECK(history.undo(history.context)==MMS_OK&&f.Parent()=="p.a");CHECK(history.redo(history.context)==MMS_OK&&f.Parent()=="p.b");
    CHECK(f.api.release(f.api.context,commit)==MMS_OK);
    // The Ex aliases see the same visibility-only session and never add a parent claim.
    const auto visibility=Target(f.item,0,PreviewVisible);
    MmsHandle session=0;CHECK(f.primary.begin(f.primary.context,Span(&visibility),&session)==MMS_OK);
    CHECK(f.api.queryClaimEx(f.api.context,session,1,0,&claim)==MMS_OK&&claim.fields==PreviewVisible&&!claim.parent);
    auto visible=Value(f.item,0,PreviewVisible);visible.visible=0;
    CHECK(f.api.applyEx(f.api.context,session,1,Span(&visible))==MMS_OK);
    CHECK(!f.registry.EffectiveLayout(f.registry.elements.at("p.item")).visible&&f.Info(session).revision==2);
    CHECK(f.primary.rollback(f.primary.context,session,2)==MMS_OK&&f.primary.release(f.primary.context,session)==MMS_OK);
}
void MalformedRecords(){
    Fixture f;const auto base=Target(f.item,f.b);const auto saved=f.registry.ExportPreferences();const auto revision=f.registry.Revision();
    const auto reject=[&](const MmsUiLayoutSessionTargetV1& target,MmsSpan span,MmsResult expected){
        span.data=&target;MmsHandle out=919;CHECK(f.api.beginEx(f.api.context,span,&out)==expected&&out==919);
        CHECK(f.registry.Revision()==revision&&f.registry.ExportPreferences()==saved&&f.Parent()=="p.a");
    };
    for(unsigned i=0;i<9;++i){auto t=base;auto s=Span(&t);auto expected=MMS_E_ARGUMENT;
        switch(i){case 0:t.h.major=2;expected=MMS_E_VERSION;break;case 1:t.h.minor=2;expected=MMS_E_VERSION;break;
        case 2:--t.h.size;break;case 3:++s.stride;break;case 4:s.recordVersion=2;expected=MMS_E_VERSION;break;
        case 5:t.reserved=1;break;case 6:t.parent=0;break;case 7:t.fields=PreviewVisible;break;case 8:t.fields=16;break;}reject(t,s,expected);}
    MmsHandle out=919;CHECK(f.api.beginEx(f.api.context,{},&out)==MMS_E_ARGUMENT&&out==919);
    CHECK(f.api.beginEx(f.api.context,Span(&base),nullptr)==MMS_E_ARGUMENT);
    const auto h=f.Begin(base);const auto value=Value(f.item,f.b);
    for(unsigned i=0;i<13;++i){auto v=value;auto s=Span(&v);auto expected=MMS_E_ARGUMENT;
        switch(i){case 0:v.h.major=2;expected=MMS_E_VERSION;break;case 1:v.h.minor=2;expected=MMS_E_VERSION;break;
        case 2:--v.h.size;break;case 3:--s.stride;break;case 4:s.recordVersion=2;expected=MMS_E_VERSION;break;
        case 5:v.reserved=1;break;case 6:v.parent=0;break;case 7:v.fields=PreviewVisible;break;case 8:v.visible=1;break;
        case 9:v.width=1;break;case 10:v.height=1;break;case 11:v.order=1;break;case 12:v.fields=16;break;}
        CHECK(f.api.applyEx(f.api.context,h,1,s)==expected&&f.Info(h).revision==1&&f.Parent()=="p.a");}
    auto claim=Record<MmsUiLayoutSessionTargetV1>();claim.element=919;claim.parent=919;
    for(unsigned i=0;i<5;++i){auto output=claim;auto rev=uint64_t(1);auto index=uint32_t(0);auto expected=MMS_E_VERSION;
        switch(i){case 0:output.h.minor=1;break;case 1:output.h.major=2;break;case 2:--output.h.size;expected=MMS_E_ARGUMENT;break;
        case 3:rev=0;expected=MMS_E_STALE;break;case 4:index=1;expected=MMS_E_ARGUMENT;break;}
        const auto before=output;CHECK(f.api.queryClaimEx(f.api.context,h,rev,index,&output)==expected&&Same(output,before));}
    auto caps=Sentinel<MmsUiLayoutSessionCapsV1>();caps.h.minor=2;const auto oldCaps=caps;
    CHECK(f.api.queryCapabilitiesEx(f.api.context,&caps)==MMS_E_VERSION&&Same(caps,oldCaps));
    CHECK(f.api.queryCapabilitiesEx(nullptr,&caps)==MMS_E_ARGUMENT&&Same(caps,oldCaps));
    auto info=Sentinel<MmsUiLayoutSessionTargetInfoV1>();--info.h.size;const auto oldInfo=info;
    CHECK(f.api.queryTargetEx(f.api.context,f.item,&info)==MMS_E_ARGUMENT&&Same(info,oldInfo));
    CHECK(f.api.rollback(f.api.context,h,1)==MMS_OK&&f.api.release(f.api.context,h)==MMS_OK);
}
void PermissionsAndLifecycle(){
    Fixture f;
    const auto workspace=f.registry.elements.at("mms.workspace.tabs.extensions").handle;
    for(auto parent:{f.foreignGroup,workspace,f.panel,f.item,MmsHandle(999999)}){
        auto target=Target(f.item,parent);MmsHandle out=919;
        CHECK(f.api.beginEx(f.api.context,Span(&target),&out)==MMS_E_ARGUMENT&&out==919&&f.Parent()=="p.a");}
    const auto across=f.Begin(Target(f.item,f.otherRoot));
    const auto move=Value(f.item,f.otherRoot);
    CHECK(f.primary.apply(f.primary.context,across,1,Span(&move))==MMS_OK&&f.Parent()=="mms.properties.main.extensions");
    auto destination=Record<MmsUiLayoutSessionTargetV1>();
    CHECK(f.api.queryClaimEx(f.api.context,across,2,0,&destination)==MMS_OK&&
          destination.fields==PreviewParent&&destination.parent==f.otherRoot);
    CHECK(f.api.rollback(f.api.context,across,2)==MMS_OK&&f.Parent()=="p.a");
    CHECK(f.primary.release(f.primary.context,across)==MMS_OK);
    auto target=Target(f.item,f.b,PreviewParent|PreviewVisible);const auto h=f.Begin(target);auto value=Value(f.item,f.b,target.fields);value.visible=1;
    auto foreignTarget=Target(f.item,f.b);MmsHandle untouched=919;
    CHECK(f.foreign.beginEx(f.foreign.context,Span(&foreignTarget),&untouched)==MMS_E_ARGUMENT&&untouched==919);
    auto claim=Record<MmsUiLayoutSessionTargetV1>();const auto empty=claim;
    CHECK(f.foreign.queryClaimEx(f.foreign.context,h,1,0,&claim)==MMS_E_NOT_FOUND&&Same(claim,empty));
    CHECK(f.api.applyEx(f.api.context,h,1,Span(&value))==MMS_OK);
    MmsUiLayoutSessionValueV1 incomplete{};incomplete.h=Header<MmsUiLayoutSessionValueV1>();incomplete.element=f.item;incomplete.fields=PreviewVisible;
    const auto beforeIncomplete=f.registry.ExportPreferences();const auto beforeTree=f.registry.Revision();
    CHECK(f.primary.apply(f.primary.context,h,2,Span(&incomplete))==MMS_E_ARGUMENT);
    CHECK(f.Info(h).revision==2&&f.Parent()=="p.b"&&f.registry.Revision()==beforeTree&&f.registry.ExportPreferences()==beforeIncomplete);
    CHECK(f.registry.EffectiveLayout(f.registry.elements.at("p.item")).visible);
    f.MoveSaved();const auto remaining=f.Info(h);CHECK(remaining.state==MMS_LAYOUT_SESSION_ACTIVE&&remaining.revision>2);
    CHECK(f.api.queryClaimEx(f.api.context,h,remaining.revision,0,&claim)==MMS_OK&&claim.fields==PreviewVisible&&!claim.parent);
    CHECK(f.primary.apply(f.primary.context,h,remaining.revision,Span(&incomplete))==MMS_OK);
    CHECK(!f.registry.EffectiveLayout(f.registry.elements.at("p.item")).visible);
    f.owner.stopping=true;const auto stopped=f.Info(h);auto single=Target(f.limited,f.b);
    CHECK(f.api.beginEx(f.api.context,Span(&single),&untouched)==MMS_E_NOT_READY&&untouched==919);
    CHECK(f.api.applyEx(f.api.context,h,stopped.revision,Span(&value))==MMS_E_NOT_READY);
    CHECK(f.api.queryClaimEx(f.api.context,h,stopped.revision,0,&claim)==MMS_OK&&!claim.parent);
    CHECK(f.primary.rollback(f.primary.context,h,stopped.revision)==MMS_OK&&f.primary.release(f.primary.context,h)==MMS_OK);
    f.owner.stopping=false;
    MmsUiLayoutSessionTargetV1 cycle[]{Target(f.a,f.b),Target(f.b,f.a)};
    CHECK(f.api.beginEx(f.api.context,Span(cycle,2),&untouched)==MMS_E_ARGUMENT&&untouched==919);
    const auto active=f.Begin(Target(f.item,f.b));const auto rev=f.Info(active).revision;
    MmsResult a=0,b=0,c=0;auto output=Record<MmsUiLayoutSessionTargetV1>();const auto initial=output;
    std::thread wrong([&]{a=f.api.queryClaimEx(f.api.context,active,rev,0,&output);
        b=f.api.applyEx(f.api.context,active,rev,Span(&value));c=f.api.rollback(f.api.context,active,rev);});wrong.join();
    CHECK(a==MMS_E_THREAD&&b==MMS_E_THREAD&&c==MMS_E_THREAD&&Same(output,initial)&&f.Info(active).revision==rev);
    CHECK(f.primary.rollback(f.primary.context,active,rev)==MMS_OK&&f.primary.release(f.primary.context,active)==MMS_OK);
}
void ParentClaimSurvivesRegistryRebuilds(){
    for(unsigned rebuild=0;rebuild<3;++rebuild){
        Fixture f;
        // User-created layout groups are rebuilt from preferences too. Their
        // strings and descriptor generations may change without changing identity.
        MmsHandle tx=0;CHECK(f.ui.beginLayout(f.ui.context,f.registry.Revision(),&tx)==MMS_OK);
        MmsLayoutOpV1 group{};group.h=Header<MmsLayoutOpV1>();group.operation=MMS_LAYOUT_CREATE_GROUP;
        group.elementId=S("p.saved-group");group.parentId=S("mms.toolbar.main.extensions");group.value.groupLabel=S("Saved group");
        CHECK(f.ui.applyLayout(f.ui.context,tx,&group)==MMS_OK&&f.ui.commitLayout(f.ui.context,tx)==MMS_OK);
        const auto savedGroup=f.registry.elements.at("p.saved-group").handle;
        const auto unrelated=rebuild==1?f.Element(f.owner,"p.unrelated","mms.toolbar.main.extensions"):0;
        const auto target=Target(f.item,savedGroup);const auto value=Value(f.item,savedGroup);
        const auto session=f.Begin(target);const auto revision=rebuild==0?1u:2u;
        if(rebuild!=0) CHECK(f.api.applyEx(f.api.context,session,1,Span(&value))==MMS_OK);
        if(rebuild==0){
            CHECK(f.Element(f.owner,"p.unrelated","mms.toolbar.main.extensions")!=0);
        }else if(rebuild==1){
            auto description=f.registry.elements.at("p.unrelated").desc;description.label=S("New label");
            CHECK(f.ui.updateElement(f.ui.context,unrelated,&description)==MMS_OK);
        }else{
            // Hints on a destination change its sizing, not its parent edge.
            auto layout=f.registry.LayoutApi(f.owner);MmsUiLayoutHintsV1 hints{};hints.h=Header<MmsUiLayoutHintsV1>();hints.preferred[0]=75;
            CHECK(layout.setDefaultHints(layout.context,S("p.saved-group"),&hints)==MMS_OK);
        }
        const auto info=f.Info(session);
        CHECK(info.state==MMS_LAYOUT_SESSION_ACTIVE&&info.revision==revision&&!info.reasons&&info.activeTargetCount==1);
        auto claim=Record<MmsUiLayoutSessionTargetV1>();
        CHECK(f.api.queryClaimEx(f.api.context,session,revision,0,&claim)==MMS_OK&&claim.fields==PreviewParent&&claim.parent==savedGroup);
        CHECK(f.Parent()==(rebuild==0?"p.a":"p.saved-group")&&String(f.registry.elements.at("p.item").desc.parentId)=="p.a");
        if(rebuild==0) CHECK(f.api.applyEx(f.api.context,session,1,Span(&value))==MMS_OK);
        CHECK(f.api.commit(f.api.context,session,2)==MMS_OK&&f.Parent()=="p.saved-group");
        CHECK(f.api.release(f.api.context,session)==MMS_OK);
    }
}
void ParentClaimTracksActualDependencyChanges(){
    for(unsigned change=0;change<4;++change){
        Fixture f;
        const auto ancestor=f.Element(f.owner,"p.ancestor","mms.toolbar.main.extensions",MMS_UI_GROUP);
        const auto destination=f.Element(f.owner,"p.destination","p.ancestor",MMS_UI_GROUP);
        const auto target=Target(f.item,destination,PreviewParent|PreviewVisible);
        auto value=Value(f.item,destination,target.fields);value.visible=0;
        const auto session=f.Begin(target);
        CHECK(f.api.applyEx(f.api.context,session,1,Span(&value))==MMS_OK&&f.Parent()=="p.destination");
        if(change==0){
            // The preview is still mount-valid, but its destination ancestry changed.
            MmsHandle tx=0;CHECK(f.ui.beginLayout(f.ui.context,f.registry.Revision(),&tx)==MMS_OK);
            MmsLayoutOpV1 move{};move.h=Header<MmsLayoutOpV1>();move.operation=MMS_LAYOUT_MOVE;
            move.elementId=S("p.ancestor");move.parentId=S("p.b");move.expectedGeneration=f.registry.elements.at("p.ancestor").desc.generation;
            CHECK(f.ui.applyLayout(f.ui.context,tx,&move)==MMS_OK&&f.ui.commitLayout(f.ui.context,tx)==MMS_OK);
        }else if(change==1){
            auto description=f.registry.elements.at("p.ancestor").desc;
            CHECK(f.ui.updateElement(f.ui.context,ancestor,&description)==MMS_OK&&f.registry.elements.at("p.ancestor").handle==ancestor);
        }else if(change==2){
            CHECK(f.ui.unregisterItem(f.ui.context,destination)==MMS_OK);
            CHECK(f.Element(f.owner,"p.destination","p.ancestor",MMS_UI_GROUP)!=destination);
        }else{
            auto description=f.registry.elements.at("p.item").desc;
            CHECK(f.ui.updateElement(f.ui.context,f.item,&description)==MMS_OK&&f.registry.elements.at("p.item").handle==f.item);
        }
        const auto info=f.Info(session);auto claim=Record<MmsUiLayoutSessionTargetV1>();
        CHECK(info.revision>2&&info.reasons==(change==0?MMS_LAYOUT_SESSION_PERSISTENT_EDIT:MMS_LAYOUT_SESSION_TARGET_CHANGED));
        CHECK(f.api.queryClaimEx(f.api.context,session,info.revision,0,&claim)==MMS_OK&&!claim.parent&&f.Parent()=="p.a");
        if(change<3){
            CHECK(info.state==MMS_LAYOUT_SESSION_ACTIVE&&claim.fields==PreviewVisible&&!f.registry.EffectiveLayout(f.registry.elements.at("p.item")).visible);
            CHECK(f.api.rollback(f.api.context,session,info.revision)==MMS_OK);
        }else{
            CHECK(info.state==MMS_LAYOUT_SESSION_REVOKED&&!claim.fields&&f.registry.EffectiveLayout(f.registry.elements.at("p.item")).visible);
        }
        CHECK(f.api.release(f.api.context,session)==MMS_OK);
    }
}
}
int main(){try{CapabilitiesAndIdentity();MalformedRecords();PermissionsAndLifecycle();ParentClaimSurvivesRegistryRebuilds();ParentClaimTracksActualDependencyChanges();}catch(...){CHECK(false);}
    std::printf("layout_session_parent_tests: %u checks, %u failures\n",checks,failures);return failures?1:0;}
