// CPU checks for parent claims and the unified C++ 1.0 session lifecycle.
#include <mms/cpp/layout_session.hpp>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <stdexcept>
using namespace mms::sdk;
namespace {
unsigned checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);throw std::runtime_error(#x);}}while(false)
template<class T>MmsHeader H(){return {uint32_t(sizeof(T)),1,0};}
template<class T>bool Same(const T& a,const T& b){return !std::memcmp(&a,&b,sizeof(T));}
enum Op{Service,Caps,Target,Begin,Apply,Query,Claim,Rollback,Commit,Release,Count};
struct Fake {
    struct Entry{uint64_t revision=7;uint32_t state=MMS_LAYOUT_SESSION_ACTIVE;MmsUiLayoutSessionTargetV1 claim{};};
    MmsUiLayoutSessionApiV1 table{};std::map<MmsHandle,Entry> entries;
    std::array<unsigned,Count> calls{};std::array<MmsResult,Count> errors{};std::function<void(Op)> hook;
    MmsHandle next=100;bool badHeader=false,badParent=false,badWorkspace=false,zeroBegin=false;
    MmsResult Visit(Op op){++calls[op];if(hook)hook(op);return errors[op];}
    template<class T>void Input(T* out){CHECK(out&&out->h.size==sizeof(T)&&out->h.major==1&&!out->h.minor);}
    template<class T>static MmsResult Read(MmsSpan input,T& record){
        if(!input.data || input.count!=1 || input.stride!=sizeof(T))return MMS_E_ARGUMENT;
        if(input.recordVersion!=1)return MMS_E_VERSION;
        std::memcpy(&record,input.data,sizeof(record));
        if(record.h.size!=sizeof(record))return MMS_E_ARGUMENT;
        if(record.h.major!=1 || record.h.minor)return MMS_E_VERSION;
        if(record.reserved || !record.fields || (record.fields&~15u) ||
           bool(record.fields&MMS_LAYOUT_SESSION_PARENT)!=bool(record.parent))return MMS_E_ARGUMENT;
        return MMS_OK;
    }
    MmsResult Start(MmsSpan targets,MmsHandle* out){
        CHECK(out&&!*out);
        if(const auto r=Visit(Begin)){*out=9999;return r;}
        Entry entry;
        if(const auto r=Read(targets,entry.claim))return r;
        if(zeroBegin)return MMS_OK;
        const auto h=++next;entries.emplace(h,entry);*out=h;return MMS_OK;
    }
    MmsResult Write(MmsHandle h,uint64_t revision,MmsSpan values){
        if(const auto r=Visit(Apply))return r;
        auto it=entries.find(h);if(it==entries.end())return MMS_E_NOT_FOUND;
        auto& e=it->second;
        if(revision!=e.revision)return MMS_E_STALE;
        if(e.state!=MMS_LAYOUT_SESSION_ACTIVE)return MMS_E_NOT_READY;
        MmsUiLayoutSessionValueV1 value{};
        if(const auto r=Read(values,value))return r;
        if(value.element!=e.claim.element || value.fields!=e.claim.fields)return MMS_E_ARGUMENT;
        if(value.fields==MMS_LAYOUT_SESSION_PARENT)
            CHECK(value.parent&&!value.visible&&!value.width&&!value.height&&!value.order);
        e.claim.parent=value.parent;
        ++e.revision;return MMS_OK;
    }
    MmsResult Finish(Op op,MmsHandle h,uint64_t revision){if(auto r=Visit(op))return r;auto& e=entries.at(h);
        if(e.revision!=revision)return MMS_E_STALE;e.state=op==Commit?MMS_LAYOUT_SESSION_COMMITTED:MMS_LAYOUT_SESSION_ROLLED_BACK;
        e.claim.fields=0;e.claim.parent=0;++e.revision;return MMS_OK;}
    Fake(){table.h=H<MmsUiLayoutSessionApiV1>();table.context=this;
        table.queryCapabilities=[](void* c,MmsUiLayoutSessionCapsV1* o)->MmsResult{
            auto& f=*static_cast<Fake*>(c);f.Input(o);const auto r=f.Visit(Caps);
            *o={H<MmsUiLayoutSessionCapsV1>(),15u,31,64,32,256,0};if(f.badHeader)o->h.minor=2;return r;};
        table.queryTarget=[](void* c,MmsHandle h,MmsUiLayoutSessionTargetInfoV1* o)->MmsResult{
            auto& f=*static_cast<Fake*>(c);f.Input(o);const auto r=f.Visit(Target);
            *o={H<MmsUiLayoutSessionTargetInfoV1>(),h,15u,f.badWorkspace?16u:1u};if(f.badHeader)o->h.size=8;return r;};
        table.begin=[](void* c,MmsSpan s,MmsHandle* o){return static_cast<Fake*>(c)->Start(s,o);};
        table.apply=[](void* c,MmsHandle h,uint64_t r,MmsSpan s){return static_cast<Fake*>(c)->Write(h,r,s);};
        table.query=[](void* c,MmsHandle h,MmsUiLayoutSessionInfoV1* o)->MmsResult{auto& f=*static_cast<Fake*>(c);f.Input(o);
            const auto r=f.Visit(Query);const auto& e=f.entries.at(h);*o={H<MmsUiLayoutSessionInfoV1>(),e.revision,e.state,0,1,e.claim.fields?1u:0u};return r;};
        table.queryClaim=[](void* c,MmsHandle h,uint64_t revision,uint32_t index,MmsUiLayoutSessionTargetV1* o)->MmsResult{
            auto& f=*static_cast<Fake*>(c);f.Input(o);const auto r=f.Visit(Claim);const auto& e=f.entries.at(h);
            if(revision!=e.revision)return MMS_E_STALE;
            if(index)return MMS_E_ARGUMENT;
            *o=e.claim;if(f.badHeader)o->h.minor=2;if(f.badParent)o->parent=o->parent?0:9;return r;};
        table.rollback=[](void* c,MmsHandle h,uint64_t r){return static_cast<Fake*>(c)->Finish(Rollback,h,r);};
        table.commit=[](void* c,MmsHandle h,uint64_t r){return static_cast<Fake*>(c)->Finish(Commit,h,r);};
        table.release=[](void* c,MmsHandle h)->MmsResult{auto& f=*static_cast<Fake*>(c);if(auto r=f.Visit(Release))return r;
            if(f.entries.at(h).state==MMS_LAYOUT_SESSION_ACTIVE)return MMS_E_BUSY;f.entries.erase(h);return MMS_OK;};
        table.queryCapabilitiesEx=table.queryCapabilities;
        table.queryTargetEx=table.queryTarget;
        table.beginEx=table.begin;
        table.applyEx=table.apply;
        table.queryClaimEx=table.queryClaim;
    }
    MmsHostV1 Host(){MmsHostV1 host{};host.h=H<MmsHostV1>();host.context=this;
        host.queryService=[](void* c,MmsString id,uint32_t major,uint32_t minor,uint32_t size,void* out)->MmsResult{
            auto& f=*static_cast<Fake*>(c);
            CHECK(major==1&&!minor&&id.bytes==21&&!std::memcmp(id.data,"mms.ui.layout.session",21));
            CHECK(out&&size==sizeof(f.table));
            const auto result=f.Visit(Service);std::memcpy(out,&f.table,size);return result;};
        return host;}
    LayoutSessionServices Services(){LayoutSessionServices result;CHECK(LayoutSessionServices::Query(Host(),result)==MMS_OK);return result;}
};
void Versions(){
    Fake f;LayoutSessionServices service;
    CHECK(!service.ready()&&!service.extended_api());
    CHECK(LayoutSessionServices::Query(f.Host(),service)==MMS_OK&&service.extended_api()==&service.api());
    const auto valid=service.api();
    CHECK(valid.h.size==128&&valid.h.major==1&&!valid.h.minor&&valid.context==&f);
    CHECK(valid.queryCapabilitiesEx==valid.queryCapabilities&&valid.queryTargetEx==valid.queryTarget&&
          valid.beginEx==valid.begin&&valid.applyEx==valid.apply&&valid.queryClaimEx==valid.queryClaim);
    const auto beforeUnknown=f.calls;
    for(auto minor:{1u,2u,3u,UINT32_MAX})
        CHECK(LayoutSessionServices::Query(f.Host(),service,minor)==MMS_E_VERSION&&Same(service.api(),valid)&&f.calls==beforeUnknown);
    for(int bad=0;bad<4;++bad){
        f.table=valid;
        if(bad==0)f.table.h.size=88;
        if(bad==1)f.table.h.major=2;
        if(bad==2)f.table.h.minor=1;
        if(bad==3)f.table.h.minor=2;
        CHECK(LayoutSessionServices::Query(f.Host(),service)==MMS_E_VERSION&&Same(service.api(),valid));
    }
    for(int missing=0;missing<14;++missing){f.table=valid;switch(missing){case 0:f.table.queryCapabilities=nullptr;break;case 1:f.table.queryTarget=nullptr;break;
        case 2:f.table.begin=nullptr;break;case 3:f.table.apply=nullptr;break;case 4:f.table.query=nullptr;break;case 5:f.table.queryClaim=nullptr;break;
        case 6:f.table.rollback=nullptr;break;case 7:f.table.commit=nullptr;break;case 8:f.table.release=nullptr;break;
        case 9:f.table.queryCapabilitiesEx=nullptr;break;case 10:f.table.queryTargetEx=nullptr;break;case 11:f.table.beginEx=nullptr;break;
        case 12:f.table.applyEx=nullptr;break;case 13:f.table.queryClaimEx=nullptr;break;}
        CHECK(LayoutSessionServices::Query(f.Host(),service)==MMS_E_UNSUPPORTED&&Same(service.api(),valid));}
    f.table=valid;f.errors[Service]=MMS_E_VERSION;
    CHECK(LayoutSessionServices::Query(f.Host(),service)==MMS_E_VERSION&&Same(service.api(),valid));f.errors[Service]=MMS_OK;
    MmsUiLayoutSessionCapsV1 caps{},extendedCaps{};
    CHECK(service.Capabilities(caps)==MMS_OK&&caps.fields==15&&caps.mounts==31&&!caps.h.minor);
    CHECK(service.CapabilitiesEx(extendedCaps)==MMS_OK&&Same(caps,extendedCaps));
    const auto capsBefore=caps;
    f.badHeader=true;CHECK(service.CapabilitiesEx(caps)==MMS_E_VERSION&&Same(caps,capsBefore));f.badHeader=false;
    MmsUiLayoutSessionTargetInfoV1 target{},extendedTarget{};
    CHECK(service.Target(3,target)==MMS_OK&&target.fields==15&&!target.h.minor);
    CHECK(service.TargetEx(3,extendedTarget)==MMS_OK&&Same(target,extendedTarget));
    const auto targetBefore=target;
    f.badWorkspace=true;
    CHECK(service.TargetEx(3,target)==MMS_E_FAILED&&Same(target,targetBefore));f.badWorkspace=false;
    f.badHeader=true;CHECK(service.Target(3,target)==MMS_E_VERSION&&Same(target,targetBefore));f.badHeader=false;
    for(auto op:{Caps,Target}){f.errors[op]=MMS_E_BUSY;if(op==Caps)CHECK(service.CapabilitiesEx(caps)==MMS_E_BUSY&&Same(caps,capsBefore));
        else CHECK(service.TargetEx(3,target)==MMS_E_BUSY&&Same(target,targetBefore));f.errors[op]=MMS_OK;}
}
void Lifecycle(){
    Fake f;auto services=f.Services();LayoutSession session;
    CHECK(services.BeginParent(3,4,session)==MMS_OK&&session.revision()==0);
    CHECK(session.extended_api()==&session.api()&&Same(session.api(),services.api()));
    MmsUiLayoutSessionInfoV1 info{};CHECK(session.Query(info)==MMS_OK);
    MmsUiLayoutSessionTargetV1 claim{};
    CHECK(session.QueryClaim(0,claim)==MMS_OK&&claim.parent==4&&claim.element==3&&
          claim.fields==MMS_LAYOUT_SESSION_PARENT&&!claim.h.minor&&claim.h.size==32);
    const auto before=claim;f.errors[Claim]=MMS_E_BUSY;CHECK(session.QueryClaim(0,claim)==MMS_E_BUSY&&Same(claim,before));f.errors[Claim]=MMS_OK;
    f.badHeader=true;CHECK(session.QueryClaim(0,claim)==MMS_E_VERSION&&Same(claim,before));f.badHeader=false;f.badParent=true;
    CHECK(session.QueryClaim(0,claim)==MMS_E_FAILED&&Same(claim,before));f.badParent=false;
    const auto values=std::vector<MmsUiLayoutSessionValueV1>{LayoutSessionParent(3,5)};f.errors[Apply]=MMS_E_BUSY;
    const auto revision=session.revision();CHECK(session.Apply(values)==MMS_E_BUSY&&session.revision()==revision);f.errors[Apply]=MMS_OK;
    CHECK(session.Apply(values)==MMS_OK&&!session.revision());const auto calls=f.calls;
    CHECK(session.Apply(values)==MMS_E_NOT_READY&&session.Close()==MMS_E_NOT_READY&&f.calls==calls);
    CHECK(session.Query(info)==MMS_OK&&session.QueryClaim(0,claim)==MMS_OK&&claim.parent==5);
    CHECK(session.Commit()==MMS_OK&&session.terminal());CHECK(session.Query(info)==MMS_OK&&session.QueryClaim(0,claim)==MMS_OK&&!claim.fields&&!claim.parent&&claim.element==3);
    CHECK(session.Close()==MMS_OK&&!session&&!session.extended_api());
    // A visibility claim is still readable and applicable through the shared aliases.
    CHECK(services.BeginVisibility(7,session)==MMS_OK&&session.extended_api());
    CHECK(session.Query(info)==MMS_OK&&session.QueryClaim(0,claim)==MMS_OK&&!claim.parent&&claim.fields==1);
    const auto visibleClaim=claim;f.badParent=true;
    CHECK(session.QueryClaim(0,claim)==MMS_E_FAILED&&Same(claim,visibleClaim));f.badParent=false;
    const auto wrong=LayoutSessionParent(7,4);
    CHECK(session.Apply(&wrong,1)==MMS_E_ARGUMENT&&session.revision()==info.revision);
    const auto visibility=LayoutSessionVisibility(7,true);
    CHECK(session.ApplyEx({&visibility,1,sizeof(visibility),1})==MMS_OK&&session.Query(info)==MMS_OK&&session.Close()==MMS_OK);
}
void UnifiedRecords(){
    Fake f;auto services=f.Services();LayoutSession session;
    auto target=LayoutSessionTarget(42,MMS_LAYOUT_SESSION_PARENT|MMS_LAYOUT_SESSION_VISIBLE,43);
    MmsSpan targets{&target,1,sizeof(target),1};
    CHECK(sizeof(target)==32&&!target.h.minor&&target.parent==43);
    targets.recordVersion=2;
    CHECK(services.BeginEx(targets,session)==MMS_E_VERSION&&!session);
    targets.recordVersion=1;target.h.minor=2;
    CHECK(services.Begin(targets,session)==MMS_E_VERSION&&!session);
    target.h.minor=0;target.parent=0;
    CHECK(services.BeginEx(targets,session)==MMS_E_ARGUMENT&&!session&&f.entries.empty());
    target.parent=43;
    CHECK(services.BeginEx(targets,session)==MMS_OK&&f.entries.size()==1);
    MmsUiLayoutSessionInfoV1 info{};
    CHECK(session.Query(info)==MMS_OK);
    auto value=LayoutSessionParent(42,44);
    value.fields|=MMS_LAYOUT_SESSION_VISIBLE;value.visible=1;
    CHECK(sizeof(value)==48&&!value.h.minor&&!value.reserved);
    MmsSpan values{&value,1,sizeof(value),2};
    CHECK(session.ApplyEx(values)==MMS_E_VERSION&&session.revision()==info.revision);
    values.recordVersion=1;value.h.minor=1;
    CHECK(session.Apply(values)==MMS_E_VERSION&&session.revision()==info.revision);
    MmsUiLayoutSessionTargetV1 claim{};
    CHECK(session.QueryClaim(0,claim)==MMS_OK&&claim.parent==43&&claim.fields==target.fields);
    value.h.minor=0;
    CHECK(session.ApplyEx(info.revision,values)==MMS_OK&&!session.revision());
    CHECK(session.Query(info)==MMS_OK);
    const auto& api=session.api();
    claim.h=H<MmsUiLayoutSessionTargetV1>();
    CHECK(api.queryClaimEx(api.context,session.get(),info.revision,0,&claim)==MMS_OK&&claim.parent==44);
    MmsUiLayoutSessionTargetV1 typed{};
    CHECK(session.QueryClaim(0,typed)==MMS_OK&&Same(typed,claim));
    CHECK(session.Close()==MMS_OK&&f.entries.empty());
}
void OwnershipAndReentry(){Fake f;auto services=f.Services();LayoutSession source,destination;MmsUiLayoutSessionInfoV1 info{};
    f.errors[Begin]=MMS_E_BUSY;CHECK(services.BeginParent(3,4,source)==MMS_E_BUSY&&!source&&!source.extended_api());f.errors[Begin]=MMS_OK;
    f.zeroBegin=true;CHECK(services.BeginParent(3,4,source)==MMS_E_FAILED&&!source);f.zeroBegin=false;
    f.hook=[&](Op op){if(op==Begin){CHECK(source.Close()==MMS_E_BUSY&&!source.Detach()&&destination.TransferFrom(source)==MMS_E_BUSY);}};
    CHECK(services.BeginParent(3,4,source)==MMS_OK);f.hook={};CHECK(source.Query(info)==MMS_OK);
    auto value=LayoutSessionParent(3,5);f.hook=[&](Op op){if(op==Apply){MmsUiLayoutSessionTargetV1 out{};CHECK(source.QueryClaim(0,out)==MMS_E_BUSY&&source.Close()==MMS_E_BUSY&&destination.TransferFrom(source)==MMS_E_BUSY);}};
    CHECK(source.Apply(&value,1)==MMS_OK);f.hook={};CHECK(source.Query(info)==MMS_OK);
    const auto observed=source.revision();f.hook=[](Op op){if(op==Apply)throw std::bad_alloc();};
    CHECK(source.Apply(&value,1)==MMS_E_MEMORY&&source.revision()==observed&&source.extended_api());f.hook={};
    MmsUiLayoutSessionTargetV1 output=LayoutSessionTarget(91,8,92);const auto savedOutput=output;
    f.hook=[](Op op){if(op==Claim)throw std::runtime_error("read failure");};
    CHECK(source.QueryClaim(0,output)==MMS_E_FAILED&&Same(output,savedOutput)&&source.revision()==observed);f.hook={};
    MmsResult worker=MMS_OK;const auto beforeThread=f.calls;std::thread thread([&]{worker=source.Apply(&value,1);});thread.join();CHECK(worker==MMS_E_THREAD&&f.calls==beforeThread);
    CHECK(destination.TransferFrom(source)==MMS_OK&&!source&&!source.extended_api()&&destination.extended_api());
    const auto api=*destination.extended_api();const auto h=destination.Detach();CHECK(h&&!destination&&!destination.extended_api());
    MmsUiLayoutSessionInfoV1 raw{};raw.h=H<MmsUiLayoutSessionInfoV1>();CHECK(api.query(api.context,h,&raw)==MMS_OK&&api.rollback(api.context,h,raw.revision)==MMS_OK&&api.release(api.context,h)==MMS_OK);
    MmsHandle orphan=0;MmsUiLayoutSessionApiV1 saved{};unsigned releases=0;
    {LayoutSession local;CHECK(services.BeginParent(8,9,local)==MMS_OK);orphan=local.get();saved=*local.extended_api();releases=f.calls[Release];}
    CHECK(f.calls[Release]==releases&&f.entries.count(orphan));raw.h=H<MmsUiLayoutSessionInfoV1>();
    CHECK(saved.query(saved.context,orphan,&raw)==MMS_OK&&saved.rollback(saved.context,orphan,raw.revision)==MMS_OK&&saved.release(saved.context,orphan)==MMS_OK);
    CHECK(services.BeginParent(3,4,source)==MMS_OK&&source.Query(info)==MMS_OK);f.errors[Release]=MMS_E_BUSY;
    CHECK(source.Close()==MMS_E_BUSY&&source.terminal()&&source.extended_api());const auto rollbacks=f.calls[Rollback];f.errors[Release]=MMS_OK;
    CHECK(source.Close()==MMS_OK&&f.calls[Rollback]==rollbacks&&!source.extended_api());
}
}
int main(){try{Versions();Lifecycle();UnifiedRecords();OwnershipAndReentry();if(failures)return 1;std::printf("layout_session_parent_cpp_tests PASS: %u fake-host checks\n",checks);return 0;}
    catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
