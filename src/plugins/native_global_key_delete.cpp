#include "native_global_key_delete.hpp"
#include "native_signed_key_delete.hpp"
#include "native_key_move_source_impl.hpp"
#include "native_accessory_parent_history.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "scene_object_history.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
// Native lane layout, arithmetic and parent ownership match the existing
// private curve-write plans; deletion changes only selected slot payloads.
using Kind=curve_host::Kind;
constexpr double pi=3.14159265358979323846;
void Add(std::uint64_t& bytes,std::uint64_t count,std::uint64_t stride=1)noexcept{bytes=stride&&count>(UINT64_MAX-bytes)/stride?UINT64_MAX:bytes+count*stride;}
struct PreparationFailure { MmsResult result; };
struct PreparationBudget {
    std::uint64_t remaining;
    void Charge(std::uint64_t count,std::uint64_t stride=1){
        if(stride&&count>remaining/stride)throw PreparationFailure{MMS_E_MEMORY};
        remaining-=count*stride;
    }
};
template<class F>MmsResult BudgetBoundary(F&& f)noexcept{
    try{return f();}catch(const PreparationFailure& failure){return failure.result;}
    catch(const std::length_error&){return MMS_E_MEMORY;}
    catch(const std::bad_alloc&){return MMS_E_MEMORY;}
    catch(const std::invalid_argument&){return MMS_E_ARGUMENT;}
    catch(...){return MMS_E_FAILED;}
}
template<class T>void Reserve(std::vector<T>& values,std::size_t count,PreparationBudget* budget){
    if(count<=values.capacity())return;
    if(count>values.max_size())throw std::bad_alloc();
    if(budget)budget->Charge(count,sizeof(T));
    values.reserve(count);
    // Charge requested storage before allocation and any implementation's
    // excess capacity immediately afterwards. Replaced buffers are not refunded.
    if(budget)budget->Charge(values.capacity()-count,sizeof(T));
}
void AppendHolder(GlobalDeletionObjects& objects,const std::shared_ptr<RetainedSceneObject>& owner,PreparationBudget* budget){
    if(!owner||std::find(objects.begin(),objects.end(),owner)!=objects.end())return;
    if(budget){if(objects.size()==objects.max_size())throw std::bad_alloc();Reserve(objects,objects.size()+1,budget);}
    objects.push_back(owner);
}
template<class K>K*& Pool(MMDApp& app,unsigned slot){
    if constexpr(std::is_same_v<K,mdl::CameraKey>)return app.CameraKeys();
    else if constexpr(std::is_same_v<K,mdl::LightKey>)return app.LightKeys();
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)return app.ShadowKeys();
    else if constexpr(std::is_same_v<K,mdl::GravityKey>)return app.GravityKeys();
    else return app.AccessoryKeys(slot);
}
template<class K>std::uint32_t& Cursor(MMDApp& app,unsigned slot){
    if constexpr(std::is_same_v<K,mdl::CameraKey>)return app.CameraTrackCursor();
    else if constexpr(std::is_same_v<K,mdl::LightKey>)return app.LightTrackCursor();
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)return app.ShadowTrackCursor();
    else if constexpr(std::is_same_v<K,mdl::GravityKey>)return app.GravityTrackCursor();
    else return app.AccessoryTrackCursor(slot);
}
template<class K>unsigned char& Active(MMDApp& app,unsigned slot){
    if constexpr(std::is_same_v<K,mdl::CameraKey>)return app.CameraTrackActive();
    else if constexpr(std::is_same_v<K,mdl::LightKey>)return app.LightTrackActive();
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)return app.ShadowTrackActive();
    else if constexpr(std::is_same_v<K,mdl::GravityKey>)return app.GravityTrackActive();
    else return app.AccessoryTrackActive(slot);
}
template<class K>bool ExclusivePool(MMDApp& app,Kind kind,unsigned slot)noexcept{
    const auto* target=Pool<K>(app,slot);const auto capacity=mdl::KeyPoolCapacity(target);
    const auto first=reinterpret_cast<std::uintptr_t>(target);
    if(!target||capacity>(UINTPTR_MAX-first)/sizeof(K))return false;const auto last=first+capacity*sizeof(K);
    const unsigned own=kind==Kind::Accessory?4+slot:unsigned(kind);bool valid=true;
    const auto inspect=[&](const auto* keys,unsigned index){if(!keys||index==own)return;
        const auto begin=reinterpret_cast<std::uintptr_t>(keys),count=mdl::KeyPoolCapacity(keys);
        if(count>(UINTPTR_MAX-begin)/sizeof(*keys)){valid=false;return;}
        if(begin<last&&first<begin+count*sizeof(*keys))valid=false;};
    inspect(app.CameraKeys(),0);inspect(app.LightKeys(),1);inspect(app.ShadowKeys(),2);inspect(app.GravityKeys(),3);
    for(unsigned i=0;i<kModelSlotCount;++i)inspect(app.AccessoryKeys(i),4+i);return valid;
}
template<class K>std::array<double,12> ReadPose(MMDApp& app,unsigned slot)noexcept{
    std::array<double,12> v{};
    if constexpr(std::is_same_v<K,mdl::CameraKey>){for(int i=0;i<3;++i){v[i]=app.CameraPositionAxis(i);v[i+3]=app.CameraRotation()[i];}
        v[6]=app.CameraDistance();v[7]=app.CameraFov();v[8]=app.CameraPerspective();v[9]=app.CameraParentModel();v[10]=app.CameraParentBone();}
    else if constexpr(std::is_same_v<K,mdl::LightKey>){for(int i=0;i<3;++i){v[i]=app.LightDirection()[i];v[i+3]=app.LightColor()[i];}}
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){v[0]=app.ShadowMode();v[1]=app.ShadowDistance();}
    else if constexpr(std::is_same_v<K,mdl::GravityKey>){v[0]=app.GravityMagnitude();for(int i=0;i<3;++i)v[i+1]=app.GravityDirection()[i];v[4]=app.GravityNoise();v[5]=app.GravityNoiseModeWord();}
    else{const auto& a=*app.AccessorySlot(slot);for(int i=0;i<3;++i){v[i]=a.position[i];v[i+3]=a.rotation[i];}
        v[6]=a.scale;v[7]=a.opacity;v[8]=a.visible;v[9]=a.shadowEnabled;v[10]=a.parentModel;v[11]=a.parentBone;}
    return v;
}
template<class K>void WritePose(MMDApp& app,unsigned slot,const std::array<double,12>& v)noexcept{
    if constexpr(std::is_same_v<K,mdl::CameraKey>){
        if(app.CameraDistance()!=float(v[6])||app.CameraFov()!=float(v[7])||app.CameraPerspective()!=std::uint8_t(v[8]))app.cameraProjectionRefreshPending=true;
        for(int i=0;i<3;++i){app.CameraPositionAxis(i)=float(v[i]);app.CameraRotation()[i]=float(v[i+3]);}
        app.CameraDistance()=float(v[6]);app.CameraFov()=float(v[7]);app.CameraPerspective()=std::uint8_t(v[8]);app.CameraParentModel()=int(v[9]);app.CameraParentBone()=int(v[10]);}
    else if constexpr(std::is_same_v<K,mdl::LightKey>){for(int i=0;i<3;++i){app.LightDirection()[i]=float(v[i]);app.LightColor()[i]=float(v[i+3]);}app.ApplyTimelineLightState();}
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){app.ShadowMode()=int(v[0]);app.ShadowDistance()=float(v[1]);}
    else if constexpr(std::is_same_v<K,mdl::GravityKey>){app.GravityMagnitude()=float(v[0]);for(int i=0;i<3;++i)app.GravityDirection()[i]=float(v[i+1]);app.GravityNoise()=int(v[4]);app.GravityNoiseModeWord()=std::uint32_t(v[5]);}
    else{auto& a=*app.AccessorySlot(slot);for(int i=0;i<3;++i){a.position[i]=float(v[i]);a.rotation[i]=float(v[i+3]);}
        a.scale=float(v[6]);a.opacity=float(v[7]);a.visible=std::uint8_t(v[8]);a.shadowEnabled=std::uint8_t(v[9]);a.parentModel=int(v[10]);a.parentBone=int(v[11]);}
}
template<class K>std::array<double,12> AuthoredPose(std::array<double,12> v)noexcept{
    if constexpr(std::is_same_v<K,mdl::CameraKey>||std::is_same_v<K,mdl::AccessoryKey>)for(int i=3;i<6;++i)v[i]=float(v[i]*pi/180);
    for(auto& value:v)value=double(float(value));return v;
}
bool Finite(const std::array<double,12>& v)noexcept{for(double value:v)if(!std::isfinite(value))return false;return true;}
float CameraEase(const mdl::CameraKey& key,unsigned lane,float time)noexcept{
    const auto& c=key.interpolation;if(c[0][lane]==c[1][lane]&&c[2][lane]==c[3][lane])return time;
    const float x1=float(c[0][lane])/127.f,x2=float(c[2][lane])/127.f;float u=.5f,half=.25f;
    for(int i=0;i<12;++i){const float v=1-u,v3=v*3;const float x=(v3*v*u)*x1+(v3*u*u)*x2+u*u*u;
        if(x==time)break;u=x>=time?u-half:u+half;half*=.5f;}
    const float v=1-u,v3=v*3;return (v3*v*u)*float(c[1][lane])/127.f+(v3*u*u)*float(c[3][lane])/127.f+u*u*u;
}
template<class K>std::array<double,12> NativePose(const std::vector<K>& keys,unsigned frame){
    unsigned slot=0;while(keys[slot].frame<frame&&keys[slot].next)slot=keys[slot].next;
    const auto& b=keys[slot];const bool between=b.frame>frame;const auto& a=between?keys[b.previous]:b;
    std::array<double,12> v{};const double t=between?double(frame-a.frame)/double(b.frame-a.frame):0;
    if constexpr(std::is_same_v<K,mdl::CameraKey>){
        for(int i=0;i<3;++i){v[i]=a.eye[i];v[i+3]=a.target[i];}v[6]=a.distance;v[7]=a.fov;v[8]=a.perspective;v[9]=a.parentModel;v[10]=a.parentBone;
        if(between&&b.frame-a.frame>1)for(unsigned i=0;i<8;++i){const auto lane=i<3?i:i<6?3:i==6?4:5;
            const double first=i<3?a.eye[i]:i<6?a.target[i-3]:i==6?a.distance:double(a.fov);
            const double last=i<3?b.eye[i]:i<6?b.target[i-3]:i==6?b.distance:double(b.fov);
            v[i]=float(double(CameraEase(b,lane,float(t)))*(last-first)+first);}
    }else if constexpr(std::is_same_v<K,mdl::LightKey>){for(int i=0;i<3;++i){
        v[i]=between?float(double(b.direction[i]-a.direction[i])*t+a.direction[i]):a.direction[i];
        v[i+3]=between?float(double(b.color[i]-a.color[i])*t+a.color[i]):a.color[i];}}
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){v[0]=a.mode;v[1]=a.distance;}
    else if constexpr(std::is_same_v<K,mdl::GravityKey>){
        std::uint32_t mode=0;std::memcpy(&mode,&b.noiseEnabled,sizeof mode);v[5]=mode;
        const float fraction=between?float(frame-a.frame)/float(b.frame-a.frame):0;
        v[0]=between?(b.acceleration-a.acceleration)*fraction+a.acceleration:a.acceleration;
        for(int i=0;i<3;++i)v[i+1]=between?(b.direction[i]-a.direction[i])*fraction+a.direction[i]:a.direction[i];
        const auto delta=std::int64_t(b.noise)-a.noise;
        if(between&&(delta<INT32_MIN||delta>INT32_MAX))throw std::invalid_argument("curve gravity noise difference overflow");
        const float scaled=fraction*float(delta);
        if(between&&(!std::isfinite(scaled)||double(scaled)<INT32_MIN||double(scaled)>INT32_MAX))throw std::invalid_argument("curve gravity noise interpolation overflow");
        const auto noise=between?std::int64_t(std::int32_t(scaled))+a.noise:std::int64_t(a.noise);
        if(noise<INT32_MIN||noise>INT32_MAX)throw std::invalid_argument("curve gravity noise result overflow");v[4]=double(noise);
    }
    else{for(int i=0;i<3;++i){v[i]=a.position[i];v[i+3]=a.rotation[i];}const float fraction=between?float(frame-a.frame)/float(b.frame-a.frame):0;
        v[6]=between?a.scale+fraction*(b.scale-a.scale):a.scale;v[7]=between?a.opacity+fraction*(b.opacity-a.opacity):a.opacity;
        v[8]=a.visible;v[9]=a.shadowEnabled;v[10]=a.parentModel;v[11]=a.parentBone;}
    return v;
}
template<class K>bool Equal(K a,K b,bool marks=true)noexcept{if(!marks)a.selected=b.selected=0;return !std::memcmp(&a,&b,sizeof(K));}
// A move only changes frames in existing slots. Most of a PMM pool is
// zero-filled spare capacity. Keep those trailing records implicit in both
// the press guard and the journal, without losing slot identity or ignoring
// edits to spare records. Even reserved bytes must match the captured tail.
template<class K>std::size_t MovePoolExtent(const K* pool,std::size_t count,std::size_t minimum)noexcept{
    static constexpr K zeros[4096/sizeof(K)]{};
    while(count>minimum){
        const auto block=(std::min)(count-minimum,std::size(zeros));
        if(std::memcmp(pool+count-block,zeros,block*sizeof(K))){
            while(count>minimum&&!std::memcmp(pool+count-1,zeros,sizeof(K)))--count;
            break;
        }
        count-=block;
    }
    return count;
}
template<class K>void ValidateChain(const K* keys,std::size_t count,PreparationBudget* budget=nullptr){
    if(!keys||!count)throw std::invalid_argument("curve write missing pool");
    std::vector<unsigned char> visited;Reserve(visited,count,budget);visited.resize(count);unsigned index=0,previous=0,last=0;
    for(std::size_t hop=0;;++hop){if(index>=count||visited[index])throw std::invalid_argument("curve write cyclic keys");
        const auto& key=keys[index];if(key.frame>frame_limits::maximum||(!hop&&key.frame)||(hop&&(key.frame<=last||key.previous!=previous)))throw std::invalid_argument("curve write key order");
        visited[index]=1;if(!key.next)break;previous=index;last=key.frame;index=key.next;}
    for(std::size_t i=1;i<count;++i)if(!visited[i]&&keys[i].frame)throw std::invalid_argument("curve write orphan key");
}
template<class K>void ValidateChain(const std::vector<K>& keys,PreparationBudget* budget=nullptr){
    ValidateChain(keys.data(),keys.size(),budget);
}
template<class K>void ValidateNativeFallback(const std::vector<K>& keys,const std::vector<K>* prior=nullptr){
    const auto sameValue=[](K old,const K& current){
        old.previous=current.previous;
        old.next=current.next;
        return Equal(old,current,false);
    };
    unsigned index=0;
    while(keys[index].next){const auto& a=keys[index];const auto& b=keys[a.next];
        if(b.frame-a.frame==1){
            // Integer-frame seek skips adjacent intervals, but fractional
            // playback reaches them. Check intervals changed by a new edit.
            if(!prior||(a.next<prior->size()&&index<prior->size()&&
                (*prior)[index].next==a.next&&sameValue((*prior)[index],a)&&sameValue((*prior)[a.next],b))){
                index=a.next;continue;
            }
        }
        const auto difference=[](float first,float last){if(!std::isfinite(last-first))throw std::invalid_argument("curve native interpolation difference overflow");};
        if constexpr(std::is_same_v<K,mdl::LightKey>){for(unsigned i=0;i<3;++i){difference(a.direction[i],b.direction[i]);difference(a.color[i],b.color[i]);}}
        else if constexpr(std::is_same_v<K,mdl::GravityKey>){
            difference(a.acceleration,b.acceleration);for(unsigned i=0;i<3;++i)difference(a.direction[i],b.direction[i]);
            const auto delta=std::int64_t(b.noise)-a.noise;
            if(delta<INT32_MIN||delta>INT32_MAX)throw std::invalid_argument("curve native gravity noise difference overflow");
            if(b.frame-a.frame>1){
                // For long spans float division can round the last interior
                // fraction to one. Validate that actual native extreme too.
                const float fraction=float(b.frame-a.frame-1)/float(b.frame-a.frame),scaled=fraction*float(delta);
                if(!std::isfinite(scaled)||double(scaled)<INT32_MIN||double(scaled)>INT32_MAX)
                    throw std::invalid_argument("curve native gravity noise interpolation overflow");
                const auto noise=std::int64_t(std::int32_t(scaled))+a.noise;
                if(noise<INT32_MIN||noise>INT32_MAX)throw std::invalid_argument("curve native gravity noise result overflow");
            }
        }else if constexpr(std::is_same_v<K,mdl::AccessoryKey>){
            difference(a.scale,b.scale);difference(a.opacity,b.opacity);
            if(b.frame-a.frame==1)for(unsigned axis=0;axis<3;++axis){
                difference(a.position[axis],b.position[axis]);difference(a.rotation[axis],b.rotation[axis]);
            }
        }
        index=a.next;
    }
}
struct Parent{
    unsigned slot,count;unsigned char* model;mdl::BoneRecord* bones;std::shared_ptr<RetainedSceneObject> owner;
    std::uint64_t initialGeneration;
    bool Current(MMDApp& app)const noexcept{return owner->Present()&&app.ModelSlot(slot)==model&&SceneObjectPresent(model,owner->Id())&&
        mdl::Mdl(model)->boneCount==count&&mdl::Mdl(model)->boneTable==bones;}
};
struct FrameMark {
    std::uint32_t frame;unsigned char selected;
    bool operator==(const FrameMark& other)const noexcept{return frame==other.frame&&selected==other.selected;}
};
template<class Read>std::vector<FrameMark> CaptureFrameMarks(std::size_t capacity,Read read,PreparationBudget* budget=nullptr){
    std::vector<FrameMark> marks;unsigned slot=0;
    if(budget){std::size_t count=0;
        for(;;){if(slot>=capacity||count>=capacity)throw std::invalid_argument("curve selection chain");
            ++count;if(!read(slot).next)break;slot=read(slot).next;}
        Reserve(marks,count,budget);slot=0;
    }
    for(std::size_t hops=0;;++hops){if(slot>=capacity||hops>=capacity)throw std::invalid_argument("curve selection chain");
        const auto& key=read(slot);marks.push_back({key.frame,key.selected});if(!key.next)break;slot=key.next;}
    return marks;
}
void ParentAt(MMDApp& app,int model,int bone,std::vector<Parent>& parents,PreparationBudget* budget=nullptr){
    if(model==-1)return;if(model<0||model>=kModelSlotCount||bone<0||!app.ModelSlot(model))throw std::invalid_argument("curve write parent model");
    auto* pointer=app.ModelSlot(model);const auto& value=*mdl::Mdl(pointer);
    if(!value.boneTable||unsigned(bone)>=value.boneCount)throw std::invalid_argument("curve write parent bone");
    if(std::none_of(parents.begin(),parents.end(),[&](const auto& p){return p.slot==unsigned(model);})){
        if(budget){
            std::uint64_t bytes=0;
            if(const auto result=MeasureGlobalDeletionParentPreparation(app,unsigned(model),bytes))throw PreparationFailure{result};
            budget->Charge(bytes);Reserve(parents,parents.size()+1,budget);
        }
        parents.push_back({unsigned(model),value.boneCount,pointer,value.boneTable,RetainSceneObject(app,MMS_OBJECT_MODEL,unsigned(model)),SceneObjectIdentity(pointer).generation});
    }
}
template<class K>void ParentKey(MMDApp& app,const K& key,std::vector<Parent>& parents){
    if constexpr(std::is_same_v<K,mdl::CameraKey>||std::is_same_v<K,mdl::AccessoryKey>)ParentAt(app,key.parentModel,key.parentBone,parents);
}

