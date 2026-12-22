#include "../src/plugins/native_key_move_source.hpp"
// CPU-only regression of the production native history prepare/publish path.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/native_edit_history.hpp"
#include "mikumikustudio/undo_storage.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "mikumikustudio/sequence_scatter.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "../src/plugins/scene_history.hpp"
#include "../src/animation/timeline_move_offset.hpp"
#include "../src/plugins/scene_object_history.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "mikumikustudio/history_physics.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "btBulletDynamicsCommon.h"
#include <malloc.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <array>
#include <thread>
#include <shellapi.h>

namespace {
thread_local long failAfter=-1;
// Optional fixed-storage audit for narrowly scoped allocation cancellation
// checks. It does not allocate or change the normal failure-injection order.
struct AllocationAudit {
    std::array<void*,64> blocks{};
    std::size_t outstanding=0;
    bool overflow=false;
    void Acquire(void* pointer)noexcept{
        for(auto& block:blocks)if(!block){block=pointer;++outstanding;return;}
        overflow=true;
    }
    void Release(void* pointer)noexcept{
        if(!pointer)return;
        for(auto& block:blocks)if(block==pointer){block=nullptr;--outstanding;return;}
    }
};
thread_local AllocationAudit* allocationAudit=nullptr;
}
void* operator new(std::size_t size) {
    if(failAfter==0)throw std::bad_alloc();
    if(failAfter>0)--failAfter;
    if(auto p=std::malloc(size?size:1)){if(allocationAudit)allocationAudit->Acquire(p);return p;}throw std::bad_alloc();
}
void* operator new[](std::size_t size){return ::operator new(size);}
void operator delete(void* p) noexcept {if(allocationAudit)allocationAudit->Release(p);std::free(p);}
void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete(void* p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}

using namespace mikumikustudio;
namespace mikumikustudio { void CmdControl400(MMDApp*, HWND, std::uint16_t, std::uint16_t); }
namespace nh=native_history;
namespace {
unsigned checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}}
struct Fixture {
    std::unique_ptr<mdl::ModelRecord> m=std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord,2> bones{};
    std::array<mdl::MorphRecord,1> morphs{};
    std::array<unsigned char,2> dirty{},selected{};
    Fixture(){
        m->boneCount=2;m->boneTable=bones.data();m->bonePhysicsState=dirty.data();m->boneSelection=selected.data();
        m->boneKeys=mdl::BoneKeyPoolCreate(32);m->morphKeys=mdl::MorphKeyPoolCreate(16);m->displayKeys=mdl::KeyPoolCreate<mdl::DisplayKey>(4);
        m->morphs=morphs.data();m->morphCount=1;std::memcpy(morphs[0].name,"face",5);morphs[0].panel=static_cast<mdl::MorphPanel>(1);
        m->ikChainCount=1;m->boneOrderCount=1;
        for(unsigned i=0;i<4;++i){m->displayKeys[i].ikStates=new unsigned char[1]{1};m->displayKeys[i].selectorStates=new mdl::BoneReference[1]{};}
        for(unsigned i=0;i<2;++i){bones[i].rotQuat[3]=1;bones[i].parent=-1;m->boneKeys[i].rotation[3]=1;}
        m->undoState[0]=m->undoState[1]=1;m->undoDirty=1;m->maxFrame=99;m->searchCursor=5;
    }
    unsigned char* raw(){return reinterpret_cast<unsigned char*>(m.get());}
    ~Fixture(){bone_scale::Forget(raw());morph_curve::Forget(raw());
        for(auto& ring:m->undoRings)for(auto& entry:ring.slots){undo_storage::Free(entry.bonePose);undo_storage::Free(entry.auxiliaryPose);}
        for(unsigned i=0;i<4;++i){delete[] m->displayKeys[i].ikStates;delete[] m->displayKeys[i].selectorStates;}
        mdl::BoneKeyPoolDestroy(m->boneKeys);mdl::MorphKeyPoolDestroy(m->morphKeys);mdl::KeyPoolDestroy(m->displayKeys);
    }
    void Entry(unsigned slot,int type,float value){
        auto& e=m->undoRings[0].slots[slot];e={};e.operation=type;e.dirty=1;e.frame=7;
        const auto count=type==1||type==3?1u:2u;
        e.bonePose=static_cast<mdl::BonePoseSnapshot*>(std::calloc(count,sizeof(mdl::BonePoseSnapshot)));
        for(unsigned i=0;i<count;++i){e.bonePose[i].boneIndex=int(i);e.bonePose[i].position[0]=value;e.bonePose[i].rotation[3]=1;}
        if(type==2||type==4||type==5){auto* key=static_cast<mdl::BoneKeySnapshot*>(std::calloc(1,sizeof(mdl::BoneKeySnapshot)));
            key->keyIndex=3;key->key=m->boneKeys[3];key->key.position[0]=value;e.auxiliaryPose=key;}
    }
    std::uint64_t Digest(){
        std::uint64_t h=14695981039346656037ull;
        const auto add=[&](const void* data,std::size_t n){auto p=static_cast<const unsigned char*>(data);while(n--){h^=*p++;h*=1099511628211ull;}};
        add(m.get(),sizeof(*m));add(bones.data(),sizeof(bones));add(dirty.data(),sizeof(dirty));
        add(m->boneKeys,32*sizeof(mdl::BoneKey));add(m->morphKeys,16*sizeof(mdl::MorphKey));add(m->displayKeys,4*sizeof(mdl::DisplayKey));
        for(unsigned i=0;i<4;++i){add(m->displayKeys[i].ikStates,1);add(m->displayKeys[i].selectorStates,sizeof(mdl::BoneReference));}
        return h;
    }
};
bone_scale::Matrix Scale(float value){bone_scale::Matrix m;m.v[0]=value;return m;}
bool PublishNoAllocation(nh::ModelEdit& edit,int& frame){
    failAfter=0;const bool result=edit.Publish(frame);failAfter=-1;return result;
}
void FailureSweep(Fixture& f,int frame,bool redo){
    const auto before=f.Digest();nh::ModelEdit baseline;
    Check(baseline.Prepare(f.raw(),frame,redo)==nh::Result::Ready,"failure fixture is valid");
    unsigned failures=0;
    for(long limit=0;limit<4096;++limit){nh::ModelEdit edit;failAfter=limit;
        const auto result=edit.Prepare(f.raw(),frame,redo);failAfter=-1;
        Check(f.Digest()==before&&baseline.IsCurrent(frame),"failed preparation preserves native and side-table state");
        if(result==nh::Result::Ready){Check(failures>2,"allocation failures reached multiple preparation stages");return;}
        Check(result==nh::Result::Memory,"allocation failure reported as memory");++failures;
    }
    Check(false,"allocation sweep terminates");
}
void PoseAndStale(){
    for(int type:{1,3}){Fixture f;f.Entry(1,type,2);f.bones[0].trans[0]=9;f.dirty[0]=1;
        bone_scale::SetPose(f.raw(),0,Scale(2));bone_scale::CaptureUndo(f.raw());bone_scale::SetPose(f.raw(),0,Scale(3));
        int frame=20;FailureSweep(f,frame,false);nh::ModelEdit edit;
        Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready,"prepare pose undo");
        f.bones[0].trans[0]=10;const auto stale=f.Digest();Check(!PublishNoAllocation(edit,frame)&&f.Digest()==stale,"stale pose refuses publication");
        f.bones[0].trans[0]=9;bone_scale::SetPose(f.raw(),0,Scale(4));Check(!edit.IsCurrent(frame),"stale scale side table refuses publication");
        bone_scale::SetPose(f.raw(),0,Scale(3));
        Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"pose undo publishes without allocation");
        Check(f.bones[0].trans[0]==2&&f.dirty[0]==0&&bone_scale::Pose(f.raw(),0)==Scale(2),"pose and scale restored together");
        Check(frame==(type==3?7:20)&&f.m->undoState[0]==0,"pose undo frame and cursor");
        Check(!PublishNoAllocation(edit,frame),"publication consumed once");
        FailureSweep(f,frame,true);Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"pose redo publishes without allocation");
        Check(f.bones[0].trans[0]==9&&f.dirty[0]==1&&bone_scale::Pose(f.raw(),0)==Scale(3),"redo restores displaced pose and scale");
    }
}
void KeysAndChain(){
    for(bool wrap:{false,true}){Fixture f;const unsigned latest=wrap?0:2,older=wrap?29:1;
        f.Entry(older,4,1);f.Entry(latest,2,2);f.m->undoState[0]=f.m->undoState[1]=latest;f.m->boneKeys[3].position[0]=3;
        int frame=30;FailureSweep(f,frame,false);nh::ModelEdit edit;
        Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"whole type-4 chain publishes together");
        Check(f.m->boneKeys[3].position[0]==1&&f.m->undoState[0]==(older+29)%30,"chain undo includes wrapped ring");
        Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"whole chain redo publishes together");
        Check(f.m->boneKeys[3].position[0]==3&&f.m->undoState[0]==latest,"redo captures each intermediate chain state");
    }
    Fixture f;f.Entry(1,2,2);auto* key=static_cast<mdl::BoneKeySnapshot*>(f.m->undoRings[0].slots[1].auxiliaryPose);
    key->keyIndex=32;const auto before=f.Digest();nh::ModelEdit edit;
    Check(edit.Prepare(f.raw(),0,false)==nh::Result::Invalid&&f.Digest()==before,"out-of-bounds key rejected before mutation");
    key->keyIndex=3;Check(edit.Prepare(f.raw(),0,false)==nh::Result::Ready,"valid replacement prepares");
    key->key.position[0]=19;int frame=0;Check(!PublishNoAllocation(edit,frame),"in-place source snapshot change is stale");
}
void Bake(){
    Fixture f;f.Entry(1,5,2);auto& e=f.m->undoRings[0].slots[1];e.reserved0=21;e.reserved1=6;e.bonePose[0].reserved[0]=1;
    f.m->boneKeys[3].position[0]=8;bone_scale::SetKey(f.raw(),3,Scale(2));bone_scale::CaptureUndo(f.raw());bone_scale::SetKey(f.raw(),3,Scale(4));
    int frame=30;FailureSweep(f,frame,false);nh::ModelEdit edit;
    Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"bake undo publishes");
    Check(f.m->maxFrame==21&&f.m->searchCursor==6&&f.bones[0].physicsDisabled==1&&bone_scale::Key(f.raw(),3)==Scale(2),"bake metadata physics and scale restore together");
    Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"bake redo publishes");
    Check(f.m->maxFrame==99&&f.m->searchCursor==5&&f.bones[0].physicsDisabled==0&&f.m->boneKeys[3].position[0]==8&&bone_scale::Key(f.raw(),3)==Scale(4),"bake redo restores all displaced data");
}
void Deletion(){
    Fixture f;f.m->morphKeys[0].next=1;f.m->morphKeys[1].frame=10;f.m->morphKeys[1].value=.75f;f.m->morphKeys[1].allocated=1;
    f.m->displayKeys[0].next=1;f.m->displayKeys[1].frame=10;f.m->displayKeys[1].allocated=1;f.m->displayKeys[1].ikStates[0]=0;
    f.m->displayKeys[1].selectorStates[0].modelIndex=7;f.m->displayKeys[1].selectorStates[0].boneIndex=1;
    DeleteMarkedModelKeys(f.raw(),10);Check(f.m->undoRings[0].slots[f.m->undoState[0]].operation==7,"real deletion produces type-7 history");
    int frame=15;FailureSweep(f,frame,false);nh::ModelEdit edit;
    Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"deletion undo publishes");
    Check(f.m->morphKeys[1].value==.75f&&f.m->morphKeys[1].frame==10&&f.m->displayKeys[1].frame==10&&f.m->displayKeys[1].ikStates[0]==0&&f.m->displayKeys[1].selectorStates[0].modelIndex==7,"morph display IK and selector snapshots restored");
    auto* ik=f.m->displayKeys[1].ikStates;auto* selectors=f.m->displayKeys[1].selectorStates;
    FailureSweep(f,frame,true);Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"deletion redo publishes");
    Check(f.m->morphKeys[1].frame==0&&f.m->displayKeys[1].frame==0&&f.m->displayKeys[1].ikStates==ik&&f.m->displayKeys[1].selectorStates==selectors,"redo preserves live payload ownership");
}
void EmptyAndCycle(){
    Fixture f;int frame=9;const auto before=f.Digest();
    Check(!TryUndoModelEdit(f.raw(),&frame)&&f.Digest()==before,"empty native undo preserves dirty and availability flags");
    for(unsigned i=0;i<30;++i)f.Entry(i,4,float(i));
    nh::ModelEdit edit;const auto cyclic=f.Digest();
    Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Invalid&&f.Digest()==cyclic,"cyclic chain rejected as one unit");
}
void FreeCurves(){
    Fixture f;bone_curve::Tracks tracks;std::string error;
    for(unsigned c=0;c<9;++c){animation_curve::Key a,b;b.frame=10;a.value=b.value=c>=6?1:0;
        a.tangent=b.tangent=animation_curve::Tangent::Free;if(c==0){b.value=10;a.outSlope=2;}
        tracks[c].keys={a,b};}
    Check(bone_curve::Write(f.raw(),0,tracks,error),"real free curve writer prepares source");
    f.Entry(1,2,0);auto& e=f.m->undoRings[0].slots[1];undo_storage::Free(e.auxiliaryPose);e.dirty=32;
    auto* saved=static_cast<mdl::BoneKeySnapshot*>(std::calloc(32,sizeof(mdl::BoneKeySnapshot)));e.auxiliaryPose=saved;
    for(int i=0;i<32;++i)saved[i]={i,f.m->boneKeys[i]};
    bone_scale::CaptureUndo(f.raw());tracks[0].keys[1].value=18;
    Check(bone_curve::Write(f.raw(),0,tracks,error),"real free curve writer produces edited state");
    int frame=10;FailureSweep(f,frame,false);nh::ModelEdit edit;
    Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"free curve undo publishes without allocation");
    bone_curve::Tracks read;Check(bone_curve::Read(f.raw(),0,read)&&read[0].keys.back().value==10,"undo restores authored curve and native mirror together");
    Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"free curve redo publishes without allocation");
    Check(bone_curve::Read(f.raw(),0,read)&&read[0].keys.back().value==18,"redo restores authored curve");
}
void Scatter(){
    Fixture f;f.m->boneCount=0;f.m->ikChainCount=0;f.m->boneOrderCount=0;
    animation_curve::Track source;animation_curve::Key a,b;b.frame=10;b.value=1;a.outSlope=.2;b.inSlope=0;
    a.tangent=b.tangent=animation_curve::Tangent::Free;source.keys={a,b};std::string error;
    const auto id=morph_curve::StableId(0,f.morphs[0].name);
    Check(morph_curve::Write(f.raw(),{{id,source}},error),"real morph writer creates scatter source");
    const auto oldPool=std::vector<mdl::MorphKey>(f.m->morphKeys,f.m->morphKeys+16);
    auto app=std::make_unique<MMDApp>();::new (static_cast<void*>(&app->state)) MMDAppState{};app->ModelSlot(0)=f.raw();app->SelectedModelSlot()=0;
    app->MainWindow()=CreateWindowExW(0,L"STATIC",L"history test",WS_OVERLAPPED,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(app->MainWindow()!=nullptr,"hidden scatter owner");
    sequence_scatter::Source selected;sequence_scatter::Plan plan;sequence_scatter::Settings settings;
    settings.first=20;settings.last=45;settings.gapMean=5;settings.gapVariance=0;settings.speedVariance=0;
    Check(sequence_scatter::Capture(f.raw(),selected,error),"real scatter reads selected source");
    Check(sequence_scatter::Prepare(selected,settings,plan,error)&&plan.copies>0,"real scatter builds placements");
    Check(sequence_scatter::Apply(*app,selected,plan,error),"real scatter creates type-6 history");
    Check(f.m->undoRings[0].slots[f.m->undoState[0]].operation==6,"scatter publishes native ring entry");
    const auto placed=std::vector<mdl::MorphKey>(f.m->morphKeys,f.m->morphKeys+16);
    int frame=app->CurrentFrame();FailureSweep(f,frame,false);nh::ModelEdit edit;
    Check(edit.Prepare(f.raw(),frame,false)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"scatter undo publishes without allocation");
    Check(!std::memcmp(f.m->morphKeys,oldPool.data(),oldPool.size()*sizeof(mdl::MorphKey)),"scatter undo restores whole source pool");
    animation_curve::Track read;Check(morph_curve::Read(f.raw(),0,read,error)&&read.keys.size()==2&&read.keys.front().outSlope==.2,"scatter undo restores original authored tangent");
    FailureSweep(f,frame,true);Check(edit.Prepare(f.raw(),frame,true)==nh::Result::Ready&&PublishNoAllocation(edit,frame),"scatter redo publishes without allocation");
    Check(!std::memcmp(f.m->morphKeys,placed.data(),placed.size()*sizeof(mdl::MorphKey)),"scatter redo restores whole placed pool");
    Check(morph_curve::Read(f.raw(),0,read,error)&&read.keys.size()>2,"scatter redo restores placed curves");
    DestroyWindow(app->MainWindow());app->MainWindow()=nullptr;app->ModelSlot(0)=nullptr;
}
void FailedNativeCommands(){
    Fixture f;auto app=std::make_unique<MMDApp>();::new (static_cast<void*>(&app->state)) MMDAppState{};
    app->ModelSlot(0)=f.raw();app->SelectedModelSlot()=0;app->CurrentFrame()=9;
    app->MainWindow()=CreateWindowExW(0,L"STATIC",L"history commands",WS_OVERLAPPED,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(app->MainWindow()!=nullptr,"hidden native command owner");
    for(unsigned command:{400u,401u}){const auto before=f.Digest();
        CmdControl400(app.get(),app->MainWindow(),static_cast<std::uint16_t>(command),0);
        Check(f.Digest()==before&&app->SceneModified()==0&&app->CurrentFrame()==9,"empty undo/redo command preserves scene dirty and history flags");
    }
    f.Entry(1,1,2);const auto before=f.Digest();
    failAfter=0;CmdControl400(app.get(),app->MainWindow(),400,0);failAfter=-1;
    Check(f.Digest()==before&&app->SceneModified()==0&&app->CurrentFrame()==9,"allocation failure in real undo command leaves scene unmodified");
    DestroyWindow(app->MainWindow());app->MainWindow()=nullptr;app->ModelSlot(0)=nullptr;
}
#include "scene_binding_history_checks.inc"
void RemovalBindings(){
    using namespace plugins;
    Fixture deleted,peer; auto app=std::make_unique<MMDApp>();::new (static_cast<void*>(&app->state)) MMDAppState{};
    app->ModelSlot(3)=deleted.raw();app->ModelSlot(7)=peer.raw();
    deleted.m->comboSelIndex=1;deleted.m->comboSelIndex2=1;
    peer.m->comboSelIndex=2;peer.m->comboSelIndex2=2;
    mdl::BoneOrderEntry order{};order.linkedModel=3;order.linkedBone=17;
    peer.m->boneOrderTable=&order;
    for(int i=0;i<4;++i)peer.m->displayKeys[i].selectorStates[0]={-1,0};
    peer.m->displayKeys[2].selectorStates[0]={3,23};
    auto* camera=mdl::KeyPoolCreate<mdl::CameraKey>(4);app->CameraKeys()=camera;
    for(int i=0;i<4;++i)camera[i].parentModel=-1;
    camera[1].parentModel=3;camera[1].parentBone=31;
    app->CameraParentModel()=3;app->CameraParentBone()=37;
    mdl::AccessoryRecord accessory{},later{};accessory.order=2;later.order=3;
    accessory.parentModel=3;accessory.parentBone=41;later.parentModel=-1;
    app->AccessorySlot(11)=&accessory;app->AccessorySlot(12)=&later;
    auto* keys=mdl::KeyPoolCreate<mdl::AccessoryKey>(4);app->AccessoryKeys(11)=keys;
    for(int i=0;i<4;++i)keys[i].parentModel=-1;
    keys[2].parentModel=3;keys[2].parentBone=43;keys[2].visible=1;keys[2].scale=4.5f;
    auto binding=CaptureModelRemovalBindings(*app,3);
    const auto original=peer.Digest();
    const auto unchanged=[&]{return peer.Digest()==original&&order.linkedModel==3&&order.linkedBone==17&&
        camera[1].parentModel==3&&camera[1].parentBone==31&&app->CameraParentModel()==3&&app->CameraParentBone()==37&&
        accessory.parentModel==3&&accessory.parentBone==41&&keys[2].parentModel==3&&keys[2].parentBone==43&&keys[2].visible==1;};
    {
        auto change=CaptureModelRemovalBindings(*app,3);std::weak_ptr<HistoryChange> weak=change;
        std::unique_ptr<PreparedHistoryChange> prepared;
        Check(change->Prepare(true,prepared)==MMS_OK,"prepare separately owned binding candidate");change.reset();
        Check(!weak.expired()&&prepared->IsCurrent()&&unchanged(),"binding candidate retains source change");
        prepared.reset();Check(weak.expired()&&unchanged(),"canceling binding candidate releases source without publishing");
    }
    // Capture and reservation fail before changing even a single binding.
    for(long limit=0;limit<4096;++limit){std::shared_ptr<HistoryChange> captured;bool memory=false;
        failAfter=limit;try{captured=CaptureModelRemovalBindings(*app,3);}catch(const std::bad_alloc&){memory=true;}failAfter=-1;
        Check(unchanged(),"binding capture allocation failure preserves live scene");
        if(captured){Check(limit>3,"binding capture reaches multiple allocations");break;}
        Check(memory,"binding capture reports allocation failure");Check(limit<4095,"binding capture sweep terminates");
    }
    StorageStore storage;SharedHistory history(storage);std::unique_ptr<SharedHistory::NativeTransaction> tx;
    uint64_t revision=0;history.Revision(revision);
    for(long limit=0;limit<4096;++limit){failAfter=limit;const auto result=history.PrepareNative("delete bindings",binding,tx);failAfter=-1;
        Check(unchanged()&&history.UndoCount()==0,"history prepare failure leaves bindings and cursor");
        if(result==MMS_OK)break;Check(result==MMS_E_MEMORY&&limit<4095,"history preparation failure is bounded");
    }
    failAfter=0;const auto committed=history.CommitNative(std::move(tx));failAfter=-1;
    Check(committed==MMS_OK,"binding publication and journal append allocate nothing");
    Check(order.linkedModel==-1&&order.linkedBone==0&&peer.m->displayKeys[2].selectorStates[0].modelIndex==-1&&
        camera[1].parentModel==-1&&app->CameraParentModel()==-1&&accessory.parentModel==-1&&
        keys[2].parentModel==-1&&keys[2].parentBone==0&&!keys[2].visible,"remove clears all incoming native bindings");
    Check(peer.m->comboSelIndex==1&&peer.m->comboSelIndex2==1&&keys[2].scale==4.5f,"remove fixes ordering and preserves unrelated accessory values");
    // A pool/owner mismatch is rejected before old patch addresses are read.
    app->CameraKeys()=nullptr;
    Check(history.History(false)==MMS_E_STALE&&history.UndoCount()==1,"replaced camera pool refuses stale binding history");
    app->CameraKeys()=camera;
    auto* selectors=peer.m->displayKeys[2].selectorStates;peer.m->displayKeys[2].selectorStates=nullptr;
    Check(history.History(false)==MMS_E_STALE,"replaced nested selector storage refuses history");peer.m->displayKeys[2].selectorStates=selectors;
    app->AccessorySlot(11)=nullptr;Check(history.History(false)==MMS_E_STALE,"absent incoming attachment owner refuses history");app->AccessorySlot(11)=&accessory;
    failAfter=0;const auto failedUndo=history.History(false);failAfter=-1;
    Check(failedUndo==MMS_E_MEMORY&&history.UndoCount()==1&&order.linkedModel==-1,"undo allocation failure preserves bindings");
    Check(history.History(false)==MMS_OK&&unchanged(),"undo restores all original incoming bindings and order");
    Check(history.History(true)==MMS_OK&&order.linkedModel==-1,"redo clears native bindings again");
    Check(history.History(false)==MMS_OK&&unchanged(),"second undo is lossless");
    auto accessoryOrder=CaptureAccessoryRemovalOrder(*app,11);
    Check(history.PrepareNative("delete accessory order",accessoryOrder,tx)==MMS_OK&&history.CommitNative(std::move(tx))==MMS_OK&&later.order==2,"accessory removal closes display-order gap");
    Check(history.History(false)==MMS_OK&&later.order==3,"accessory deletion undo restores display order");
    // Retiring an object invalidates even the same pointer/slot combination.
    ForgetSceneObject(peer.raw());
    std::unique_ptr<PreparedHistoryChange> candidate;
    Check(binding->Prepare(true,candidate)==MMS_E_STALE,"retired owner identity prevents pointer reuse");
    history.Reset();history.Collect();binding.reset();accessoryOrder.reset();
    ForgetSceneObject(&accessory);ForgetSceneObject(&later);ForgetSceneObject(deleted.raw());
    mdl::KeyPoolDestroy(app->CameraKeys());mdl::KeyPoolDestroy(app->AccessoryKeys(11));
    app->ModelSlot(3)=app->ModelSlot(7)=nullptr;app->AccessorySlot(11)=app->AccessorySlot(12)=nullptr;peer.m->boneOrderTable=nullptr;
    RemovalBindingsGrowth();RemovalBindingsBorrowedPool();RemovalBindingsBatch();
}
struct NativeRingChange : plugins::HistoryChange {
    unsigned char* model;int& frame;
    NativeRingChange(unsigned char* m,int& f):model(m),frame(f){}
    struct Candidate:plugins::PreparedHistoryChange {
        nh::ModelEdit edit;int& frame;
        explicit Candidate(int& f):frame(f){}
        bool IsCurrent()const noexcept override{return edit.IsCurrent(frame);}
        void Publish()noexcept override{Check(edit.Publish(frame),"real native ring publishes inside shared journal");}
    };
    MmsResult Prepare(bool forward,std::unique_ptr<plugins::PreparedHistoryChange>& out)override{
        auto next=std::make_unique<Candidate>(frame);const auto r=next->edit.Prepare(model,frame,forward);
        if(r!=nh::Result::Ready)return r==nh::Result::Memory?MMS_E_MEMORY:MMS_E_STALE;
        out=std::move(next);return MMS_OK;
    }
    uint64_t RetainedBytes()const noexcept override{return sizeof(*this);}
};
void CrossModelJournal(){
    Fixture a,b;int frame=9;
    a.Entry(1,1,2);a.bones[0].trans[0]=7;b.Entry(1,1,3);b.bones[0].trans[0]=11;
    // Produce actual redo entries using the production native recovery path.
    for(auto* f:{&a,&b}){nh::ModelEdit candidate;Check(candidate.Prepare(f->raw(),frame,false)==nh::Result::Ready&&candidate.Publish(frame),"native cross-model source before state");}
    plugins::StorageStore storage;plugins::SharedHistory history(storage);
    for(auto* f:{&a,&b}){std::unique_ptr<plugins::SharedHistory::NativeTransaction> tx;
        Check(history.PrepareNative("model pose",std::make_shared<NativeRingChange>(f->raw(),frame),tx)==MMS_OK,"prepare real model in common journal");
        failAfter=0;const auto r=history.CommitNative(std::move(tx));failAfter=-1;Check(r==MMS_OK,"real model plus journal publishes without allocation");}
    Check(a.bones[0].trans[0]==7&&b.bones[0].trans[0]==11,"both real models edited");
    Check(history.History(false)==MMS_OK&&b.bones[0].trans[0]==3&&a.bones[0].trans[0]==7,"last edited model undoes first");
    Check(history.History(false)==MMS_OK&&a.bones[0].trans[0]==2,"earlier model undoes second");
    Check(history.History(true)==MMS_OK&&a.bones[0].trans[0]==7,"first model redoes first");
    Check(history.History(true)==MMS_OK&&b.bones[0].trans[0]==11,"second model redoes second");
}
}
#include "history_physics_checks.inc"
#include "history_physics_exchange_checks.inc"
#include "physics_import_checks.inc"
#include "model_physics_resource_checks.inc"
#include "import_texture_cache_checks.inc"
#include "accessory_import_checks.inc"
#include "private_import_history_checks.inc"
#include "scene_object_history_checks.inc"
#include "scene_object_budget_checks.inc"
#include "scene_object_insertion_checks.inc"
#include "native_pose_history_checks.inc"
#include "scene_resource_budget_checks.inc"
#include "undo_storage_checks.inc"
#include "shared_history_applied_checks.inc"
#include "native_pose_scope_checks.inc"
#include "native_history_command_checks.inc"
#include "native_pose_axis_checks.inc"
#include "native_pose_command_checks.inc"
#include "native_rotation_reset_checks.inc"
#include "native_pose_numeric_checks.inc"
#include "bone_curve_authoring_checks.inc"
#include "bone_scale_authoring_checks.inc"
#include "bone_key_pool_growth_checks.inc"
#include "native_bone_registration_checks.inc"
#include "native_bone_transform_checks.inc"
#include "native_bone_interpolation_checks.inc"
#include "native_bone_evaluation_checks.inc"
#include "native_display_key_checks.inc"
#include "native_display_payload_checks.inc"
#include "native_bone_delete_target_checks.inc"
#include "native_display_delete_target_checks.inc"
#include "native_display_key_move_checks.inc"
#include "native_bone_key_move_checks.inc"
#include "native_morph_key_checks.inc"
#include "native_morph_key_move_checks.inc"
#include "native_morph_delete_target_checks.inc"
#include "native_morph_registration_checks.inc"
#include "native_morph_text_checks.inc"
#include "native_display_registration_checks.inc"
#include "native_global_registration_checks.inc"
#include "native_global_key_delete_checks.hpp"
#include "native_global_key_move_checks.inc"
#include "native_global_delete_target_checks.inc"
#include "native_camera_reset_checks.inc"
#include "native_camera_numeric_checks.inc"
#include "native_camera_axis_checks.inc"
#include "native_camera_text_checks.inc"
#include "native_light_text_checks.inc"
#include "native_fov_text_checks.inc"
#include "native_camera_projection_checks.inc"
#include "native_camera_interpolation_checks.inc"
#include "native_camera_multiply_checks.inc"
#include "native_accessory_registration_checks.inc"
#include "native_accessory_text_checks.inc"
#include "native_accessory_flag_checks.inc"
#include "native_shadow_parameter_checks.inc"
#include "native_grid_display_checks.inc"
#include "native_black_background_checks.inc"
#include "native_projected_shadow_checks.inc"
#include "native_model_key_checks.inc"
#include "native_model_delete_target_checks.inc"
#include "native_model_key_move_checks.inc"
#include "native_unused_key_checks.inc"
#include "native_unused_display_checks.inc"
#include "native_unused_curve_checks.inc"
#include "native_model_range_checks.inc"
#include "native_object_command_checks.inc"
#include "native_accessory_settings_checks.inc"
#include "native_model_order_checks.inc"
#include "native_vpd_import_checks.inc"
#include "native_vmd_import_checks.inc"
#include "native_shadow_ambient_checks.inc"
#include "native_shadow_slider_checks.inc"
#include "native_fov_slider_checks.inc"
#include "native_light_slider_checks.inc"
#include "native_morph_slider_checks.inc"
#include "native_morph_reset_checks.inc"
#include "native_slider_readout_checks.inc"
#include "native_history_mode_checks.inc"
#include "negative_global_delete_target_checks.inc"
#include "negative_model_delete_target_checks.inc"
#include "native_selection_checks.inc"
#include "native_signed_delete_admission_checks.inc"
#include "native_signed_delete_model_checks.inc"
#include "native_signed_key_move_checks.inc"
#include "native_key_move_source_checks.inc"
#include "native_signed_gesture_checks.inc"
#include "native_bulk_timeline_checks.inc"
#include "native_signed_delete_command_checks.inc"
#include "native_signed_delete_keyboard_checks.inc"
#include "native_signed_delete_model_command_checks.inc"
#include "native_signed_delete_selector_checks.inc"
#include "native_signed_delete_context_checks.inc"
#include "native_global_delete_budget_checks.inc"
#include "native_model_delete_budget_checks.inc"
#include "native_signed_delete_budget_checks.inc"
#include "native_frame_line_checks.inc"
#include "native_key_paste_checks.inc"
#include "native_morph_paste_checks.inc"
#include "native_display_paste_checks.inc"
#include "native_global_paste_tracks_checks.inc"
#include "native_accessory_paste_checks.inc"
#include "native_global_paste_checks.inc"
#include "native_global_copy_failure_checks.inc"
#include "native_global_copy_snapshot_checks.inc"
#include "native_negative_copy_result_checks.inc"
#include "native_negative_copy_source_checks.inc"
#include "native_model_copy_snapshot_checks.inc"
#include "native_frame_copy_batch_checks.inc"
#include "native_global_paste_payload_checks.inc"
#include "native_signed_paste_frame_checks.inc"
#include "native_signed_paste_authoring_checks.inc"
#include "native_signed_paste_command_checks.inc"
#include "native_gravity_paste_checks.inc"
#include "native_morph_paste_part_checks.inc"
#include "native_model_paste_family_checks.inc"
#include "native_model_delete_record_owner_checks.inc"
#include "native_model_paste_checks.inc"
#include "native_model_paste_payload_checks.inc"
#include "native_global_source_checks.inc"
#include "native_vmd_decode_checks.inc"
#include "native_vmd_global_checks.inc"
#include "native_model_vmd_checks.inc"
#include "native_model_source_checks.inc"
#include "native_vmd_accessory_checks.inc"
#include "native_viewport_history_checks.inc"
#include "native_track_registration_checks.inc"
#include "native_global_sparse_registration_checks.inc"
#include "native_accessory_sparse_registration_checks.inc"
#include "native_gravity_sparse_registration_checks.inc"
#include "native_bone_curve_sync_checks.inc"
#include "native_frame_line_curve_checks.inc"
#include "native_frame_retime_edges_checks.inc"
#include "native_legacy_global_retime_checks.inc"
#include "native_numpad_view_checks.inc"
#include "native_camera_hud_history_checks.inc"
#include "native_accessory_hud_history_checks.inc"
#include "native_accessory_parent_history_checks.inc"
#include "native_accessory_parent_batch_checks.inc"
#include "native_accessory_parent_legacy_checks.inc"
#include "native_model_hud_history_checks.inc"
#include "native_numpad_dispatch_checks.inc"
#include "native_model_viewport_history_checks.inc"
#include "native_same_model_follow_checks.inc"
#include "native_curve_write_checks.inc"
#include "native_morph_curve_write_checks.inc"
#include "native_morph_category_checks.inc"
#include "native_model_multiply_checks.inc"
#include "native_morph_tools_checks.inc"
#include "native_physics_mode_checks.inc"
#include "native_floor_history_checks.inc"
#include "native_audio_history_checks.inc"
#include "native_audio_format_checks.inc"
#include "native_model_outline_checks.inc"
#include "native_model_outline_ui_checks.inc"
#include "native_model_outline_color_checks.inc"
#include "native_model_names_checks.inc"
#include "native_model_toon_checks.inc"
#include "native_texture_reload_checks.inc"
#include "native_model_source_path_checks.inc"
#include "native_model_source_save_checks.inc"
#include "native_model_physics_checks.inc"
#include "native_model_physics_preparation_checks.inc"
#include "native_model_physics_ui_checks.inc"
#include "native_model_names_persistence_checks.inc"
#include "native_model_adaptation_names_checks.inc"
#include "native_model_adaptation_identity_checks.inc"
#include "native_toon_resolution_checks.inc"
#include "native_bone_curve_write_checks.inc"
#include "native_physics_toggle_checks.inc"
#include "native_center_offset_checks.inc"
#include "native_morph_vmd_curves_checks.inc"
#include "native_bone_vmd_curves_checks.inc"
#include "native_model_vmd_curves_checks.inc"
#include "native_camera_follow_checks.inc"
#include "native_camera_parent_history_checks.inc"
#include "native_camera_parent_model_history_checks.inc"
#include "retained_bookkeeping_checks.inc"
#include "native_scene_identity_allocation_checks.inc"
#include "plugins/history_publication_signal_checks.inc"
#include "native_bone_copy_authoring_checks.inc"
#include "native_morph_copy_authoring_checks.inc"
#include "native_model_copy_authoring_checks.inc"
#include "native_global_copy_authoring_checks.inc"
#include "native_global_copy_authoring_command_checks.inc"
#include "animation_curve_signed_checks.inc"
#include "native_negative_authoring_checks.inc"
#include "native_negative_key_data_checks.inc"
#include "native_camera_sampling_checks.inc"
#include "native_negative_seek_parity_checks.inc"
#include "native_negative_sampling_checks.inc"
#include "model_motion_bake_checks.inc"
int main(int argc,char** argv){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(argc==2&&!std::strcmp(argv[1],"--object-command-only")) {
        NativeObjectCommandChecks();
        std::printf("PASS native object commands: %u checks\n",checks);
        return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-motion-ordinary-only")) {
        model_motion_bake_checks::OrdinaryHistory();std::printf("PASS ordinary model motion bake: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-motion-bake-only")) {
        model_motion_bake_checks::Run();std::printf("PASS model motion bake: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-sampling-only")) {
        NativeNegativeSamplingChecks();std::printf("PASS negative sampling: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--native-camera-sampling-only")) {
        NativeCameraSamplingChecks();std::printf("PASS native camera sampling: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-seek-parity-only")) {
        NativeNegativeSeekParityChecks();std::printf("PASS negative seek parity: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--animation-curve-signed-only")) {
        AnimationCurveSignedChecks();std::printf("PASS signed curve core: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-authoring-only")) {
        NativeNegativeAuthoringChecks();std::printf("PASS negative authoring representation: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-key-data-only")) {
        NativeNegativeKeyDataChecks();std::printf("PASS negative key storage: %u checks\n",checks);return 0;
    }
    if(argc>=2&&!std::strcmp(argv[1],"--signed-delete-keyboard-child")) {
        if(argc!=3) {
            std::fprintf(stderr,"FAIL signed keyboard child requires its private desktop name\n");
            return 2;
        }
        return NativeSignedDeleteKeyboardChild(argv[2])?0:2;
    }
    if(argc==2&&!std::strcmp(argv[1],"--property-history-signal-only")) {
        HistoryPublicationSignalChecks();std::printf("PASS property history signal: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--black-background-only")) {
        NativeBlackBackgroundChecks();std::printf("PASS black background: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--import-textures-only")) {
        ImportTextureCacheChecks();std::printf("PASS import textures: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--import-texture-disk-cache-only")) {
        ImportTextureDiskCacheChecks();std::printf("PASS import texture disk cache: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--toon-resolution-only")) {
        NativeToonResolutionChecks();std::printf("PASS native toon resolution: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-toon-only")) {
        NativeModelToonChecks();std::printf("PASS native model toon: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--texture-reload-only")) {
        NativeTextureReloadChecks();std::printf("PASS native texture reload: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-source-path-only")) {
        NativeModelSourcePathChecks();std::printf("PASS native model source path: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-source-save-only")) {
        NativeModelSourceSaveChecks();std::printf("PASS native model source save: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-physics-only")) {
        NativeModelPhysicsChecks();std::printf("PASS native model physics: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-physics-resources-only")) {
        ModelPhysicsResourceChecks();std::printf("PASS model physics resources: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-physics-preparation-only")) {
        NativeModelPhysicsPreparationChecks();std::printf("PASS model physics preparation: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-physics-ui-only")) {
        NativeModelPhysicsUiChecks();std::printf("PASS model physics UI: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-names-only")) {
        NativeModelNamesChecks();std::printf("PASS model names: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-names-persistence-only")) {
        NativeModelNamesPersistenceChecks();std::printf("PASS model names persistence: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-adaptation-names-only")) {
        NativeModelAdaptationNamesChecks();std::printf("PASS model adaptation names: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-adaptation-identity-only")) {
        NativeModelAdaptationIdentityChecks();std::printf("PASS model adaptation identity: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--physics-membership-only")) {
        PhysicsRetention(); PhysicsExchangeChecks(); PhysicsImportChecks();
        std::printf("PASS physics membership and import: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--physics-exchange-only")) {
        PhysicsExchangeChecks();std::printf("PASS physics exchange: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--physics-import-replace-only")) {
        PhysicsImportReplaceChecks();std::printf("PASS private physics replacement: %u checks\n",checks);return 0;
    }
    if(argc==3&&!std::strcmp(argv[1],"--compressed-audio")) {
        const auto directory = plugins::Wide(argv[2]);
        NativeCompressedAudioHistoryChecks(directory.c_str());
        std::printf("PASS compressed audio history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--audio-history-only")) {
        NativeAudioHistoryChecks();std::printf("PASS audio history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--audio-format-only")) {
        NativeAudioFormatChecks();std::printf("PASS WAVE formats and history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-outline-only")) {
        NativeModelOutlineChecks();std::printf("PASS model outline: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-outline-ui-only")) {
        NativeModelOutlineUiChecks();std::printf("PASS model outline UI: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-outline-color-only")) {
        NativeModelOutlineColorChecks();std::printf("PASS model outline color: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--physics-mode-only")) {
        NativePhysicsModeChecks();std::printf("PASS physics mode: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--floor-only")) {
        NativeFloorHistoryChecks();std::printf("PASS floor history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-multiply-only")) {
        NativeModelMultiplyChecks();std::printf("PASS model multiply: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-tools-only")) {
        NativeMorphToolsChecks();std::printf("PASS morph tools: %u checks\n",checks);return 0;
    }
    const auto run=[](const char* name,void(*test)()){std::printf("RUN %s\n",name);test();};
    if (argc == 2 && !std::strcmp(argv[1], "--pose-draft-selection")) {
        run("PoseDraftSelectionChecks", PoseDraftSelectionChecks);
        std::puts("PASS bone number draft selection and retry");
        return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--unbound-rotation-only")) {
        wchar_t desktop[128]{}; DWORD bytes=0;
        Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,
            desktop,sizeof desktop,&bytes)&&!_wcsicmp(desktop,L"Default"),
            "unbound-rotation fixture uses only inherited Default desktop");
        run("NativeUnboundRotationChecks",NativeUnboundRotationChecks);
        std::printf("PASS native unbound rotation: %u checks\n",checks);return 0;
    }
    const auto verifyPrivatePoseDesktop = [&] {
        constexpr char prefix[] = "MMS_Rotation_";
        constexpr auto prefixLength = sizeof(prefix) - 1;
        Check(argc == 3 && std::strlen(argv[2]) == prefixLength + 32 &&
            !std::strncmp(argv[2], prefix, prefixLength) &&
            std::strspn(argv[2] + prefixLength, "0123456789abcdef") == 32,
            "private rotation runner supplies its unique desktop name");
        char name[128]{};
        DWORD bytes = 0;
        BOOL input = TRUE;
        const auto desktop = GetThreadDesktop(GetCurrentThreadId());
        Check(desktop && GetUserObjectInformationA(desktop, UOI_NAME, name, sizeof name, &bytes) &&
            !std::strcmp(name, argv[2]) && GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof input, &bytes) && !input,
            "rotation fixture runs on the named non-input desktop");
        std::printf("Verified non-input desktop: %s\n", name);
    };
    if (argc == 3 && !std::strcmp(argv[1], "--pose-axis-only")) {
        verifyPrivatePoseDesktop();
        run("NativePoseAxisChecks", RunNativePoseAxisCases);
        std::printf("PASS native pose axis: %u checks\n", checks);
        return 0;
    }
    if (argc == 3 && !std::strcmp(argv[1], "--pose-command-only")) {
        verifyPrivatePoseDesktop();
        run("NativePoseCommandChecks", NativePoseCommandChecks);
        std::printf("PASS native pose commands: %u checks\n", checks);
        return 0;
    }
    if (argc >= 2 && !std::strcmp(argv[1], "--unbound-rotation-private-desktop")) {
        verifyPrivatePoseDesktop();
        run("NativeUnboundRotationChecks", NativeUnboundRotationChecks);
        std::printf("PASS native unbound rotation: %u checks\n", checks);
        return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--legacy-pose-reset-only")) {
        wchar_t desktop[128]{}; DWORD bytes=0;
        Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,
            desktop,sizeof desktop,&bytes)&&!_wcsicmp(desktop,L"Default"),
            "legacy-pose-reset fixture uses only inherited Default desktop");
        run("NativeLegacyPoseResetChecks",NativeLegacyPoseResetChecks);
        std::printf("PASS native legacy pose reset: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--pose-command-only")) {
        wchar_t desktop[128]{}; DWORD bytes=0;
        Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,
            desktop,sizeof desktop,&bytes)&&!_wcsicmp(desktop,L"Default"),
            "pose-command fixture uses only inherited Default desktop");
        run("NativePoseCommandChecks",NativePoseCommandChecks);
        std::printf("PASS native pose commands: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--pose-axis-only")) {
        run("NativePoseAxisChecks",NativePoseAxisChecks);
        std::printf("PASS native pose axis: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--unused-keys-only")) {
        run("NativeUnusedKeyChecks",NativeUnusedKeyChecks);
        run("NativeUnusedDisplayChecks",NativeUnusedDisplayChecks);
        run("NativeUnusedCurveChecks",NativeUnusedCurveChecks);
        std::printf("PASS native unused keys: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-multiply-only")) {
        run("NativeCameraMultiplyChecks",NativeCameraMultiplyChecks);
        std::printf("PASS native camera multiply: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-category-only")) {
        run("NativeMorphCategoryChecks",NativeMorphCategoryChecks);
        std::printf("PASS native morph category: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-order-only")) {
        run("NativeModelOrderChecks",NativeModelOrderChecks);
        std::printf("PASS native model order history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--physics-toggle-only")) {
        run("NativePhysicsToggleChecks",NativePhysicsToggleChecks);
        std::printf("PASS native physics key toggle: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--center-offset-only")) {
        run("NativeCenterOffsetChecks",NativeCenterOffsetChecks);
        std::printf("PASS native center offset: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--vmd-curves-only")) {
        run("NativeMorphVmdCurvesChecks",NativeMorphVmdCurvesChecks);
        run("NativeBoneVmdCurvesChecks",NativeBoneVmdCurvesChecks);
        run("NativeModelVmdCurvesChecks",NativeModelVmdCurvesChecks);
        std::printf("PASS native model VMD curves: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-vmd-curves-only")) {
        run("NativeMorphVmdCurvesChecks",NativeMorphVmdCurvesChecks);
        std::printf("PASS native morph VMD curves: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-vmd-curves-only")) {
        run("NativeBoneVmdCurvesChecks",NativeBoneVmdCurvesChecks);
        std::printf("PASS native bone VMD curves: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-vmd-curves-only")) {
        run("NativeModelVmdCurvesChecks",NativeModelVmdCurvesChecks);
        std::printf("PASS native model VMD curves integration: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-curve-write-only")) {
        run("NativeBoneCurveWriteChecks",NativeBoneCurveWriteChecks);
        std::printf("PASS native bone curve write: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-curve-write-only")) {
        run("NativeMorphCurveWriteChecks",NativeMorphCurveWriteChecks);
        std::printf("PASS native morph curve write: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--curve-write-only")) {
        run("NativeCurveWriteChecks",NativeCurveWriteChecks);
        std::printf("PASS native curve write: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-settings-only")) {
        run("NativeAccessorySettingsChecks",NativeAccessorySettingsChecks);
        std::printf("PASS accessory settings: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-viewport-only")) {
        run("NativeModelViewportHistoryChecks",NativeModelViewportHistoryChecks);
        std::printf("PASS native model viewport: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-viewport-readout-only")) {
        run("ModelViewportScaleMessageAndHistoryTails",ModelViewportScaleMessageAndHistoryTails);
        std::printf("PASS model viewport readout: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--retained-bookkeeping-only")) {
        run("RetainedBookkeepingChecks",RetainedBookkeepingChecks);
        std::printf("PASS retained owner bookkeeping: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--scene-resource-history-only")) {
        run("SceneResourceBudgetChecks",SceneResourceBudgetChecks);
        run("SceneObjectBudgetChecks",SceneObjectBudgetChecks);
        run("SceneObjectInsertionChecks",SceneObjectInsertionChecks);
        run("RetainedBookkeepingChecks",RetainedBookkeepingChecks);
        run("PrivateImportHistoryChecks",PrivateImportHistoryChecks);
        run("ObjectRetention",ObjectRetention);
        std::printf("PASS scene resource history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--history-command-only")) {
        run("BoundHistoryButtonChecks",BoundHistoryButtonChecks);
        run("BoundHistoryKeyboardChecks",BoundHistoryKeyboardChecks);
        run("BoundHistoryRejectionChecks",BoundHistoryRejectionChecks);
        std::printf("PASS native history commands: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-follow-only")) {
        run("NativeCameraFollowChecks",NativeCameraFollowChecks);
        std::printf("PASS native camera follow: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-only")) {
        run("NativeCameraParentHistoryChecks",NativeCameraParentHistoryChecks);
        std::printf("PASS native camera parent: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-only")) {
        run("NativeCameraParentModelHistoryChecks",NativeCameraParentModelHistoryChecks);
        std::printf("PASS native camera parent model: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-no-parent-recovery-only")) {
        run("NativeCameraParentModelNoParentMappingRecoveryChecks",NativeCameraParentModelNoParentMappingRecoveryChecks);
        std::printf("PASS native camera parent model no-parent mapping recovery: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-accepted-swap-only")) {
        run("NativeCameraParentModelAcceptedMappingSwapChecks",NativeCameraParentModelAcceptedMappingSwapChecks);
        std::printf("PASS native camera parent model accepted mapping swap: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-removal-only")) {
        run("NativeCameraParentModelRemovalChecks",NativeCameraParentModelRemovalChecks);
        std::printf("PASS native camera parent model removal: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-registration-only")) {
        run("NativeCameraParentModelRegistrationChecks",NativeCameraParentModelRegistrationChecks);
        std::printf("PASS native camera parent model registration: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-registration-pair-only")) {
        run("NativeCameraParentModelRegistrationPairChecks",NativeCameraParentModelRegistrationPairChecks);
        std::printf("PASS native camera parent model registration pair: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-registration-pair-out-of-range-only")) {
        run("NativeCameraParentModelRegistrationPairOutOfRangeChecks",NativeCameraParentModelRegistrationPairOutOfRangeChecks);
        std::printf("PASS native camera parent model out-of-range registration pair: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-parent-model-registration-pair-in-range-only")) {
        run("NativeCameraParentModelRegistrationPairInRangeChecks",NativeCameraParentModelRegistrationPairInRangeChecks);
        std::printf("PASS native camera parent model in-range registration pair: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--numpad-only")) {
        run("NativeNumpadViewChecks",NativeNumpadViewChecks);
        run("NativeNumpadDispatchChecks",NativeNumpadDispatchChecks);
        std::printf("PASS native numpad views: %u checks\n",checks);return 0;
    }
    if(argc==2&&(!std::strcmp(argv[1],"--viewport-only")||!std::strcmp(argv[1],"--camera-viewport-only"))) {
        run("NativeViewportHistoryChecks",NativeViewportHistoryChecks);
        if(!std::strcmp(argv[1],"--viewport-only"))run("NativeModelViewportHistoryChecks",NativeModelViewportHistoryChecks);
        std::printf("PASS viewport history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-source-only")) {
        run("NativeModelSourceChecks",NativeModelSourceChecks);
        std::printf("PASS model source: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-vmd-only")) {
        run("NativeVmdAccessoryChecks",NativeVmdAccessoryChecks);
        std::printf("PASS accessory VMD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-vmd-only")) {
        run("NativeModelVmdChecks",NativeModelVmdChecks);
        std::printf("PASS model VMD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-vmd-only")) {
        run("NativeGlobalSourceChecks",NativeGlobalSourceChecks);
        run("NativeVmdDecodeChecks",NativeVmdDecodeChecks);
        run("NativeVmdGlobalChecks",NativeVmdGlobalChecks);
        std::printf("PASS native global VMD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-registration-only")) {
        run("NegativeRegistrationHistoryChecks",NegativeRegistrationHistoryChecks);
        std::printf("PASS negative registration history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--mixed-model-paste-only")) {
        run("NativeMorphPastePartChecks",NativeMorphPastePartChecks);
        run("NativeModelPasteFamilyChecks",NativeModelPasteFamilyChecks);
        run("NativeModelPasteChecks",NativeModelPasteChecks);
        std::printf("PASS native mixed model paste: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--gravity-paste-only")) {
        run("NativeGravityPasteChecks",NativeGravityPasteChecks);
        std::printf("PASS native gravity paste: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-paste-only")) {
        run("NativeGlobalPasteTracksChecks",NativeGlobalPasteTracksChecks);
        run("NativeAccessoryPasteChecks",NativeAccessoryPasteChecks);
        run("NativeGlobalPasteChecks",NativeGlobalPasteChecks);
        run("NativeGravityPasteChecks",NativeGravityPasteChecks);
        std::printf("PASS native global paste: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-copy-failure-only")) {
        run("NativeGlobalCopyFailureChecks",NativeGlobalCopyFailureChecks);
        std::printf("PASS native global copy allocation recovery: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-copy-snapshot-only")) {
        run("NativeGlobalCopySnapshotChecks",NativeGlobalCopySnapshotChecks);
        std::printf("PASS native global copy immutable source: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-copy-result-only")) {
        run("NativeNegativeCopyResultChecks",NativeNegativeCopyResultChecks);
        std::printf("PASS native negative copy result and batch failure: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-copy-authoring-only")) {
        NativeBoneCopyAuthoringChecks();
        std::printf("PASS native bone copy authoring: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-copy-authoring-only")) {
        NativeMorphCopyAuthoringChecks();
        std::printf("PASS native morph copy authoring: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-copy-authoring-only")) {
        NativeModelCopyAuthoringChecks();
        std::printf("PASS native model copy authoring: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-copy-authoring-only")) {
        NativeGlobalCopyAuthoringChecks();
        std::printf("PASS native global copy authoring: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-copy-authoring-command-only")) {
        NativeGlobalCopyAuthoringCommandChecks();
        std::printf("PASS native global copy authoring command: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--frame-copy-batch-only")) {
        NativeFrameCopyBatchChecks();
        std::printf("PASS native frame copy batch: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-copy-snapshot-only")) {
        NativeModelCopySnapshotChecks();
        std::printf("PASS native model copy snapshot: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-copy-source-only")) {
        run("NativeNegativeCopySourceChecks",NativeNegativeCopySourceChecks);
        std::printf("PASS native immutable negative source: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-paste-only")) {
        run("NativeMorphPasteChecks",NativeMorphPasteChecks);
        run("NativeDisplayPasteChecks",NativeDisplayPasteChecks);
        std::printf("PASS native morph and display paste: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--vmd-import-only")) {
        run("NativeVmdImportChecks",NativeVmdImportChecks);
        std::printf("PASS native VMD import admission: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--frame-lines-only")) {
        run("NativeFrameLineChecks",NativeFrameLineChecks);
        run("NativeFrameLineCurveChecks",NativeFrameLineCurveChecks);
        run("NativeFrameRetimeEdgesChecks",NativeFrameRetimeEdgesChecks);
        run("LegacyGlobalRetimeChecks",LegacyGlobalRetimeChecks);
        std::printf("PASS native frame lines: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-frame-retime-only")) {
        run("NativeFrameLineCurveChecks",NativeFrameLineCurveChecks);
        run("NativeFrameRetimeEdgesChecks",NativeFrameRetimeEdgesChecks);
        run("LegacyGlobalRetimeChecks",LegacyGlobalRetimeChecks);
        std::printf("PASS global frame retime: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-frame-retime-edges-only")) {
        run("NativeFrameRetimeEdgesChecks",NativeFrameRetimeEdgesChecks);
        run("LegacyGlobalRetimeChecks",LegacyGlobalRetimeChecks);
        std::printf("PASS global frame retime edges: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--key-paste-only")) {
        run("NativeKeyPasteChecks",NativeKeyPasteChecks);
        std::printf("PASS native key paste: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--history-mode-only")) {
        run("NativeHistoryModeChecks",NativeHistoryModeChecks);
        std::printf("PASS native history modes: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--slider-readout-only")) {
        run("NativeSliderReadoutChecks",NativeSliderReadoutChecks);
        run("NativeFovSliderChecks",NativeFovSliderChecks);
        run("NativeLightSliderChecks",NativeLightSliderChecks);
        run("NativeMorphSliderChecks",NativeMorphSliderChecks);
        std::printf("PASS native slider readout and numerical compatibility: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--light-slider-only")) {
        run("NativeLightSliderChecks",NativeLightSliderChecks);
        std::printf("PASS native light slider: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-reset-only")) {
        run("NativeMorphResetChecks",NativeMorphResetChecks);
        std::printf("PASS native all-morph reset: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-slider-only")) {
        run("NativeMorphSliderChecks",NativeMorphSliderChecks);
        std::printf("PASS native morph slider: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--fov-slider-only")) {
        run("NativeFovSliderChecks",NativeFovSliderChecks);
        std::printf("PASS native FOV slider: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--shadow-slider-only")) {
        run("NativeShadowSliderChecks",NativeShadowSliderChecks);
        std::printf("PASS native shadow slider: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--shadow-ambient-only")) {
        run("NativeShadowAmbientChecks",NativeShadowAmbientChecks);
        std::printf("PASS native shadow ambient: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--vpd-import-only")) {
        run("NativeVpdImportChecks",NativeVpdImportChecks);
        std::printf("PASS native VPD import: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--projected-shadow-only")) {
        run("NativeProjectedShadowChecks",NativeProjectedShadowChecks);
        std::printf("PASS native projected shadow: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--grid-display-only")) {
        run("NativeGridDisplayChecks",NativeGridDisplayChecks);
        std::printf("PASS native grid display: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-text-only")) {
        run("NativeMorphTextChecks",NativeMorphTextChecks);
        std::printf("PASS native morph text: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-projection-only")) {
        run("NativeCameraProjectionChecks",NativeCameraProjectionChecks);
        std::printf("PASS native camera projection: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-flags-only")) {
        run("NativeAccessoryFlagChecks",NativeAccessoryFlagChecks);
        std::printf("PASS native accessory flags: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--shadow-parameters-only")) {
        run("NativeShadowParameterChecks",NativeShadowParameterChecks);
        std::printf("PASS native shadow parameters: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-text-only")) {
        run("NativeAccessoryTextChecks",NativeAccessoryTextChecks);
        std::printf("PASS native accessory text: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--fov-text-only")) {
        run("NativeFovTextChecks",NativeFovTextChecks);
        std::printf("PASS native FOV text: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--light-text-only")) {
        run("NativeLightTextChecks",NativeLightTextChecks);
        std::printf("PASS native light text: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-text-only")) {
        run("NativeCameraTextChecks",NativeCameraTextChecks);
        std::printf("PASS native camera text: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-axis-only")) {
        run("NativeCameraAxisChecks",NativeCameraAxisChecks);
        std::printf("PASS native camera axes: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-numeric-only")) {
        run("NativeCameraNumericChecks",NativeCameraNumericChecks);
        std::printf("PASS native camera numeric: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-reset-only")) {
        run("NativeCameraResetChecks",NativeCameraResetChecks);
        std::printf("PASS native camera reset: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--pose-scope-only")) {
        run("NativePoseScopeChecks",NativePoseScopeChecks);
        std::printf("PASS native pose scope: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--pose-numeric-only")) {
        run("NativePoseNumericChecks",NativePoseNumericChecks);
        std::printf("PASS native numeric pose: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--rotation-reset-only")) {
        run("NativeRotationResetChecks",NativeRotationResetChecks);
        std::printf("PASS native rotation reset: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-interpolation-only")) {
        run("NativeCameraInterpolationChecks",NativeCameraInterpolationChecks);
        std::printf("PASS native camera interpolation: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-interpolation-only")) {
        run("NativeBoneInterpolationChecks",NativeBoneInterpolationChecks);
        std::printf("PASS native bone interpolation: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-curve-sync-only")) {
        run("NativeBoneCurveSyncChecks",NativeBoneCurveSyncChecks);
        std::printf("PASS native bone curve sync: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--sparse-registration-only")) {
        run("NativeTrackRegistrationChecks",NativeTrackRegistrationChecks);
        run("NativeGlobalSparseRegistrationChecks",NativeGlobalSparseRegistrationChecks);
        run("NativeAccessorySparseRegistrationChecks",NativeAccessorySparseRegistrationChecks);
        run("NativeGravitySparseRegistrationChecks",NativeGravitySparseRegistrationChecks);
        std::printf("PASS native sparse registration: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--camera-hud-only")) {
        run("NativeCameraHudHistoryChecks",NativeCameraHudHistoryChecks);
        std::printf("PASS native camera HUD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-parent-only")) {
        run("NativeAccessoryParentHistoryChecks",NativeAccessoryParentHistoryChecks);
        std::printf("PASS native accessory parent history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-parent-batch-only")) {
        run("NativeAccessoryParentBatchChecks", NativeAccessoryParentBatchChecks);
        std::printf("PASS native accessory parent batch: %u checks\n", checks);
        return 0;
    }
    if(argc==3&&!std::strcmp(argv[1],"--facade-parent-source-only")) {
        int nativeCount = 0;
        auto nativeArgs = CommandLineToArgvW(GetCommandLineW(), &nativeCount);
        Check(nativeArgs && nativeCount == 3, "parse absolute Facade source-test path");
        const std::wstring facadePath(nativeArgs[2]);
        LocalFree(nativeArgs);
        NativeAccessoryParentLegacySourceChecks(facadePath.c_str());
        std::printf("PASS ordinary Facade parent source: %u checks\n", checks);
        return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-parent-ordinary-only")) {
        run("OrdinaryAccessoryParentHistory",accessory_parent_checks::OrdinaryUiAndApiHistory);
        std::printf("PASS ordinary accessory parent history: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-hud-core-only")) {
        run("AccessoryHudMathAndHistory",AccessoryHudMathAndHistory);
        run("AccessoryHudCancellationAndFailure",AccessoryHudCancellationAndFailure);
        run("AccessoryHudIdentityAndAdmission",AccessoryHudIdentityAndAdmission);
        std::printf("PASS native accessory HUD core: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--accessory-hud-only")) {
        run("NativeAccessoryHudHistoryChecks",NativeAccessoryHudHistoryChecks);
        std::printf("PASS native accessory HUD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--trackball-only")) {
        run("ModelHudTrackballPress",ModelHudTrackballPress);
        std::printf("PASS native trackball: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-hud-only")) {
        run("NativeModelHudHistoryChecks",NativeModelHudHistoryChecks);
        std::printf("PASS native model HUD: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--same-model-follow-only")) {
        run("NativeSameModelFollowChecks",NativeSameModelFollowChecks);
        std::printf("PASS native same-model follow: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-motion-only")) {
        run("NativeBoneRegistrationChecks",NativeBoneRegistrationChecks);
        run("NativeBoneTransformChecks",NativeBoneTransformChecks);
        run("NativeBoneEvaluationChecks",NativeBoneEvaluationChecks);
        std::printf("PASS native bone motion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-key-move-only")) {
        run("NativeBoneKeyMoveChecks",NativeBoneKeyMoveChecks);
        std::printf("PASS native bone key move: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--display-key-move-only")) {
        run("NativeDisplayKeyMoveChecks",NativeDisplayKeyMoveChecks);
        std::printf("PASS native display key move: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-key-move-only")) {
        run("NativeGlobalKeyMoveChecks",NativeGlobalKeyMoveChecks);
        std::printf("PASS native global key move: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-key-delete-only")) {
        run("NativeGlobalKeyDeleteChecks",NativeGlobalKeyDeleteChecks);
        std::printf("PASS native global key deletion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--delete-target-only")) {
        run("NativeMorphDeleteTargetChecks",NativeMorphDeleteTargetChecks);
        run("NativeGlobalDeleteTargetChecks",NativeGlobalDeleteTargetChecks);
        std::printf("PASS native directional deletion targets: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-delete-target-only")) {
        run("NativeBoneDeleteTargetChecks",NativeBoneDeleteTargetChecks);
        run("NativeDisplayDeleteTargetChecks",NativeDisplayDeleteTargetChecks);
        run("NativeModelDeleteTargetChecks",NativeModelDeleteTargetChecks);
        std::printf("PASS native model directional deletion targets: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bulk-timeline-only")) {
        bulk_timeline_checks::Run();
        std::printf("PASS bulk timeline: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-gesture-only")) {
        signed_gesture_checks::Run();std::printf("PASS signed gesture: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--timeline-selection-only")) {
        NativeTimelineSelectionChecks();std::printf("PASS native timeline selection: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--key-move-source-only")) {
        key_move_source_checks::Run();std::printf("PASS key move source: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-key-move-only")) {
        run("NativeSignedKeyMoveChecks",NativeSignedKeyMoveChecks);
        key_move_source_checks::Run();
        std::printf("PASS signed key movement: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-delete-aggregate-only")) {
        run("NativeSignedDeleteAdmissionChecks",NativeSignedDeleteAdmissionChecks);
        run("NativeModelDeleteRecordOwnerChecks",NativeModelDeleteRecordOwnerChecks);
        run("NativeSignedDeleteModelChecks",NativeSignedDeleteModelChecks);
        run("NativeSignedDeleteCommandChecks",NativeSignedDeleteCommandChecks);
        run("NativeSignedDeleteModelCommandChecks",NativeSignedDeleteModelCommandChecks);
        std::printf("PASS native signed delete aggregate: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-delete-selector-only")) {
        run("NativeSignedDeleteSelectorChecks",NativeSignedDeleteSelectorChecks);
        std::printf("PASS native signed delete selectors: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-delete-context-only")) {
        run("NativeSignedDeleteContextChecks",NativeSignedDeleteContextChecks);
        std::printf("PASS native signed delete context replay: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-delete-keyboard-only")) {
        if(!NativeSignedDeleteKeyboardChecks())return 2;
        std::printf("PASS native signed delete keyboard supervisor: %u checks (child checks reported separately)\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-paste-payload-only")) {
        run("NativeModelPastePayloadChecks",NativeModelPastePayloadChecks);
        std::printf("PASS native model paste payload capture: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-paste-payload-only")) {
        run("NativeGlobalPastePayloadChecks",NativeGlobalPastePayloadChecks);
        std::printf("PASS native global paste payload capture: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-paste-command-only")) {
        run("NativeSignedPasteCommandChecks",NativeSignedPasteCommandChecks);
        std::printf("PASS bound signed paste command: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--signed-paste-frame-only")) {
        run("NativeSignedPasteFrameChecks",NativeSignedPasteFrameChecks);
        run("NativeSignedPasteAuthoringChecks",NativeSignedPasteAuthoringChecks);
        std::printf("PASS native signed paste frame conversion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--scene-identity-allocation-only")) {
        run("NativeSceneIdentityAllocationChecks",NativeSceneIdentityAllocationChecks);
        std::printf("PASS scene identity allocation cancellation: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--delete-budget-only")) {
        run("NativeSceneIdentityAllocationChecks",NativeSceneIdentityAllocationChecks);
        run("NativeGlobalDeleteBudgetChecks",NativeGlobalDeleteBudgetChecks);
        run("NativeModelDeleteBudgetChecks",NativeModelDeleteBudgetChecks);
        run("NativeSignedDeleteBudgetChecks",NativeSignedDeleteBudgetChecks);
        std::printf("PASS native signed deletion preparation budget: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-delete-target-only")) {
        run("NegativeGlobalDeleteTargetChecks",NegativeGlobalDeleteTargetChecks);
        run("NegativeModelDeleteTargetChecks",NegativeModelDeleteTargetChecks);
        std::printf("PASS negative directional deletion targets: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-global-delete-target-only")) {
        run("NegativeGlobalDeleteTargetChecks",NegativeGlobalDeleteTargetChecks);
        std::printf("PASS negative global deletion targets: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--negative-model-delete-target-only")) {
        run("NegativeModelDeleteTargetChecks",NegativeModelDeleteTargetChecks);
        std::printf("PASS negative model deletion targets: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-key-move-only")) {
        run("NativeMorphKeyMoveChecks",NativeMorphKeyMoveChecks);
        std::printf("PASS morph frame-only move: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--morph-key-delete-only")) {
        run("NativeMorphKeyChecks",NativeMorphKeyChecks);
        std::printf("PASS native morph key deletion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-range-only")) {
        run("NativeModelRangeChecks",NativeModelRangeChecks);
        std::printf("PASS model range scaling: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-key-move-only")) {
        run("NativeModelKeyMoveChecks",NativeModelKeyMoveChecks);
        std::printf("PASS model frame-only move: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--model-key-delete-only")) {
        run("NativeModelKeyChecks",NativeModelKeyChecks);
        std::printf("PASS native model key deletion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--global-registration-only")) {
        run("NativeGlobalRegistrationChecks",NativeGlobalRegistrationChecks);
        run("NativeAccessoryRegistrationChecks",NativeAccessoryRegistrationChecks);
        std::printf("PASS native global registration: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--display-payload-only")) {
        run("NativeDisplayPayloadChecks",NativeDisplayPayloadChecks);
        std::printf("PASS native display payload: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--display-motion-only")) {
        run("NativeDisplayKeyChecks",NativeDisplayKeyChecks);
        run("NativeDisplayRegistrationChecks",NativeDisplayRegistrationChecks);
        run("NativeDisplayPasteChecks",NativeDisplayPasteChecks);
        std::printf("PASS native display motion: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--registration-only")) {
        run("NativeMorphRegistrationChecks",NativeMorphRegistrationChecks);
        run("NativeDisplayRegistrationChecks",NativeDisplayRegistrationChecks);
        std::printf("PASS native registration: %u checks\n",checks);return 0;
    }
    if(argc==2&&!std::strcmp(argv[1],"--bone-evaluation-only")) {
        NativeBoneEvaluationChecks();std::printf("PASS native bone evaluation: %u checks\n",checks);return 0;
    }
    if(argc != 1) { std::fprintf(stderr,"Unknown native history test mode\n");return 2; }
    run("NativeVpdImportChecks",NativeVpdImportChecks);
    run("NativeShadowAmbientChecks",NativeShadowAmbientChecks);
    run("NativeShadowSliderChecks",NativeShadowSliderChecks);
    run("NativeFovSliderChecks",NativeFovSliderChecks);
    run("NativeLightSliderChecks",NativeLightSliderChecks);
    run("NativeMorphSliderChecks",NativeMorphSliderChecks);
    run("NativeMorphResetChecks",NativeMorphResetChecks);
    run("NativeSliderReadoutChecks",NativeSliderReadoutChecks);
    run("NativeHistoryModeChecks",NativeHistoryModeChecks);
    run("NegativeGlobalDeleteTargetChecks",NegativeGlobalDeleteTargetChecks);
    run("NegativeModelDeleteTargetChecks",NegativeModelDeleteTargetChecks);
    run("NativeVmdImportChecks",NativeVmdImportChecks);
    run("NativeFrameLineChecks",NativeFrameLineChecks);
    run("NativeFrameLineCurveChecks",NativeFrameLineCurveChecks);
    run("NativeFrameRetimeEdgesChecks",NativeFrameRetimeEdgesChecks);
    run("LegacyGlobalRetimeChecks",LegacyGlobalRetimeChecks);
    run("NativeKeyPasteChecks",NativeKeyPasteChecks);
    run("NativeMorphPasteChecks",NativeMorphPasteChecks);
    run("NativeDisplayPasteChecks",NativeDisplayPasteChecks);
    run("NativeGlobalPasteTracksChecks",NativeGlobalPasteTracksChecks);
    run("NativeAccessoryPasteChecks",NativeAccessoryPasteChecks);
    run("NativeGlobalPasteChecks",NativeGlobalPasteChecks);
    run("NativeGlobalCopyFailureChecks",NativeGlobalCopyFailureChecks);
    run("NativeGlobalCopySnapshotChecks",NativeGlobalCopySnapshotChecks);
    run("NativeNegativeCopyResultChecks",NativeNegativeCopyResultChecks);
    run("NativeNegativeCopySourceChecks",NativeNegativeCopySourceChecks);
    run("NativeModelCopySnapshotChecks",NativeModelCopySnapshotChecks);
    run("NativeFrameCopyBatchChecks",NativeFrameCopyBatchChecks);
    run("NativeBoneCopyAuthoringChecks",NativeBoneCopyAuthoringChecks);
    run("NativeMorphCopyAuthoringChecks",NativeMorphCopyAuthoringChecks);
    run("NativeModelCopyAuthoringChecks",NativeModelCopyAuthoringChecks);
    run("NativeGlobalCopyAuthoringChecks",NativeGlobalCopyAuthoringChecks);
    run("NativeGlobalCopyAuthoringCommandChecks",NativeGlobalCopyAuthoringCommandChecks);
    run("AnimationCurveSignedChecks",AnimationCurveSignedChecks);
    run("NativeNegativeAuthoringChecks",NativeNegativeAuthoringChecks);
    run("NativeNegativeKeyDataChecks",NativeNegativeKeyDataChecks);
    run("NativeCameraSamplingChecks",NativeCameraSamplingChecks);
    run("NativeNegativeSeekParityChecks",NativeNegativeSeekParityChecks);
    run("NativeNegativeSamplingChecks",NativeNegativeSamplingChecks);
    run("NativeGlobalPastePayloadChecks",NativeGlobalPastePayloadChecks);
    run("NativeSignedPasteFrameChecks",NativeSignedPasteFrameChecks);
    run("NativeSignedPasteAuthoringChecks",NativeSignedPasteAuthoringChecks);
    run("NativeSignedPasteCommandChecks",NativeSignedPasteCommandChecks);
    run("NativeGravityPasteChecks",NativeGravityPasteChecks);
    run("NativeMorphPastePartChecks",NativeMorphPastePartChecks);
    run("NativeModelPasteFamilyChecks",NativeModelPasteFamilyChecks);
    run("NativeModelPasteChecks",NativeModelPasteChecks);
    run("NativeGlobalSourceChecks",NativeGlobalSourceChecks);
    run("NativeVmdDecodeChecks",NativeVmdDecodeChecks);
    run("NativeVmdGlobalChecks",NativeVmdGlobalChecks);
    run("NativeModelVmdChecks",NativeModelVmdChecks);
    run("NativeModelSourceChecks",NativeModelSourceChecks);
    run("NativeVmdAccessoryChecks",NativeVmdAccessoryChecks);
    run("NativeViewportHistoryChecks",NativeViewportHistoryChecks);
    run("NativeModelViewportHistoryChecks",NativeModelViewportHistoryChecks);
    run("NativeNumpadViewChecks",NativeNumpadViewChecks);
    run("NativeNumpadDispatchChecks",NativeNumpadDispatchChecks);
    run("NativeTrackRegistrationChecks",NativeTrackRegistrationChecks);
    run("NativeGlobalSparseRegistrationChecks",NativeGlobalSparseRegistrationChecks);
    run("NativeAccessorySparseRegistrationChecks",NativeAccessorySparseRegistrationChecks);
    run("NativeGravitySparseRegistrationChecks",NativeGravitySparseRegistrationChecks);
    run("NativeBoneCurveSyncChecks",NativeBoneCurveSyncChecks);
    run("PhysicsImportChecks",PhysicsImportChecks);
    run("PhysicsExchangeChecks",PhysicsExchangeChecks);
    run("ImportTextureCacheChecks",ImportTextureCacheChecks);
    run("NativeToonResolutionChecks",NativeToonResolutionChecks);
    run("AccessoryImportChecks",AccessoryImportChecks);
    run("PrivateImportHistoryChecks",PrivateImportHistoryChecks);
    run("NativePoseHistoryChecks",NativePoseHistoryChecks);
    run("SceneResourceBudgetChecks",SceneResourceBudgetChecks);
    run("UndoStorageChecks",UndoStorageChecks);
    run("SceneObjectBudgetChecks",SceneObjectBudgetChecks);
    run("RetainedBookkeepingChecks",RetainedBookkeepingChecks);
    run("SceneObjectInsertionChecks",SceneObjectInsertionChecks);
    run("SharedHistoryAppliedChecks",SharedHistoryAppliedChecks);
    run("NativePoseScopeChecks",NativePoseScopeChecks);
    run("NativeHistoryCommandChecks",NativeHistoryCommandChecks);
    run("NativePoseCommandChecks",NativePoseCommandChecks);
    run("NativePoseAxisChecks",NativePoseAxisChecks);
    run("NativeRotationResetChecks",NativeRotationResetChecks);
    run("NativePoseNumericChecks",NativePoseNumericChecks);
    run("BoneCurveAuthoringChecks",BoneCurveAuthoringChecks);
    run("BoneScaleAuthoringChecks",BoneScaleAuthoringChecks);
    run("BoneKeyPoolGrowthChecks",BoneKeyPoolGrowthChecks);
    run("NativeBoneRegistrationChecks",NativeBoneRegistrationChecks);
    run("NativeBoneTransformChecks",NativeBoneTransformChecks);
    run("NativeBoneKeyMoveChecks",NativeBoneKeyMoveChecks);
    run("NativeBoneInterpolationChecks",NativeBoneInterpolationChecks);
    run("NativeBoneEvaluationChecks",NativeBoneEvaluationChecks);
    run("NativeDisplayKeyChecks",NativeDisplayKeyChecks);
    run("NativeDisplayPayloadChecks",NativeDisplayPayloadChecks);
    run("NativeDisplayKeyMoveChecks",NativeDisplayKeyMoveChecks);
    run("NativeBoneDeleteTargetChecks",NativeBoneDeleteTargetChecks);
    run("NativeDisplayDeleteTargetChecks",NativeDisplayDeleteTargetChecks);
    run("NativeMorphKeyChecks",NativeMorphKeyChecks);
    run("NativeMorphKeyMoveChecks",NativeMorphKeyMoveChecks);
    run("NativeMorphDeleteTargetChecks",NativeMorphDeleteTargetChecks);
    run("NativeMorphRegistrationChecks",NativeMorphRegistrationChecks);
    run("NativeMorphTextChecks",NativeMorphTextChecks);
    run("NativeDisplayRegistrationChecks",NativeDisplayRegistrationChecks);
    run("NativeGlobalRegistrationChecks",NativeGlobalRegistrationChecks);
    run("NativeGlobalKeyDeleteChecks",NativeGlobalKeyDeleteChecks);
    run("NativeGlobalKeyMoveChecks",NativeGlobalKeyMoveChecks);
    run("NativeGlobalDeleteTargetChecks",NativeGlobalDeleteTargetChecks);
    run("NativeCameraResetChecks",NativeCameraResetChecks);
    run("NativeCameraNumericChecks",NativeCameraNumericChecks);
    run("NativeCameraAxisChecks",NativeCameraAxisChecks);
    run("NativeCameraTextChecks",NativeCameraTextChecks);
    run("NativeLightTextChecks",NativeLightTextChecks);
    run("NativeFovTextChecks",NativeFovTextChecks);
    run("NativeCameraProjectionChecks",NativeCameraProjectionChecks);
    run("NativeAccessoryTextChecks",NativeAccessoryTextChecks);
    run("NativeAccessoryFlagChecks",NativeAccessoryFlagChecks);
    run("NativeShadowParameterChecks",NativeShadowParameterChecks);
    run("NativeGridDisplayChecks",NativeGridDisplayChecks);
    run("NativeBlackBackgroundChecks",NativeBlackBackgroundChecks);
    run("NativeProjectedShadowChecks",NativeProjectedShadowChecks);
    run("NativeCameraInterpolationChecks",NativeCameraInterpolationChecks);
    run("NativeCameraMultiplyChecks",NativeCameraMultiplyChecks);
    run("NativeAccessoryRegistrationChecks",NativeAccessoryRegistrationChecks);
    run("NativeModelKeyChecks",NativeModelKeyChecks);
    run("NativeModelKeyMoveChecks",NativeModelKeyMoveChecks);
    run("NativeModelDeleteTargetChecks",NativeModelDeleteTargetChecks);
    run("NativeSceneIdentityAllocationChecks",NativeSceneIdentityAllocationChecks);
    run("NativeGlobalDeleteBudgetChecks",NativeGlobalDeleteBudgetChecks);
    run("NativeModelDeleteBudgetChecks",NativeModelDeleteBudgetChecks);
    run("NativeSignedDeleteBudgetChecks",NativeSignedDeleteBudgetChecks);
    run("NativeSignedDeleteAdmissionChecks",NativeSignedDeleteAdmissionChecks);
    run("NativeModelDeleteRecordOwnerChecks",NativeModelDeleteRecordOwnerChecks);
    run("NativeSignedDeleteModelChecks",NativeSignedDeleteModelChecks);
    run("NativeTimelineSelectionChecks",NativeTimelineSelectionChecks);
    run("NativeSignedKeyMoveChecks",NativeSignedKeyMoveChecks);
    key_move_source_checks::Run();
    signed_gesture_checks::Run();
    run("NativeSignedDeleteCommandChecks",NativeSignedDeleteCommandChecks);
    run("NativeSignedDeleteModelCommandChecks",NativeSignedDeleteModelCommandChecks);
    run("NativeSignedDeleteSelectorChecks",NativeSignedDeleteSelectorChecks);
    run("NativeSignedDeleteContextChecks",NativeSignedDeleteContextChecks);
    if(!NativeSignedDeleteKeyboardChecks())return 2;
    run("NativeModelPastePayloadChecks",NativeModelPastePayloadChecks);
    run("NativeUnusedKeyChecks",NativeUnusedKeyChecks);
    run("NativeUnusedDisplayChecks",NativeUnusedDisplayChecks);
    run("NativeUnusedCurveChecks",NativeUnusedCurveChecks);
    run("NativeMorphCategoryChecks",NativeMorphCategoryChecks);
    run("NativeModelMultiplyChecks",NativeModelMultiplyChecks);
    run("NativeMorphToolsChecks",NativeMorphToolsChecks);
    run("NativePhysicsModeChecks",NativePhysicsModeChecks);
    run("NativeFloorHistoryChecks",NativeFloorHistoryChecks);
    run("NativeAudioHistoryChecks",NativeAudioHistoryChecks);
    run("NativeAudioFormatChecks",NativeAudioFormatChecks);
    run("NativeModelOutlineChecks",NativeModelOutlineChecks);
    run("NativeModelOutlineUiChecks",NativeModelOutlineUiChecks);
    run("NativeModelOutlineColorChecks",NativeModelOutlineColorChecks);
    run("NativeModelNamesChecks",NativeModelNamesChecks);
    run("NativeModelToonChecks",NativeModelToonChecks);
    run("NativeTextureReloadChecks",NativeTextureReloadChecks);
    run("NativeModelSourcePathChecks",NativeModelSourcePathChecks);
    run("NativeModelSourceSaveChecks",NativeModelSourceSaveChecks);
    run("NativeModelPhysicsChecks",NativeModelPhysicsChecks);
    run("NativeModelPhysicsPreparationChecks",NativeModelPhysicsPreparationChecks);
    run("NativeModelPhysicsUiChecks",NativeModelPhysicsUiChecks);
    run("ModelPhysicsResourceChecks",ModelPhysicsResourceChecks);
    run("NativeModelNamesPersistenceChecks",NativeModelNamesPersistenceChecks);
    run("NativeModelAdaptationNamesChecks",NativeModelAdaptationNamesChecks);
    run("NativeModelAdaptationIdentityChecks",NativeModelAdaptationIdentityChecks);
    run("NativeModelRangeChecks",NativeModelRangeChecks);
    run("NativeObjectCommandChecks",NativeObjectCommandChecks);
    run("NativeAccessorySettingsChecks",NativeAccessorySettingsChecks);
    run("NativeModelOrderChecks",NativeModelOrderChecks);
    run("NativeCurveWriteChecks",NativeCurveWriteChecks);
    run("NativeMorphCurveWriteChecks",NativeMorphCurveWriteChecks);
    run("NativeBoneCurveWriteChecks",NativeBoneCurveWriteChecks);
    run("NativePhysicsToggleChecks",NativePhysicsToggleChecks);
    run("NativeCenterOffsetChecks",NativeCenterOffsetChecks);
    run("NativeMorphVmdCurvesChecks",NativeMorphVmdCurvesChecks);
    run("NativeBoneVmdCurvesChecks",NativeBoneVmdCurvesChecks);
    run("ModelMotionBakeChecks",model_motion_bake_checks::Run);
    run("NativeModelVmdCurvesChecks",NativeModelVmdCurvesChecks);
    run("NativeCameraFollowChecks",NativeCameraFollowChecks);
    run("NativeCameraParentHistoryChecks",NativeCameraParentHistoryChecks);
    run("NativeCameraParentModelHistoryChecks",NativeCameraParentModelHistoryChecks);
    run("NativeCameraHudHistoryChecks",NativeCameraHudHistoryChecks);
    run("NativeAccessoryHudHistoryChecks",NativeAccessoryHudHistoryChecks);
    run("NativeAccessoryParentHistoryChecks",NativeAccessoryParentHistoryChecks);
    run("NativeModelHudHistoryChecks",NativeModelHudHistoryChecks);
    run("NativeSameModelFollowChecks",NativeSameModelFollowChecks);
    run("PoseAndStale",PoseAndStale);run("KeysAndChain",KeysAndChain);run("Bake",Bake);
    run("Deletion",Deletion);run("EmptyAndCycle",EmptyAndCycle);run("FreeCurves",FreeCurves);
    run("Scatter",Scatter);run("FailedNativeCommands",FailedNativeCommands);run("RemovalBindings",RemovalBindings);
    run("CrossModelJournal",CrossModelJournal);run("PhysicsRetention",PhysicsRetention);run("ObjectRetention",ObjectRetention);
    std::printf("PASS native history parent: %u checks (keyboard child checks reported separately)\n",checks);
}