template<class K>void ResetDeleted(MMDApp& app,K& key,bool head)noexcept{
    key.selected=0;
    if constexpr(std::is_same_v<K,mdl::CameraKey>){
        key.distance=-45.f;key.eye[0]=key.eye[2]=0;key.eye[1]=head?10.f:0.f;
        std::memset(key.target,0,sizeof(key.target));key.parentModel=-1;key.parentBone=0;
        std::memset(key.interpolation,20,12);std::memset(reinterpret_cast<unsigned char*>(key.interpolation)+12,107,12);
        // The native delete does not reset FOV, perspective or reserved bytes.
    }else if constexpr(std::is_same_v<K,mdl::LightKey>){
        if(head){key.direction[0]=-.5f;key.direction[1]=-1.f;key.direction[2]=.5f;
            key.color[0]=key.color[1]=key.color[2]=.602f;}
        else{std::memset(key.direction,0,sizeof(key.direction));std::memset(key.color,0,sizeof(key.color));}
    }else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){
        const auto* renderer=app.Renderer();key.mode=(renderer&&renderer->postProcessEnabled)||app.state.selfShadowMode?1:0;
        key.distance=.01125f;
    }else if constexpr(std::is_same_v<K,mdl::GravityKey>){
        key.noiseEnabled=0;key.noise=10;key.acceleration=9.8000002f;
        key.direction[0]=key.direction[2]=0;key.direction[1]=-1.f;
    }else{key.parentBone=0;key.visible=1;key.shadowEnabled=0;key.parentModel=-1;
        std::memset(key.position,0,sizeof(key.position));std::memset(key.rotation,0,sizeof(key.rotation));key.opacity=key.scale=1.f;}
}
template<class K>constexpr std::uint32_t ResetRootChannels()noexcept{
    // Match ResetDeleted's field ownership. In particular, native camera
    // deletion preserves FOV and perspective, including their authored data.
    if constexpr(std::is_same_v<K,mdl::CameraKey>)return 0x67fu;
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)return 0x3u;
    else if constexpr(std::is_same_v<K,mdl::AccessoryKey>)return 0xfffu;
    else return 0x3fu;
}
class PreparedDeletePart {
public:
    virtual ~PreparedDeletePart()=default;
    virtual bool IsCurrent()const noexcept=0;
    virtual GlobalDeletionTarget ZeroTarget()const noexcept=0;
    virtual void AppendRetainedObjects(GlobalDeletionObjects&,PreparationBudget*)const=0;
    // The aggregate validates every participant before the first publication.
    virtual void PublishOwned()noexcept=0;
};
class DeletePart {
public:
    virtual ~DeletePart()=default;
    virtual MmsResult Prepare(bool,bool,std::unique_ptr<PreparedDeletePart>&,PreparationBudget*)=0;
    virtual std::uint64_t RetainedBytes()const noexcept=0;
    virtual bool Changed()const noexcept=0;
    virtual void AppendRetainedObjects(GlobalDeletionObjects&)const=0;
};
template<class K>struct FamilyDelete final:DeletePart,std::enable_shared_from_this<FamilyDelete<K>>{
    MMDApp& app;Kind kind;unsigned slot;std::uint64_t identity,generation=1;std::size_t capacity;
    int initialFrame;std::uint32_t beforeCursor;unsigned char beforeActive;
    bool published=false,preserveSelection=false,rootReset=false,dataChanged=false,moving=false,registeredRange=false;
    bool signedTimelineMove=false;
    bool legacyCameraSlots=false;
    bool hasOverwrites=false;
    std::uint32_t movedLast=0;
    std::array<double,12> initialPose;
    mdl::AccessoryRecord* object=nullptr;std::shared_ptr<RetainedSceneObject> owner;std::uint64_t objectGeneration=0;
    curve_host::TrackAuthoring authoring,initialAuthoring;
    std::vector<K> original,expected;
    struct Patch{unsigned slot;K before,after;};std::vector<Patch> patches;
    std::vector<std::pair<int,int>> frameMap;
    std::vector<FrameMark> beforeMarks,afterMarks;
    std::vector<Parent> parents;
    FamilyDelete(MMDApp& a,Kind k,unsigned s,bool fallback,const int* move=nullptr,
                 const std::vector<CameraMotionRangeKey>* interval=nullptr,int first=0,int last=0,
                 const std::vector<EnvironmentMotionRangeKey>* environment=nullptr,
                 const std::vector<AccessoryMotionRangeKey>* accessory=nullptr,
                 const std::vector<SignedEnvironmentTimelineKey>* environmentMove=nullptr,
                 const std::vector<SignedCameraTimelineKey>* cameraMove=nullptr,
                 const std::vector<LegacyCameraKeySlot>* cameraSlots=nullptr,
                 const std::vector<SignedAccessoryTimelineKey>* accessoryMove=nullptr):app(a),kind(k),slot(s),
        identity(mdl::KeyPoolIdentity(Pool<K>(a,s))),capacity(mdl::KeyPoolCapacity(Pool<K>(a,s))),initialFrame(a.CurrentFrame()),
        beforeCursor(Cursor<K>(a,s)),beforeActive(Active<K>(a,s)),initialPose(ReadPose<K>(a,s)),
        authoring(a,k,int(s)),initialAuthoring(a,k,int(s)),
        original(Pool<K>(a,s),Pool<K>(a,s)+((move||accessoryMove)?MovePoolExtent(Pool<K>(a,s),capacity,1):capacity)),expected(original){
        if constexpr(std::is_same_v<K,mdl::AccessoryKey>){object=a.AccessorySlot(s);owner=RetainSceneObject(a,MMS_OBJECT_ACCESSORY,s);objectGeneration=SceneObjectIdentity(object).generation;}
        moving = move != nullptr;
        ValidateChain(original);ValidateNativeFallback(original);
        std::vector<unsigned char> member(original.size());unsigned index=0;
        for(;;){member[index]=1;ParentKey(a,original[index],parents);if(!original[index].next)break;index=original[index].next;}
        ParentPose(initialPose,parents);
        if constexpr(std::is_same_v<K,mdl::CameraKey>){
            if (cameraSlots) {
                registeredRange = legacyCameraSlots = true;
                for (const auto& edit : *cameraSlots) {
                    if (edit.slot >= capacity) throw std::invalid_argument("camera key slot");
                    expected[edit.slot] = edit.target;
                    movedLast = (std::max)(movedLast, edit.target.frame);
                    if (!edit.slot || edit.target.frame) ParentKey(app, edit.target, parents);
                }
                ValidateChain(expected);
                ValidateNativeFallback(expected);
                CapturePatches();
                std::uint64_t bytes = 0;
                if (const auto result = authoring.MeasureRegisteredReplacement(View(expected), bytes))
                    throw PreparationFailure{result};
                return;
            }
            if(cameraMove){
                registeredRange=true;
                signedTimelineMove=true;
                BuildCameraRange(first,last,*cameraMove);
                CapturePatches();
                return;
            }
            if(interval){
                registeredRange=true;
                BuildCameraRange(first,last,*interval);
                CapturePatches();
                std::uint64_t bytes=0;
                if(dataChanged)if(const auto r=authoring.MeasureRegisteredReplacement(View(expected),bytes))throw PreparationFailure{r};
                return;
            }
        }else if constexpr(std::is_same_v<K,mdl::AccessoryKey>){
            if(accessoryMove){
                registeredRange=signedTimelineMove=true;
                BuildAccessoryRange(first,last,*accessoryMove);
                CapturePatches();
                return;
            }
            if(accessory){
                registeredRange=true;
                BuildAccessoryRange(first,last,*accessory);
                CapturePatches();
                if(dataChanged&&curve_host::Has(&app,Kind::Accessory,int(slot)))
                    throw PreparationFailure{MMS_E_UNSUPPORTED};
                return;
            }
        }else{
            if(environmentMove){
                registeredRange=true;
                signedTimelineMove=true;
                BuildEnvironmentRange(first,last,*environmentMove);
                CapturePatches();
                return;
            }
            if(environment){
                registeredRange=true;
                BuildEnvironmentRange(first,last,*environment);
                CapturePatches();
                if(dataChanged)if(const auto r=authoring.CheckRegisteredEnvironmentReplacement(View(original),View(expected)))
                    throw PreparationFailure{r};
                return;
            }
        }
        std::set<int> removed;
        std::set<std::uint32_t> moveDestFrames;
        if(moving) {
            for(std::size_t i=1;i<original.size();++i) {
                if(!original[i].selected)continue;
                if(!member[i])throw std::invalid_argument("marked spare global key");
                const auto target = std::int64_t(original[i].frame) + *move;
                if(target <= 0 || target > frame_limits::maximum) throw std::invalid_argument("global move destination");
                moveDestFrames.insert(std::uint32_t(target));
            }
        }
        for(std::size_t i=0;i<expected.size();++i){auto& key=expected[i];
            const bool selected=fallback?(member[i]&&key.frame==unsigned(initialFrame)):original[i].selected!=0;
            if(!selected) {
                if(moving && i && member[i] && moveDestFrames.count(original[i].frame)) {
                    removed.insert(int(original[i].frame));
                    hasOverwrites=true;
                    key.frame=key.previous=key.next=0;
                    ResetDeleted(a,key,false);
                }
                continue;
            }
            if(!member[i])throw std::invalid_argument("marked spare global key");
            if(moving) {
                if(!i) continue;
                const auto target = std::int64_t(key.frame) + *move;
                if(target <= 0 || target > frame_limits::maximum) throw std::invalid_argument("global move destination");
                key.frame = std::uint32_t(target); movedLast = (std::max)(movedLast, key.frame);
                continue;
            }
            if(!i)rootReset=true;
            else{removed.insert(int(key.frame));expected[key.previous].next=key.next;expected[key.next].previous=key.previous;
                key.frame=key.previous=key.next=0;}
            ResetDeleted(a,key,i==0);
        }
        if(moving && !moveDestFrames.empty()) {
            std::vector<unsigned> survivors;
            survivors.push_back(0);
            for(std::size_t i=1;i<expected.size();++i)if(member[i]&&expected[i].frame)survivors.push_back(unsigned(i));
            std::sort(survivors.begin()+1,survivors.end(),[&](unsigned lhs,unsigned rhs){
                return expected[lhs].frame<expected[rhs].frame;
            });
            for(std::size_t pos=0;pos<survivors.size();++pos) {
                expected[survivors[pos]].previous=pos?survivors[pos-1]:0;
                expected[survivors[pos]].next=pos+1<survivors.size()?survivors[pos+1]:0;
            }
        }
        ValidateChain(expected);ValidateNativeFallback(expected);
        std::vector<int> frames;authoring.RetimingFrames(frames);
        for(std::size_t i=0;i<original.size();++i)if(!i||member[i])frames.push_back(int(original[i].frame));
        std::sort(frames.begin(),frames.end());frames.erase(std::unique(frames.begin(),frames.end()),frames.end());
        std::map<int,int> movedFrames;
        if(moving) for(std::size_t i=1;i<original.size();++i) if(member[i] && original[i].selected)
            movedFrames.emplace(int(original[i].frame), int(expected[i].frame));
        for(const int frame:frames) {
            const auto moved = movedFrames.find(frame);
            const int target = moving
                ? (moved != movedFrames.end() ? moved->second : (removed.count(frame) ? -1 : frame))
                : (removed.count(frame)?-1:frame);
            frameMap.push_back({frame,target});
        }
        CapturePatches();
    }
    void CapturePatches(){
        for(std::size_t i=0;i<expected.size();++i){const K before=i<original.size()?original[i]:K{};
            if(!Equal(before,expected[i])){patches.push_back({unsigned(i),before,expected[i]});dataChanged|=!Equal(before,expected[i],false);}}
        if (!legacyCameraSlots) {
            beforeMarks=CaptureFrameMarks(original.size(),[&](unsigned i)->const K&{return original[i];});
            afterMarks=CaptureFrameMarks(expected.size(),[&](unsigned i)->const K&{return expected[i];});
        }
        if(rootReset){const auto view=View(expected);auto target=authoring.PrepareRetimed(view,frameMap,true,ResetRootChannels<K>(),true);
            const auto source=authoring.PrepareRetimed(View(original),frameMap,false);
            std::array<double,12> before{},after{};
            if(target->Authored()&&(!source->Sample(0,before)||!target->Sample(0,after)))throw std::invalid_argument("deleted authored root");
            dataChanged|=before!=after;
        }
    }
    unsigned AllocateSlot(unsigned& free){
        while(free<expected.size()&&expected[free].frame)++free;
        if(free==expected.size()){
            if(expected.size()==mdl::KeyPoolLimit<K>())throw std::bad_alloc();
            expected.emplace_back(K{});
        }else expected[free]={};
        return free++;
    }
    template<class Row,class Fill>
    void BuildMovedTrack(const std::vector<Row>& keys,Fill fill){
        // The target is the complete, sorted positive track. Reserve every
        // survivor before a key crossing zero can claim a vacant slot.
        for(unsigned i=original[0].next;i;i=original[i].next)expected[i]={};
        for(const auto& input:keys){
            const auto i=input.sourceSlot;
            if(!i)continue;
            if(i>=original.size()||!original[i].frame||expected[i].frame)
                throw std::invalid_argument("invalid timeline source slot");
            expected[i]=original[i];
        }
        unsigned free=1,prior=0;
        for(const auto& input:keys){
            const auto i=input.sourceSlot?input.sourceSlot:AllocateSlot(free);
            auto& key=expected[i];
            key.frame=std::uint32_t(input.frame);
            fill(key,input,input.sourceSlot!=0);
            movedLast=(std::max)(movedLast,key.frame);
            expected[prior].next=i;
            key.previous=prior;
            prior=i;
        }
        expected[prior].next=0;
    }
    template<class Row,class Fill>
    void BuildReplacementRange(int first,int last,const std::vector<Row>& keys,Fill fill){
        std::map<int,unsigned> slots;
        const auto find=[&](int frame){return std::lower_bound(keys.begin(),keys.end(),frame,
            [](const Row& key,int target){return key.frame<target;});};
        for(unsigned i=0;;){
            const auto next=original[i].next;
            const int frame=int(original[i].frame);
            if(!i||frame<first||frame>last)slots.emplace(frame,i);
            else{
                const auto input=find(frame);
                if(input!=keys.end()&&input->frame==frame)slots.emplace(frame,i);
                else expected[i]={};
            }
            if(!next)break;i=next;
        }
        unsigned free=1;
        for(auto input=find(first);input!=keys.end()&&input->frame<=last;++input){
            auto at=slots.find(input->frame);
            const bool existing=at!=slots.end();
            if(!existing){
                at=slots.emplace(input->frame,AllocateSlot(free)).first;
            }
            auto& key=expected[at->second];
            key.frame=std::uint32_t(input->frame);
            fill(key,*input,existing);
            movedLast=(std::max)(movedLast,key.frame);
        }
        unsigned prior=0;
        for(const auto& entry:slots){const auto i=entry.second;
            if(i){expected[prior].next=i;expected[i].previous=prior;}
            prior=i;
        }
        expected[prior].next=0;
    }
    template<class Row,class Fill>
    void BuildRegisteredRange(int first,int last,const std::vector<Row>& keys,Fill fill){
        if constexpr(std::is_same_v<Row,SignedCameraTimelineKey>||
            std::is_same_v<Row,SignedEnvironmentTimelineKey>||std::is_same_v<Row,SignedAccessoryTimelineKey>)
            BuildMovedTrack(keys,fill);
        else BuildReplacementRange(first,last,keys,fill);
        ValidateChain(expected);
        if constexpr(std::is_same_v<Row,EnvironmentMotionRangeKey>||std::is_same_v<Row,AccessoryMotionRangeKey>||
            std::is_same_v<Row,SignedEnvironmentTimelineKey>||std::is_same_v<Row,SignedAccessoryTimelineKey>)
            ValidateNativeFallback(expected,&original);
        else ValidateNativeFallback(expected);
    }
    template<class Row>
    void BuildCameraRange(int first,int last,const std::vector<Row>& keys){
        BuildRegisteredRange(first,last,keys,[&](K& key,const Row& input,bool existing){
            for(unsigned i=0;i<3;++i){key.eye[i]=float(input.values[i]);key.target[i]=float(input.values[3+i]);}
            key.distance=float(input.values[6]);key.fov=int(input.values[7]);key.perspective=std::uint8_t(input.values[8]);
            const int model=int(input.values[9]);
            if constexpr(std::is_same_v<Row,SignedCameraTimelineKey>){
                key.parentBone=int(input.values[10]);
                key.selected=input.selected;
            }else if(!existing||key.parentModel!=-1||model!=-1)key.parentBone=int(input.values[10]);
            key.parentModel=model;
            std::memcpy(key.interpolation,input.controls.data(),sizeof(key.interpolation));
            ParentKey(app,key,parents);
        });
    }
    template<class Row>
    void BuildEnvironmentRange(int first,int last,const std::vector<Row>& keys){
        BuildRegisteredRange(first,last,keys,[](K& key,const Row& input,bool){
            const auto& value=input.values;
            if constexpr(std::is_same_v<K,mdl::LightKey>){
                for(unsigned i=0;i<3;++i){key.direction[i]=float(value[i]);key.color[i]=float(value[3+i]);}
            }else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){
                key.mode=std::uint8_t(value[0]);key.distance=float(value[1]);
            }else{
                key.acceleration=float(value[0]);
                for(unsigned i=0;i<3;++i)key.direction[i]=float(value[1+i]);
                key.noise=std::int32_t(value[4]);key.noiseEnabled=std::uint8_t(value[5]);
            }
            if constexpr(std::is_same_v<Row,SignedEnvironmentTimelineKey>)key.selected=input.selected;
        });
    }
    template<class Row>
    void BuildAccessoryRange(int first,int last,const std::vector<Row>& keys){
        BuildRegisteredRange(first,last,keys,[&](K& key,const Row& input,bool existing){
            const auto& value=input.values;
            for(unsigned axis=0;axis<3;++axis){
                key.position[axis]=float(value[axis]);
                key.rotation[axis]=float(value[3+axis]);
            }
            key.scale=float(value[6]);
            key.opacity=float(value[7]);
            key.visible=std::uint8_t(value[8]);
            key.shadowEnabled=std::uint8_t(value[9]);
            const int model=int(value[10]);
            if constexpr(std::is_same_v<Row,SignedAccessoryTimelineKey>){
                key.parentBone=int(value[11]);
                key.selected=input.selected;
            }else if(!existing||key.parentModel!=-1||model!=-1)key.parentBone=int(value[11]);
            key.parentModel=model;
            ParentKey(app,key,parents);
        });
    }
    static curve_host::NativeKeyView View(const std::vector<K>& keys)noexcept{
        return {&keys,keys.size(),[](const void* value,unsigned i)noexcept->const void*{
            const auto& rows=*static_cast<const std::vector<K>*>(value);return i<rows.size()?&rows[i]:nullptr;}};
    }
    void ParentPose(const std::array<double,12>& pose,std::vector<Parent>& out,PreparationBudget* budget=nullptr){
        if constexpr(std::is_same_v<K,mdl::CameraKey>)ParentAt(app,int(pose[9]),int(pose[10]),out,budget);
        else if constexpr(std::is_same_v<K,mdl::AccessoryKey>)ParentAt(app,int(pose[10]),int(pose[11]),out,budget);
    }
    bool Structure()const noexcept{
        if(mdl::KeyPoolIdentity(Pool<K>(app,slot))!=identity||mdl::KeyPoolCapacity(Pool<K>(app,slot))<capacity||!ExclusivePool<K>(app,kind,slot))return false;
        if(owner&&(!owner->Present()||app.AccessorySlot(slot)!=object||!SceneObjectPresent(object,owner->Id())))return false;
        for(const auto& parent:parents)if(!parent.Current(app))return false;return true;
    }
    struct Candidate final:PreparedDeletePart{
        std::shared_ptr<FamilyDelete> source;bool forward,consumed=false,preserveSelection=false,deferPose=false;
        std::uint64_t generation,objectGeneration=0;int frame;K* pool;std::size_t capacity;
        K* grown=nullptr;
        std::vector<K> current,target;std::array<double,12> beforePose,afterPose,zeroPose{};
        std::uint32_t cursor,targetCursor;unsigned char active;
        std::vector<Parent> parents;std::vector<std::uint64_t> parentGenerations;
        std::unique_ptr<curve_host::TrackAuthoring::Target> curves,sourceCurves;
        Candidate(std::shared_ptr<FamilyDelete> s,bool f,PreparationBudget* budget):source(std::move(s)),forward(f),generation(source->generation),
            frame(source->app.CurrentFrame()),pool(Pool<K>(source->app,source->slot)),capacity(mdl::KeyPoolCapacity(pool)),
            beforePose(ReadPose<K>(source->app,source->slot)),afterPose(beforePose),cursor(Cursor<K>(source->app,source->slot)),targetCursor(cursor),active(Active<K>(source->app,source->slot)){
            // Recompute on replay: later selection and same-identity growth
            // can extend the stored prefix. Always cover the original patches.
            const auto minimum=(std::min)(capacity,(std::max)(source->original.size(),source->expected.size()));
            const auto count=source->moving||source->signedTimelineMove?MovePoolExtent(pool,capacity,minimum):capacity;
            Reserve(current,count,budget);current.assign(pool,pool+count);
            Reserve(target,count,budget);target.assign(current.begin(),current.end());
        }
        ~Candidate()override{if(grown)mdl::KeyPoolDestroy(grown);}
        GlobalDeletionTarget ZeroTarget()const noexcept override{return {source->kind,source->slot,source->object,zeroPose};}
        void AppendRetainedObjects(GlobalDeletionObjects& objects,PreparationBudget* budget)const override{
            AppendHolder(objects,source->owner,budget);for(const auto& parent:parents)AppendHolder(objects,parent.owner,budget);
        }
        bool IsCurrent()const noexcept override{
            if(consumed||source->generation!=generation||!source->Structure()||!source->authoring.IsCurrent()||source->app.CurrentFrame()!=frame||
                Pool<K>(source->app,source->slot)!=pool||mdl::KeyPoolCapacity(pool)!=capacity||
                std::memcmp(pool,current.data(),current.size()*sizeof(K))||MovePoolExtent(pool,capacity,current.size())!=current.size()||
                ReadPose<K>(source->app,source->slot)!=beforePose||Cursor<K>(source->app,source->slot)!=cursor||Active<K>(source->app,source->slot)!=active||
                !curves||!curves->IsCurrent()||!sourceCurves||!sourceCurves->IsCurrent())return false;
            if(source->owner&&SceneObjectIdentity(source->object).generation!=objectGeneration)return false;
            for(std::size_t i=0;i<parents.size();++i)if(!parents[i].Current(source->app)||SceneObjectIdentity(parents[i].model).generation!=parentGenerations[i])return false;
            return true;
        }
        void PublishOwned()noexcept override{
            if(grown){mdl::KeyPoolCommitGrowth(Pool<K>(source->app,source->slot),grown);pool=grown;grown=nullptr;}
            for(const auto& patch:source->patches)pool[patch.slot]=target[patch.slot];
            // A later independent timeline selection is projected by frame,
            // including marks on untouched slots, after the payload exchange.
            if(preserveSelection){unsigned index=0;for(;;){pool[index].selected=target[index].selected;if(!pool[index].next)break;index=pool[index].next;}}
            curves->Publish(source->owner?static_cast<void*>(source->object):pool);
            if(!deferPose){
                if constexpr(std::is_same_v<K,mdl::AccessoryKey>){
                    AccessoryAttachmentEvaluation attachment(&source->app,source->slot);
                    WritePose<K>(source->app,source->slot,afterPose);attachment.Complete({int(afterPose[10]),int(afterPose[11])});
                }else WritePose<K>(source->app,source->slot,afterPose);
            }
            Cursor<K>(source->app,source->slot)=targetCursor;
            source->preserveSelection=preserveSelection;source->published=true;++source->generation;consumed=true;
        }
    };
    MmsResult Prepare(bool forward,bool signedPreparation,std::unique_ptr<PreparedDeletePart>& out,PreparationBudget* budget)override{
        out.reset();if(!Structure()||!authoring.IsCurrent()||generation==UINT64_MAX)return MMS_E_STALE;
        const auto prepare=[&]()->MmsResult{
            if(!published&&(!forward||app.CurrentFrame()!=initialFrame||ReadPose<K>(app,slot)!=initialPose||
                Cursor<K>(app,slot)!=beforeCursor||Active<K>(app,slot)!=beforeActive||!initialAuthoring.CapturedCurrent()))return MMS_E_STALE;
            if(!published&&owner&&SceneObjectIdentity(object).generation!=objectGeneration)return MMS_E_STALE;
            for(const auto& parent:parents)if(!published&&SceneObjectIdentity(parent.model).generation!=parent.initialGeneration)return MMS_E_STALE;
            if(budget)budget->Charge(sizeof(Candidate));
            auto candidate=std::make_unique<Candidate>(this->shared_from_this(),forward,budget);
            candidate->deferPose=signedPreparation&&candidate->frame<0;
            if(!Finite(candidate->beforePose))return MMS_E_ARGUMENT;
            const auto& expectedSource=forward?original:expected;
            if(registeredRange&&!published&&candidate->capacity!=capacity)return MMS_E_STALE;
            const auto compareCount=(std::min)(candidate->current.size(),registeredRange?(std::max)(capacity,expected.size()):capacity);
            for(std::size_t i=0;i<compareCount;++i){const K from=i<expectedSource.size()?expectedSource[i]:K{};
                if(!Equal(candidate->current[i],from,!published))return MMS_E_STALE;}
            if(expectedSource.size()>candidate->capacity)return MMS_E_STALE;
            ValidateChain(candidate->current,budget);ValidateNativeFallback(candidate->current);
            if(registeredRange&&expected.size()>candidate->target.size()){
                Reserve(candidate->target,expected.size(),budget);candidate->target.resize(expected.size());}
            for(const auto& patch:patches) {
                auto& target = candidate->target[patch.slot];
                target = forward ? patch.after : patch.before;
                // A moving slot retains any later UI selection unless the
                // plugin wrote that mark explicitly. Freed and new slots use
                // their recorded marks when their keys reappear.
                if (legacyCameraSlots && (!patch.slot || (patch.before.frame && patch.after.frame)) &&
                    patch.before.selected == patch.after.selected)
                    target.selected = candidate->current[patch.slot].selected;
            }
            ValidateChain(candidate->target,budget);ValidateNativeFallback(candidate->target);
            if(published&&!legacyCameraSlots){const auto marks=CaptureFrameMarks(candidate->current.size(),[&](unsigned i)->const K&{return candidate->current[i];},budget);
                candidate->preserveSelection=preserveSelection||marks!=(forward?beforeMarks:afterMarks);
                if(candidate->preserveSelection){
                    const auto& recorded=forward?afterMarks:beforeMarks;
                    const auto markAt=[](const auto& rows,unsigned frame) -> unsigned char {
                        const auto at=std::lower_bound(rows.begin(),rows.end(),frame,
                            [](const auto& mark,unsigned frame){return mark.frame<frame;});
                        return at!=rows.end()&&at->frame==frame?at->selected:0;
                    };
                    for(unsigned index=0;;){
                        auto& key=candidate->target[index];
                        const auto movedMark=signedTimelineMove&&index?markAt(recorded,key.frame):std::uint8_t{};
                        key.selected=movedMark?movedMark:markAt(marks,key.frame);
                        if(!key.next)break;
                        index=key.next;
                    }
                }
            }
            const auto resetChannels=rootReset?ResetRootChannels<K>():0u;
            if(registeredRange){
                std::uint64_t bytes=0;
                if(const auto r=authoring.MeasureRegisteredReplacement(View(candidate->target),bytes))return r;
                if(budget)budget->Charge(bytes);
                if(const auto r=authoring.MeasureRegisteredReplacement(View(candidate->current),bytes))return r;
                if(budget)budget->Charge(bytes);
                candidate->curves=authoring.PrepareRegisteredReplacement(View(candidate->target));
                candidate->sourceCurves=authoring.PrepareRegisteredReplacement(View(candidate->current));
                if(candidate->target.size()>candidate->capacity){
                    if(budget){budget->Charge(candidate->target.size(),sizeof(K));budget->Charge(256);}
                    candidate->grown=mdl::KeyPoolCreate<K>(candidate->target.size());
                    std::memcpy(candidate->grown,candidate->target.data(),candidate->target.size()*sizeof(K));
                }
            }else{
                if(budget){
                    std::uint64_t bytes=0;
                    if(const auto result=curve_host::MeasureGlobalDeletionRetimingPreparation(authoring,View(candidate->target),frameMap,forward,resetChannels,bytes,moving))return result;
                    budget->Charge(bytes);
                    if(const auto result=curve_host::MeasureGlobalDeletionRetimingPreparation(authoring,View(candidate->current),frameMap,!forward,resetChannels,bytes,moving))return result;
                    budget->Charge(bytes);
                }
                candidate->curves=authoring.PrepareRetimed(View(candidate->target),frameMap,forward,resetChannels,!moving||hasOverwrites,moving);
                candidate->sourceCurves=authoring.PrepareRetimed(View(candidate->current),frameMap,!forward,resetChannels,!moving||hasOverwrites,moving);
            }
            const auto sample=[&](const auto& curves,const auto& keys,int sampleFrame){
                if(!curves->Authored())return NativePose<K>(keys,unsigned(sampleFrame));
                std::array<double,12> pose{};if(!curves->Sample(sampleFrame,pose))throw std::invalid_argument("deleted track sample");
                pose=AuthoredPose<K>(pose);
                if constexpr(std::is_same_v<K,mdl::GravityKey>){const auto native=NativePose<K>(keys,unsigned(sampleFrame));
                    pose[5]=(std::uint32_t(native[5])&0xffffff00u)|std::uint8_t(pose[5]);}
                return pose;
            };
            if(!candidate->deferPose&&candidate->beforePose==sample(candidate->sourceCurves,candidate->current,candidate->frame))
                candidate->afterPose=sample(candidate->curves,candidate->target,candidate->frame);
            if(signedPreparation){candidate->zeroPose=sample(candidate->curves,candidate->target,0);
                if(!Finite(candidate->zeroPose))return MMS_E_ARGUMENT;}
            if(!Finite(candidate->afterPose))return MMS_E_ARGUMENT;
            const auto cursorFrame=unsigned(std::max(candidate->frame,0));
            unsigned index=0;while(candidate->target[index].frame<cursorFrame&&candidate->target[index].next)index=candidate->target[index].next;
            candidate->targetCursor=!forward&&candidate->frame==initialFrame?beforeCursor:index;
            if(budget)Reserve(candidate->parents,parents.size(),budget);
            candidate->parents=parents;ParentPose(candidate->beforePose,candidate->parents,budget);ParentPose(candidate->afterPose,candidate->parents,budget);
            if(signedPreparation)ParentPose(candidate->zeroPose,candidate->parents,budget);
            if(budget)Reserve(candidate->parentGenerations,candidate->parents.size(),budget);
            for(const auto& parent:candidate->parents)candidate->parentGenerations.push_back(SceneObjectIdentity(parent.model).generation);
            if(owner)candidate->objectGeneration=SceneObjectIdentity(object).generation;
            if(!candidate->IsCurrent())return MMS_E_STALE;out=std::move(candidate);return MMS_OK;
        };
        return budget||registeredRange?BudgetBoundary(prepare):Boundary(prepare);
    }
    bool Changed()const noexcept override{return dataChanged;}
    void AppendRetainedObjects(GlobalDeletionObjects& objects)const override{
        AppendHolder(objects,owner,nullptr);for(const auto& parent:parents)AppendHolder(objects,parent.owner,nullptr);
    }
    std::uint64_t RetainedBytes()const noexcept override{
        std::uint64_t bytes=sizeof(*this)+4*sizeof(void*);Add(bytes,original.capacity()+expected.capacity(),sizeof(K));
        Add(bytes,patches.capacity(),sizeof(Patch));Add(bytes,frameMap.capacity(),sizeof(frameMap[0]));
        Add(bytes,beforeMarks.capacity()+afterMarks.capacity(),sizeof(FrameMark));Add(bytes,parents.capacity(),sizeof(Parent));
        Add(bytes,authoring.RetainedBytes());Add(bytes,initialAuthoring.RetainedBytes());return bytes;
    }
};
struct GlobalDelete final:GlobalKeyDeletion,std::enable_shared_from_this<GlobalDelete>{
    MMDApp& app;int initialFrame;std::uint32_t initialLast,targetLast;std::uint64_t generation=1;bool published=false,fallback,moving=false;
    std::array<unsigned char,259> initialRows{};
    std::vector<std::shared_ptr<DeletePart>> parts;
    GlobalDeletionObjects objects;
    const GlobalDeletionObjects& RetainedObjects()const noexcept override{return objects;}
    static std::array<unsigned char,259> Rows(MMDApp& app)noexcept{
        std::array<unsigned char,259> result{};for(unsigned i=0;i<4;++i)result[i]=app.state.globalTrackSelected[i];
        for(unsigned i=0;i<kModelSlotCount;++i)if(const auto* object=app.AccessorySlot(i))result[4+i]=object->rowSelected;return result;
    }
    explicit GlobalDelete(MMDApp& a,bool f):app(a),initialFrame(a.CurrentFrame()),initialLast(a.LastRegisteredFrame()),targetLast(initialLast),fallback(f),initialRows(Rows(a)){}
    struct Candidate final:PreparedGlobalKeyDeletion{
        std::shared_ptr<GlobalDelete> source;std::uint64_t generation;int frame;std::uint32_t last;bool consumed=false,forward=true;
        std::array<unsigned char,259> rows{};
        std::vector<std::unique_ptr<PreparedDeletePart>> parts;
        std::vector<GlobalDeletionTarget> zeroTargets;
        GlobalDeletionObjects objects;
        MMDApp* OwnerApp()const noexcept override{return &source->app;}
        const std::vector<GlobalDeletionTarget>& ZeroTargets()const noexcept override{return zeroTargets;}
        const GlobalDeletionObjects& RetainedObjects()const noexcept override{return objects;}
        explicit Candidate(std::shared_ptr<GlobalDelete> s):source(std::move(s)),generation(source->generation),frame(source->app.CurrentFrame()),last(source->app.LastRegisteredFrame()),rows(Rows(source->app)){}
        bool IsCurrent()const noexcept override{
            if(consumed||source->generation!=generation||source->app.CurrentFrame()!=frame||source->app.LastRegisteredFrame()!=last)return false;
            if(source->fallback&&!source->published&&Rows(source->app)!=rows)return false;
            for(const auto& part:parts)if(!part->IsCurrent())return false;return true;
        }
        void Publish()noexcept override{
            if(!IsCurrent())std::terminate();for(const auto& part:parts)part->PublishOwned();
            if(source->moving) source->app.LastRegisteredFrame() = forward ? source->targetLast : source->initialLast;
            source->published=true;++source->generation;consumed=true;
        }
    };
    MmsResult PrepareImpl(bool forward,bool signedPreparation,std::unique_ptr<PreparedGlobalKeyDeletion>& out,PreparationBudget* budget=nullptr){
        out.reset();if(generation==UINT64_MAX)return MMS_E_NOT_READY;
        if(app.CurrentFrame()<(signedPreparation?frame_limits::minimum:0)||app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
        if(!published&&(!forward||app.CurrentFrame()!=initialFrame||app.LastRegisteredFrame()!=initialLast))return MMS_E_STALE;
        if(!published&&fallback&&Rows(app)!=initialRows)return MMS_E_STALE;
        if(moving&&published&&app.LastRegisteredFrame()!=(forward?initialLast:targetLast))return MMS_E_STALE;
        const auto prepare=[&]()->MmsResult{
            if(budget)budget->Charge(sizeof(Candidate));
            auto candidate=std::make_unique<Candidate>(shared_from_this()); candidate->forward=forward;
            if(budget){Reserve(candidate->parts,parts.size(),budget);if(signedPreparation)Reserve(candidate->zeroTargets,parts.size(),budget);}
            for(const auto& part:parts){std::unique_ptr<PreparedDeletePart> prepared;if(auto result=part->Prepare(forward,signedPreparation,prepared,budget))return result;
                if(!prepared)return MMS_E_NOT_READY;
                prepared->AppendRetainedObjects(candidate->objects,budget);
                if(signedPreparation)candidate->zeroTargets.push_back(prepared->ZeroTarget());
                candidate->parts.push_back(std::move(prepared));}
            if(!candidate->IsCurrent())return MMS_E_STALE;out=std::move(candidate);return MMS_OK;};
        return budget?BudgetBoundary(prepare):Boundary(prepare);
    }
    MmsResult Prepare(bool forward,std::unique_ptr<PreparedHistoryChange>& out)override{
        out.reset();std::unique_ptr<PreparedGlobalKeyDeletion> candidate;
        const auto result=PrepareImpl(forward,false,candidate);if(!result)out=std::move(candidate);return result;
    }
    MmsResult PrepareSigned(bool forward,std::unique_ptr<PreparedGlobalKeyDeletion>& out)noexcept override{
        return PrepareImpl(forward,true,out);
    }
    MmsResult PrepareSignedBudgeted(bool forward,std::uint64_t& remainingBytes,
        std::unique_ptr<PreparedGlobalKeyDeletion>& out)noexcept override{
        out.reset();PreparationBudget budget{remainingBytes};
        const auto result=BudgetBoundary([&]{return PrepareImpl(forward,true,out,&budget);});
        if(!result)remainingBytes=budget.remaining;
        else out.reset();
        return result;
    }
    std::uint64_t RetainedBytes()const noexcept override{std::uint64_t bytes=sizeof(*this)+4*sizeof(void*);Add(bytes,parts.capacity(),sizeof(parts[0]));
        Add(bytes,objects.capacity(),sizeof(objects[0]));
        for(const auto& part:parts)Add(bytes,part->RetainedBytes());return bytes;}
};
template<class K>bool HasMarks(K* keys){const auto count=mdl::KeyPoolCapacity(keys);for(std::size_t i=0;i<count;++i)if(keys[i].selected)return true;return false;}
bool FallbackRow(MMDApp& app,Kind kind,unsigned slot)noexcept{
    if(kind==Kind::Accessory)return app.AccessorySlot(slot)&&app.AccessorySlot(slot)->rowSelected;
    const auto track=kind==Kind::Camera?GlobalTimelineTrack::Camera:kind==Kind::Light?GlobalTimelineTrack::Light:
        kind==Kind::Shadow?GlobalTimelineTrack::SelfShadow:GlobalTimelineTrack::Gravity;
    return app.GlobalTrackSelected(track)!=0;
}
template<class K>bool HasPositiveSelection(const K* pool) {
    for(std::size_t i=1,capacity=mdl::KeyPoolCapacity(pool);i<capacity;++i)
        if(pool[i].frame&&pool[i].selected)return true;
    return false;
}

template<std::size_t Size>bool HasReservedBytes(const std::uint8_t (&bytes)[Size]) noexcept {
    return std::any_of(std::begin(bytes),std::end(bytes),[](std::uint8_t byte){return byte!=0;});
}

bool ExactTimelineFloat(double value) noexcept {
    return std::isfinite(value)&&std::abs(value)<=(std::numeric_limits<float>::max)()&&double(float(value))==value;
}

bool TimelineInteger(double value,double minimum,double maximum) noexcept {
    return value>=minimum&&value<=maximum&&std::trunc(value)==value;
}

bool AccessoryTimelineValuesFit(const SignedAccessoryTimelineKey& row) noexcept {
    const auto& v=row.values;
    return std::all_of(v.begin(),v.begin()+8,ExactTimelineFloat)&&
        TimelineInteger(v[8],0,1)&&TimelineInteger(v[9],0,1)&&
        TimelineInteger(v[10],-1,kModelSlotCount-1)&&
        TimelineInteger(v[11],v[10]==-1?-1:0,frame_limits::maximum);
}
MmsResult CheckAccessoryTimelineSource(MMDApp& app,unsigned slot,const mdl::AccessoryKey* pool) {
    if(!app.AccessorySlot(slot)||!mdl::KeyPoolIdentity(pool)||
       !ExclusivePool<mdl::AccessoryKey>(app,Kind::Accessory,slot))return MMS_E_NOT_READY;
    if(curve_host::Has(&app,Kind::Accessory,int(slot)))return MMS_E_UNSUPPORTED;
    for(std::size_t i=1,capacity=mdl::KeyPoolCapacity(pool);i<capacity;++i){
        const auto& key=pool[i];
        if(key.frame&&key.selected&&(key.selected>1||HasReservedBytes(key.reserved)||
            HasReservedBytes(key.reservedSelection)))return MMS_E_UNSUPPORTED;
    }
    return MMS_OK;
}

MmsResult CheckCameraTimelineSource(MMDApp& app,const mdl::CameraKey* pool) {
    if(!mdl::KeyPoolIdentity(pool)||!ExclusivePool<mdl::CameraKey>(app,Kind::Camera,0))return MMS_E_NOT_READY;
    if(curve_host::Has(&app,Kind::Camera))return MMS_E_UNSUPPORTED;
    for(std::size_t i=1,capacity=mdl::KeyPoolCapacity(pool);i<capacity;++i){
        const auto& key=pool[i];
        if(key.frame&&key.selected&&(key.selected>1||HasReservedBytes(key.reserved1)||HasReservedBytes(key.reserved2)))
            return MMS_E_UNSUPPORTED;
    }
    return MMS_OK;
}

SignedCameraTimelineKey CaptureCameraTimelineKey(const mdl::CameraKey& key) noexcept {
    SignedCameraTimelineKey row{int(key.frame),
        {key.eye[0],key.eye[1],key.eye[2],key.target[0],key.target[1],key.target[2],key.distance,
            double(key.fov),double(key.perspective),double(key.parentModel),double(key.parentBone)},
        {},key.selected};
    std::memcpy(row.controls.data(),key.interpolation,sizeof(key.interpolation));
    return row;
}

bool CameraTimelineValuesFit(const SignedCameraTimelineKey& row) noexcept {
    const auto& v=row.values;
    if(!std::all_of(v.begin(),v.begin()+7,ExactTimelineFloat)||
        !TimelineInteger(v[7],INT32_MIN,INT32_MAX)||!TimelineInteger(v[8],0,UINT8_MAX)||
        !TimelineInteger(v[9],-1,kModelSlotCount-1)||!TimelineInteger(v[10],INT32_MIN,INT32_MAX))
        return false;
    // Only marked rows can leave the native positive pool. Their payload
    // must fit the signed PMM camera record without reducing precision.
    return !row.selected||(v[7]>=0&&v[7]<=180&&v[8]<=1&&v[10]>=-1&&v[10]<=frame_limits::maximum&&
        std::all_of(row.controls.begin(),row.controls.end(),[](std::uint8_t value){return value<=127;}));
}

template<class K>MmsResult CheckEnvironmentTimelineSource(MMDApp& app,Kind kind,const K* pool) {
    if(!mdl::KeyPoolIdentity(pool)||!ExclusivePool<K>(app,kind,0))return MMS_E_NOT_READY;
    if(curve_host::Has(&app,kind))return MMS_E_UNSUPPORTED;
    for(std::size_t i=1,capacity=mdl::KeyPoolCapacity(pool);i<capacity;++i){
        const auto& key=pool[i];
        if(!key.frame||!key.selected)continue;
        if(key.selected>1||HasReservedBytes(key.reserved1))return MMS_E_UNSUPPORTED;
        if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)
            if(HasReservedBytes(key.reserved0))return MMS_E_UNSUPPORTED;
    }
    return MMS_OK;
}

template<class K>std::array<double,6> EnvironmentTimelineValues(const K& key) noexcept {
    if constexpr(std::is_same_v<K,mdl::LightKey>)
        return {key.direction[0],key.direction[1],key.direction[2],key.color[0],key.color[1],key.color[2]};
    else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>)
        return {double(key.mode),key.distance,0,0,0,0};
    else
        return {key.acceleration,key.direction[0],key.direction[1],key.direction[2],double(key.noise),double(key.noiseEnabled)};
}

template<class K>bool EnvironmentTimelineValuesFit(const SignedEnvironmentTimelineKey& row) noexcept {
    const auto& v=row.values;
    if constexpr(std::is_same_v<K,mdl::LightKey>){
        return std::all_of(v.begin(),v.end(),ExactTimelineFloat);
    }else if constexpr(std::is_same_v<K,mdl::SelfShadowKey>){
        return TimelineInteger(v[0],0,row.selected?2:UINT8_MAX)&&ExactTimelineFloat(v[1])&&
            std::all_of(v.begin()+2,v.end(),[](double value){return value==0;});
    }else{
        return std::all_of(v.begin(),v.begin()+4,ExactTimelineFloat)&&TimelineInteger(v[4],INT32_MIN,INT32_MAX)&&
            TimelineInteger(v[5],0,row.selected?1:UINT8_MAX);
    }
}
}
MmsResult CaptureEnvironmentTimelineRows(MMDApp& app,SignedEnvironmentMove& out)noexcept{
    return BudgetBoundary([&]() -> MmsResult {
        AccessoryTimelineRows accessories;
        for(unsigned slot=0;slot<kModelSlotCount;++slot){
            const auto* pool=app.AccessoryKeys(slot);
            if(pool&&!mdl::KeyPoolIdentity(pool))return MMS_E_NOT_READY;
            if(!out.accessories.count(slot)&&!HasPositiveSelection(pool))continue;
            if(auto result=CheckAccessoryTimelineSource(app,slot,pool))return result;
            ValidateChain(pool,mdl::KeyPoolCapacity(pool));
            auto& track=accessories[slot];
            for(unsigned i=pool[0].next;i;i=pool[i].next){
                const auto& key=pool[i];
                SignedAccessoryTimelineKey row{int(key.frame),
                    {key.position[0],key.position[1],key.position[2],key.rotation[0],key.rotation[1],key.rotation[2],
                     key.scale,key.opacity,double(key.visible),double(key.shadowEnabled),
                     double(key.parentModel),double(key.parentBone)},key.selected,i};
                if(!AccessoryTimelineValuesFit(row))return MMS_E_UNSUPPORTED;
                track.push_back(row);
            }
        }
        const auto* camera=app.CameraKeys();
        if(camera&&!mdl::KeyPoolIdentity(camera))return MMS_E_NOT_READY;
        const bool cameraTrack=out.cameraTrack||HasPositiveSelection(camera);
        std::vector<SignedCameraTimelineKey> cameraRows;
        if(cameraTrack){
            if(const auto result=CheckCameraTimelineSource(app,camera))return result;
            ValidateChain(camera,mdl::KeyPoolCapacity(camera));
            for(unsigned slot=camera[0].next;slot;slot=camera[slot].next){
                auto row=CaptureCameraTimelineKey(camera[slot]);
                row.sourceSlot=slot;
                if(!CameraTimelineValuesFit(row))return MMS_E_UNSUPPORTED;
                cameraRows.push_back(row);
            }
        }
        auto tracks=out.tracks;
        EnvironmentTimelineRows rows;
        const auto capture=[&](unsigned index,Kind kind,const auto* pool) -> MmsResult {
            using K=std::remove_const_t<std::remove_pointer_t<decltype(pool)>>;
            if(pool&&!mdl::KeyPoolIdentity(pool))return MMS_E_NOT_READY;
            tracks[index]=tracks[index]||HasPositiveSelection(pool);
            if(!tracks[index])return MMS_OK;
            if(const auto result=CheckEnvironmentTimelineSource(app,kind,pool))return result;
            ValidateChain(pool,mdl::KeyPoolCapacity(pool));
            for(unsigned slot=pool[0].next;slot;slot=pool[slot].next){
                const auto& key=pool[slot];
                const SignedEnvironmentTimelineKey row{int(key.frame),EnvironmentTimelineValues(key),key.selected,slot};
                if(!EnvironmentTimelineValuesFit<K>(row))return MMS_E_UNSUPPORTED;
                rows[index].push_back(row);
            }
            return MMS_OK;
        };
        if(const auto result=capture(0,Kind::Light,app.LightKeys()))return result;
        if(const auto result=capture(1,Kind::Shadow,app.ShadowKeys()))return result;
        if(const auto result=capture(2,Kind::Gravity,app.GravityKeys()))return result;
        out.rows.swap(rows);
        out.accessories.swap(accessories);
        out.tracks=tracks;
        out.cameraRows.swap(cameraRows);
        out.cameraTrack=cameraTrack;
        return MMS_OK;
    });
}
MmsResult PlanPositiveEnvironmentTimelineMove(MMDApp& app,const EnvironmentTimelineRows& target,
    const std::array<bool,3>& tracks,std::uint64_t byteLimit,std::shared_ptr<GlobalKeyDeletion>& out,
    const std::vector<SignedCameraTimelineKey>* camera,const AccessoryTimelineRows& accessories)noexcept{
    out.reset();
    return BudgetBoundary([&]() -> MmsResult {
        PreparationBudget planning{byteLimit};
        planning.Charge(sizeof(GlobalDelete));
        auto change=std::make_shared<GlobalDelete>(app,false);
        const auto retain=[&](auto part){
            if(!part->Changed())return;
            change->targetLast=(std::max)(change->targetLast,part->movedLast);
            part->AppendRetainedObjects(change->objects);
            change->parts.push_back(std::move(part));
        };
        const auto* cameraPool=app.CameraKeys();
        if(cameraPool&&!mdl::KeyPoolIdentity(cameraPool))return MMS_E_NOT_READY;
        if(camera){
            if(const auto result=CheckCameraTimelineSource(app,cameraPool))return result;
            constexpr auto perRow=sizeof(mdl::CameraKey)*6+128;
            planning.Charge(mdl::KeyPoolCapacity(cameraPool),perRow);
            planning.Charge(camera->size(),perRow);
            int previous=0;
            for(const auto& row:*camera){
                if(row.frame<=previous||row.frame>frame_limits::maximum||row.selected>1)return MMS_E_ARGUMENT;
                if(!CameraTimelineValuesFit(row))return MMS_E_UNSUPPORTED;
                previous=row.frame;
            }
            retain(std::make_shared<FamilyDelete<mdl::CameraKey>>(app,Kind::Camera,0,false,nullptr,nullptr,
                1,frame_limits::maximum,nullptr,nullptr,nullptr,camera));
        }else if(HasPositiveSelection(cameraPool)){
            return MMS_E_UNSUPPORTED;
        }
        const auto add=[&](unsigned index,Kind kind,const auto* pool) -> MmsResult {
            using K=std::remove_const_t<std::remove_pointer_t<decltype(pool)>>;
            const auto& rows=target[index];
            if(!tracks[index])return rows.empty()?MMS_OK:MMS_E_ARGUMENT;
            if(const auto result=CheckEnvironmentTimelineSource(app,kind,pool))return result;
            constexpr auto perRow=sizeof(K)*6+128;
            planning.Charge(mdl::KeyPoolCapacity(pool),perRow);
            planning.Charge(rows.size(),perRow);
            int previous=0;
            for(const auto& row:rows){
                if(row.frame<=previous||row.frame>frame_limits::maximum||row.selected>1)return MMS_E_ARGUMENT;
                if(!EnvironmentTimelineValuesFit<K>(row))return MMS_E_UNSUPPORTED;
                previous=row.frame;
            }
            retain(std::make_shared<FamilyDelete<K>>(app,kind,0,false,nullptr,nullptr,
                1,frame_limits::maximum,nullptr,nullptr,&rows));
            return MMS_OK;
        };
        if(const auto result=add(0,Kind::Light,app.LightKeys()))return result;
        if(const auto result=add(1,Kind::Shadow,app.ShadowKeys()))return result;
        if(const auto result=add(2,Kind::Gravity,app.GravityKeys()))return result;
        for(const auto& [slot,rows]:accessories){
            if(slot>=kModelSlotCount)return MMS_E_ARGUMENT;
            const auto* pool=app.AccessoryKeys(slot);
            if(auto result=CheckAccessoryTimelineSource(app,slot,pool))return result;
            constexpr auto perRow=sizeof(mdl::AccessoryKey)*6+128;
            planning.Charge(MovePoolExtent(pool,mdl::KeyPoolCapacity(pool),1),perRow);
            planning.Charge(rows.size(),perRow);
            int previous=0;
            for(const auto& row:rows){
                if(row.frame<=previous||row.frame>frame_limits::maximum||row.selected>1)return MMS_E_ARGUMENT;
                if(!AccessoryTimelineValuesFit(row))return MMS_E_UNSUPPORTED;
                previous=row.frame;
            }
            retain(std::make_shared<FamilyDelete<mdl::AccessoryKey>>(app,Kind::Accessory,slot,false,nullptr,nullptr,
                1,frame_limits::maximum,nullptr,nullptr,nullptr,nullptr,nullptr,&rows));
        }
        if(change->parts.empty())return MMS_OK;
        change->moving=change->targetLast!=change->initialLast;
        if(change->RetainedBytes()>byteLimit)return MMS_E_MEMORY;
        out=std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanPositiveCameraMotionRange(MMDApp& app,int first,int last,
    const std::vector<CameraMotionRangeKey>& keys,std::uint64_t byteLimit,std::shared_ptr<GlobalKeyDeletion>& out)noexcept{
    out.reset();
    if(first<0||last<first||last>frame_limits::maximum)return MMS_E_ARGUMENT;
    if(!mdl::KeyPoolIdentity(app.CameraKeys())||!ExclusivePool<mdl::CameraKey>(app,Kind::Camera,0))return MMS_E_NOT_READY;
    const auto capacity=mdl::KeyPoolCapacity(app.CameraKeys());
    const auto perRow=sizeof(mdl::CameraKey)*6+128;
    if(capacity>byteLimit/perRow||keys.size()>byteLimit/perRow-capacity)return MMS_E_MEMORY;
    return BudgetBoundary([&]()->MmsResult{
        auto part=std::make_shared<FamilyDelete<mdl::CameraKey>>(app,Kind::Camera,0,false,nullptr,&keys,first,last);
        if(!part->Changed())return MMS_OK;
        auto change=std::make_shared<GlobalDelete>(app,false);
        change->targetLast=(std::max)(change->initialLast,part->movedLast);
        change->moving=change->targetLast!=change->initialLast;
        part->AppendRetainedObjects(change->objects);
        change->parts.push_back(std::move(part));out=std::move(change);return MMS_OK;
    });
}
MmsResult PlanPositiveLegacyCameraSlots(MMDApp& app, const std::vector<LegacyCameraKeySlot>& slots,
    std::uint64_t byteLimit, std::shared_ptr<GlobalKeyDeletion>& out) noexcept {
    out.reset();
    if (!mdl::KeyPoolIdentity(app.CameraKeys()) || !ExclusivePool<mdl::CameraKey>(app, Kind::Camera, 0))
        return MMS_E_NOT_READY;
    constexpr auto perRow = sizeof(mdl::CameraKey) * 6 + 128;
    const auto capacity = mdl::KeyPoolCapacity(app.CameraKeys());
    if (capacity > byteLimit / perRow || slots.size() > byteLimit / perRow - capacity) return MMS_E_MEMORY;
    return BudgetBoundary([&]() -> MmsResult {
        auto part = std::make_shared<FamilyDelete<mdl::CameraKey>>(app, Kind::Camera, 0, false,
            nullptr, nullptr, 0, 0, nullptr, nullptr, nullptr, nullptr, &slots);
        if (!part->Changed()) return MMS_OK;
        auto change = std::make_shared<GlobalDelete>(app, false);
        change->targetLast = (std::max)(change->initialLast, part->movedLast);
        change->moving = change->targetLast != change->initialLast;
        part->AppendRetainedObjects(change->objects);
        change->parts.push_back(std::move(part));
        out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanPositiveEnvironmentMotionRange(MMDApp& app,Kind kind,int first,int last,
    const std::vector<EnvironmentMotionRangeKey>& keys,std::uint64_t byteLimit,
    std::shared_ptr<GlobalKeyDeletion>& out)noexcept {
    out.reset();
    if(first<0||last<first||last>frame_limits::maximum)return MMS_E_ARGUMENT;
    return BudgetBoundary([&]() -> MmsResult {
        const auto plan=[&](auto* pool) -> MmsResult {
            using K=std::remove_pointer_t<decltype(pool)>;
            if(!mdl::KeyPoolIdentity(pool)||!ExclusivePool<K>(app,kind,0))return MMS_E_NOT_READY;
            const auto capacity=mdl::KeyPoolCapacity(pool);
            const auto perRow=sizeof(K)*6+128;
            if(capacity>byteLimit/perRow||keys.size()>byteLimit/perRow-capacity)return MMS_E_MEMORY;
            auto part=std::make_shared<FamilyDelete<K>>(app,kind,0,false,nullptr,nullptr,first,last,&keys);
            if(!part->Changed())return MMS_OK;
            auto change=std::make_shared<GlobalDelete>(app,false);
            change->targetLast=(std::max)(change->initialLast,part->movedLast);
            change->moving=change->targetLast!=change->initialLast;
            change->parts.push_back(std::move(part));
            out=std::move(change);
            return MMS_OK;
        };
        switch(kind){
        case Kind::Light:return plan(app.LightKeys());
        case Kind::Shadow:return plan(app.ShadowKeys());
        case Kind::Gravity:return plan(app.GravityKeys());
        default:return MMS_E_ARGUMENT;
        }
    });
}
MmsResult PlanPositiveAccessoryMotionRange(MMDApp& app,unsigned slot,int first,int last,
    const std::vector<AccessoryMotionRangeKey>& keys,std::uint64_t byteLimit,
    std::shared_ptr<GlobalKeyDeletion>& out)noexcept{
    out.reset();
    if(slot>=kModelSlotCount||first<0||last<first||last>frame_limits::maximum)return MMS_E_ARGUMENT;
    auto* pool=app.AccessoryKeys(slot);
    if(!app.AccessorySlot(slot)||!mdl::KeyPoolIdentity(pool)||!ExclusivePool<mdl::AccessoryKey>(app,Kind::Accessory,slot))
        return MMS_E_NOT_READY;
    const auto capacity=mdl::KeyPoolCapacity(pool);
    constexpr auto perRow=sizeof(mdl::AccessoryKey)*6+128;
    if(capacity>byteLimit/perRow||keys.size()>byteLimit/perRow-capacity)return MMS_E_MEMORY;
    const auto integer=[](double value,double minimum,double maximum){
        return value>=minimum&&value<=maximum&&std::trunc(value)==value;
    };
    int previous=frame_limits::minimum-1;
    bool hasZero=false;
    for(const auto& key:keys){
        if(key.frame<=previous||key.frame>last)return MMS_E_ARGUMENT;
        previous=key.frame;
        if(key.frame<0)continue;
        if(key.frame<first)return MMS_E_ARGUMENT;
        hasZero|=key.frame==0;
        const auto& value=key.values;
        for(unsigned lane=0;lane<8;++lane)
            if(!std::isfinite(value[lane])||std::abs(value[lane])>(std::numeric_limits<float>::max)())
                return MMS_E_ARGUMENT;
        if(!integer(value[8],0,1)||!integer(value[9],0,1)||!integer(value[10],-1,kModelSlotCount-1)||
           !integer(value[11],value[10]==-1?-1:0,INT32_MAX))return MMS_E_ARGUMENT;
    }
    if(!first&&!hasZero)return MMS_E_ARGUMENT;
    return BudgetBoundary([&]() -> MmsResult{
        auto part=std::make_shared<FamilyDelete<mdl::AccessoryKey>>(app,Kind::Accessory,slot,false,
            nullptr,nullptr,first,last,nullptr,&keys);
        if(!part->Changed())return MMS_OK;
        auto change=std::make_shared<GlobalDelete>(app,false);
        change->targetLast=(std::max)(change->initialLast,part->movedLast);
        change->moving=change->targetLast!=change->initialLast;
        part->AppendRetainedObjects(change->objects);
        change->parts.push_back(std::move(part));
        out=std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanSignedGlobalKeyDeletion(MMDApp& app,std::shared_ptr<GlobalKeyDeletion>& out,bool selectedAtCurrentFrame)noexcept{
    out.reset();if(app.PlaybackActive()||app.FrameStepPlayback()||app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    if(app.CurrentFrame()<frame_limits::minimum||app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
    return Boundary([&]()->MmsResult{
        const bool explicitMarks=HasMarks(app.CameraKeys())||HasMarks(app.LightKeys())||HasMarks(app.ShadowKeys())||HasMarks(app.GravityKeys())||
            [&]{for(unsigned i=0;i<kModelSlotCount;++i)if(HasMarks(app.AccessoryKeys(i)))return true;return false;}();
        const bool fallback=!explicitMarks&&selectedAtCurrentFrame&&app.CurrentFrame()>0;
        if(!explicitMarks&&!fallback)return MMS_OK;
        auto change=std::make_shared<GlobalDelete>(app,fallback);bool changed=false;
        const auto add=[&](auto* pool,Kind kind,unsigned slot){using K=std::remove_pointer_t<decltype(pool)>;
            const bool wanted=HasMarks(pool)||(fallback&&FallbackRow(app,kind,slot));if(!wanted)return;
            if(!mdl::KeyPoolIdentity(pool)||!ExclusivePool<K>(app,kind,slot))throw std::invalid_argument("unowned or aliased global deletion pool");
            if constexpr(std::is_same_v<K,mdl::AccessoryKey>)if(!app.AccessorySlot(slot))throw std::invalid_argument("marked absent accessory");
            auto part=std::make_shared<FamilyDelete<K>>(app,kind,slot,fallback);changed|=part->Changed();change->parts.push_back(std::move(part));
        };
        add(app.CameraKeys(),Kind::Camera,0);add(app.LightKeys(),Kind::Light,0);add(app.ShadowKeys(),Kind::Shadow,0);add(app.GravityKeys(),Kind::Gravity,0);
        for(unsigned slot=0;slot<kModelSlotCount;++slot)add(app.AccessoryKeys(slot),Kind::Accessory,slot);
        if(changed){for(const auto& part:change->parts)part->AppendRetainedObjects(change->objects);out=std::move(change);}return MMS_OK;
    });
}
static MmsResult PlanSignedGlobalKeyMoveImpl(MMDApp& app,int offset,std::shared_ptr<GlobalKeyDeletion>& out,bool sourceOnly)noexcept {
    out.reset();
    if(app.PlaybackActive()||app.FrameStepPlayback()||app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    if(app.CurrentFrame()<frame_limits::minimum||app.CurrentFrame()>frame_limits::maximum)return MMS_E_ARGUMENT;
    if(!sourceOnly&&!offset)return MMS_OK;
    return Boundary([&]()->MmsResult {
        auto change=std::make_shared<GlobalDelete>(app,false);change->moving=true;
        bool changed=false;
        const auto add=[&](auto* pool,Kind kind,unsigned slot){using K=std::remove_pointer_t<decltype(pool)>;
            if(pool&&!mdl::KeyPoolIdentity(pool))throw std::invalid_argument("unmanaged global move pool");
            if(!pool||(!sourceOnly&&!HasMarks(pool)))return;
            if constexpr(std::is_same_v<K,mdl::AccessoryKey>)
                if(sourceOnly&&!app.AccessorySlot(slot)&&!HasMarks(pool))return;
            if(!ExclusivePool<K>(app,kind,slot))throw std::invalid_argument("aliased global move pool");
            if constexpr(std::is_same_v<K,mdl::AccessoryKey>)if(!app.AccessorySlot(slot))throw std::invalid_argument("marked absent accessory");
            auto part=std::make_shared<FamilyDelete<K>>(app,kind,slot,false,&offset);
            changed|=part->Changed();change->targetLast=(std::max)(change->targetLast,part->movedLast);
            change->parts.push_back(std::move(part));
        };
        add(app.CameraKeys(),Kind::Camera,0);add(app.LightKeys(),Kind::Light,0);add(app.ShadowKeys(),Kind::Shadow,0);add(app.GravityKeys(),Kind::Gravity,0);
        for(unsigned slot=0;slot<kModelSlotCount;++slot)add(app.AccessoryKeys(slot),Kind::Accessory,slot);
        if(sourceOnly||changed){for(const auto& part:change->parts)part->AppendRetainedObjects(change->objects);out=std::move(change);}
        return MMS_OK;
    });
}
MmsResult PlanSignedGlobalKeyMove(MMDApp& app,int offset,std::shared_ptr<GlobalKeyDeletion>& out)noexcept {
    return PlanSignedGlobalKeyMoveImpl(app,offset,out,false);
}
namespace {
struct GlobalMoveTopology {
    MMDApp& app;
    const std::uint64_t scene;
    const int frame;
    const bool camera;
    std::array<const void*,4+2*kModelSlotCount> pools{};
    explicit GlobalMoveTopology(MMDApp& a):app(a),scene(a.SceneGeneration()),frame(a.CurrentFrame()),camera(a.CameraMode()!=0),pools(Read(a)){}
    static auto Read(MMDApp& a) noexcept {
        std::array<const void*,4+2*kModelSlotCount> result{};
        result[0]=a.CameraKeys();result[1]=a.LightKeys();result[2]=a.ShadowKeys();result[3]=a.GravityKeys();
        for(unsigned slot=0;slot<kModelSlotCount;++slot){result[4+2*slot]=a.AccessoryKeys(slot);result[5+2*slot]=a.AccessorySlot(slot);}
        return result;
    }
    bool IsCurrent()const noexcept {
        return app.SceneGeneration()==scene&&app.CurrentFrame()==frame&&(app.CameraMode()!=0)==camera&&Read(app)==pools;
    }
    template<class Part>static void Visit(const Part& part,void* context,GlobalDeletionOwnerVisitor visit){part.VisitRetainedOwners(context,visit);}
};
}
MmsResult CaptureGlobalKeyMoveSource(MMDApp& app,std::uint64_t& remainingBytes,std::unique_ptr<KeyMoveSource>& out) noexcept {
    out.reset();return Boundary([&]()->MmsResult {
        using Guard=key_move_source::Guard<GlobalKeyDeletion,PreparedGlobalKeyDeletion,GlobalMoveTopology>;
        if(remainingBytes<sizeof(Guard))return MMS_E_MEMORY;
        auto guard=std::make_unique<Guard>(GlobalMoveTopology(app));
        if(auto r=PlanSignedGlobalKeyMoveImpl(app,0,guard->record,true))return r;
        if(!guard->record)return MMS_E_NOT_READY;
        auto balance=remainingBytes;
        if(auto r=guard->Prepare(balance))return r;
        out=std::move(guard);remainingBytes=balance;return MMS_OK;
    });
}

MmsResult PlanGlobalKeyDeletion(MMDApp& app,std::shared_ptr<HistoryChange>& out,bool selectedAtCurrentFrame)noexcept{
    out.reset();if(app.PlaybackActive()||app.FrameStepPlayback()||app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    if(app.CurrentFrame()<0)return MMS_E_ARGUMENT;
    std::shared_ptr<GlobalKeyDeletion> change;
    const auto result=PlanSignedGlobalKeyDeletion(app,change,selectedAtCurrentFrame);
    if(!result)out=std::move(change);return result;
}
}
#endif
