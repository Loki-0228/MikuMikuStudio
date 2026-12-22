#include "mikumikustudio/extended_names.hpp"
#include <charconv>
#include "mikumikustudio/frame_limits.hpp"
#define NOMINMAX
#include "mikumikustudio/bone_curve.hpp"
#include "linear_curve_controls.hpp"
#include "bone_curve_limits.hpp"
#include "mikumikustudio/native_edit_history.hpp"
#include "../plugins/scene_resource_budget.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

namespace mikumikustudio::bone_curve {
namespace {
namespace ac = animation_curve;
constexpr double pi = 3.14159265358979323846;
constexpr std::uint64_t registrationNodeBytes=(sizeof(int)+4*sizeof(void*)+alignof(void*)-1)/alignof(void*)*alignof(void*);
struct NativeKey {
    unsigned slot;
    mdl::BoneKey key;
    bone_scale::Matrix scale;
    bone_scale::Curve scaleCurve;
};
struct Entry {
    Tracks tracks;
    bool quaternionInterpolation = false;
    std::uint64_t nativeHash = 0;
    std::vector<NativeKey> baseline;
    std::set<int> registrations;
};
void SwapEntry(Entry& a,Entry& b) noexcept {
    for(std::size_t c=0;c<a.tracks.size();++c){a.tracks[c].keys.swap(b.tracks[c].keys);std::swap(a.tracks[c].discrete,b.tracks[c].discrete);}
    std::swap(a.quaternionInterpolation,b.quaternionInterpolation);
    std::swap(a.nativeHash,b.nativeHash);a.baseline.swap(b.baseline);a.registrations.swap(b.registrations);
}
using Curves = std::map<int, Entry>;
struct State {
    const void* identity = nullptr;
    Curves curves;
    unsigned deferredEdits = 0;
    std::array<Curves, 30> undo, redo;
    std::array<bool, 30> undoValid{}, redoValid{};
};
std::map<const unsigned char*, State> states;
bool Chain(const unsigned char* model, int bone, std::vector<unsigned>& slots) {
    if (!model || bone < 0 || unsigned(bone) >= mdl::Mdl(model)->boneCount) return false;
    const auto* pool = mdl::Mdl(model)->boneKeys;
    const auto capacity = mdl::BoneKeyCapacity(pool);
    if (!pool || unsigned(bone) >= capacity) return false;
    unsigned slot = unsigned(bone);
    for (std::size_t hops = 0; hops < capacity; ++hops) {
        if (slot >= capacity || (!slots.empty() && pool[slot].frame <= pool[slots.back()].frame)) return false;
        slots.push_back(slot);
        if (!pool[slot].next) return true;
        slot = pool[slot].next;
    }
    return false;
}
std::uint64_t Hash(const unsigned char* model, int bone) {
    if(!model||bone<0||unsigned(bone)>=mdl::Mdl(model)->boneCount)return 0;
    const auto* pool=mdl::Mdl(model)->boneKeys;const auto capacity=mdl::BoneKeyCapacity(pool);
    if(!pool||unsigned(bone)>=capacity)return 0;
    std::uint64_t hash = 14695981039346656037ull;
    const auto bytes = [&](const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) { hash ^= b[i]; hash *= 1099511628211ull; }
    };
    unsigned slot=unsigned(bone),previousFrame=0;
    for(std::size_t hop=0;hop<capacity;++hop) {
        if(slot>=capacity||(hop&&pool[slot].frame<=previousFrame))return 0;
        auto key = pool[slot];previousFrame=key.frame;
        key.allocated = 0; key.reserved[0] = key.reserved[1] = 0;
        bytes(&key, sizeof key);
        const auto scale = bone_scale::Key(model, slot);
        const auto curve = bone_scale::KeyCurve(model, slot);
        bytes(scale.v.data(), sizeof(float) * 9); bytes(curve.data(), curve.size());
        if(!key.next)return hash;
        slot=key.next;
    }
    return 0;
}
State* Current(const unsigned char* model) {
    auto it = states.find(model);
    if (it == states.end()) return nullptr;
    if (!model || it->second.identity != mdl::Mdl(model)->boneTable) {
        states.erase(it); return nullptr;
    }
    return &it->second;
}
bool Reconcile(const unsigned char* model, int bone, Entry& entry);
Entry* Current(const unsigned char* model, int bone) {
    auto* state = Current(model);
    if (!state) return nullptr;
    auto it = state->curves.find(bone);
    if (it == state->curves.end()) return nullptr;
    if (!Reconcile(model,bone,it->second)) return nullptr;
    return &it->second;
}
using RotationTracks = std::array<const ac::Track*,3>;
void Quaternion(const RotationTracks& tracks, double frame, float* q) {
    const double x = ac::Evaluate(*tracks[0], frame).value * pi / 360;
    const double y = ac::Evaluate(*tracks[1], frame).value * pi / 360;
    const double z = ac::Evaluate(*tracks[2], frame).value * pi / 360;
    const double sx = std::sin(x), cx = std::cos(x), sy = std::sin(y), cy = std::cos(y), sz = std::sin(z), cz = std::cos(z);
    q[0] = float(cy*sx*cz + sy*cx*sz); q[1] = float(sy*cx*cz - cy*sx*sz);
    q[2] = float(cy*cx*sz - sy*sx*cz); q[3] = float(cy*cx*cz + sy*sx*sz);
}
void Quaternion(const Tracks& tracks, double frame, float* q) {
    Quaternion(RotationTracks{&tracks[3],&tracks[4],&tracks[5]},frame,q);
}
bone_scale::Matrix Scale(const Tracks& tracks, double frame, bone_scale::Matrix matrix) {
    for (int row = 0; row < 3; ++row) {
        double norm = 0; for (int col = 0; col < 3; ++col) norm += double(matrix.v[row*3+col])*matrix.v[row*3+col];
        norm = std::sqrt(norm);
        const double value = ac::Evaluate(tracks[6+row], frame).value;
        for (int col = 0; col < 3; ++col)
            matrix.v[row*3+col] = float(norm > 1e-12 ? matrix.v[row*3+col]*value/norm : (col == row ? value : 0));
    }
    return matrix;
}
bool Snapshot(const unsigned char* model,int bone,std::vector<NativeKey>& out) {
    std::vector<unsigned> slots;
    if(!Chain(model,bone,slots))return false;
    out.reserve(slots.size());
    for(auto slot:slots){const auto& key=mdl::Mdl(model)->boneKeys[slot];
        if(key.frame>unsigned(frame_limits::maximum))return false;
        for(float value:key.position)if(!std::isfinite(value))return false;
        double norm=0;for(float value:key.rotation){if(!std::isfinite(value))return false;norm+=double(value)*value;}
        auto scale=bone_scale::Key(model,slot);
        if(norm<1e-20||!bone_scale::Valid(scale))return false;
        out.push_back({slot,key,scale,bone_scale::KeyCurve(model,slot)});
    }
    return !out.empty()&&out.front().key.frame==0;
}
std::array<double,3> Angles(const float* q,const std::array<double,3>& reference) {
    double norm=0;for(int c=0;c<4;++c)norm+=double(q[c])*q[c];
    const double inverse=1/std::sqrt(norm),x=q[0]*inverse,y=q[1]*inverse,z=q[2]*inverse,w=q[3]*inverse;
    const double rx=std::asin(std::clamp(2*(x*w-y*z),-1.0,1.0));
    const auto nearest=[](double value,double target){return value+360*std::round((target-value)/360);};
    std::array<double,3> angles;
    if(std::abs(std::cos(rx))<1e-7){
        // Keep the existing roll at the singularity instead of resetting it.
        angles={rx*180/pi,std::atan2(2*(y*w-x*z),1-2*(y*y+z*z))*180/pi,reference[2]};
        angles[1]+=rx>=0?reference[2]:-reference[2];
    }else angles={rx*180/pi,std::atan2(2*(x*z+y*w),1-2*(x*x+y*y))*180/pi,
                              std::atan2(2*(x*y+z*w),1-2*(x*x+z*z))*180/pi};
    auto alternate=std::array<double,3>{180-angles[0],angles[1]+180,angles[2]+180};
    double first=0,second=0;
    for(int c=0;c<3;++c){angles[c]=nearest(angles[c],reference[c]);alternate[c]=nearest(alternate[c],reference[c]);
        first+=std::pow(angles[c]-reference[c],2);second+=std::pow(alternate[c]-reference[c],2);}
    return second<first?alternate:angles;
}
bool SameRotation(const float* a,const float* b) {
    if(!std::memcmp(a,b,4*sizeof(float)))return true;
    double dot=0,aa=0,bb=0;for(int c=0;c<4;++c){dot+=double(a[c])*b[c];aa+=double(a[c])*a[c];bb+=double(b[c])*b[c];}
    return aa>0&&bb>0&&dot*dot/(aa*bb)>1-1e-14;
}
bool SamePose(const NativeKey& a,const NativeKey& b) {
    return !std::memcmp(a.key.position,b.key.position,sizeof a.key.position)&&
           SameRotation(a.key.rotation,b.key.rotation)&&a.scale==b.scale;
}
bone_scale::Curve Controls(const NativeKey& key,int channel) {
    if(channel>=6)return key.scaleCurve;
    const int lane=channel<3?channel:3;
    return {key.key.interpolation[lane],key.key.interpolation[4+lane],
            key.key.interpolation[8+lane],key.key.interpolation[12+lane]};
}
double ScaleValue(const bone_scale::Matrix& scale,int axis) {
    double norm=0;for(int c=0;c<3;++c)norm+=double(scale.v[axis*3+c])*scale.v[axis*3+c];
    return std::sqrt(norm);
}
bool FindOrInsert(ac::Track& track,int frame,std::size_t& index,std::string& error) {
    const auto found=std::lower_bound(track.keys.begin(),track.keys.end(),frame,[](const ac::Key& key,int f){return key.frame<f;});
    index=std::size_t(found-track.keys.begin());
    if(found!=track.keys.end()&&found->frame==frame)return true;
    return ac::InsertPreservingShape(track,frame,index,error)!=ac::InsertResult::Rejected;
}
bool ReconcileSnapshot(Entry& entry,std::uint64_t hash,std::vector<NativeKey> fresh,
    const std::vector<std::pair<int,int>>* frameMap=nullptr) {
    if(hash==entry.nativeHash&&entry.registrations.empty()&&!frameMap)return true;
    // Stable native slots distinguish retiming from registration. A recycled
    // slot with a different frame and pose is a deletion followed by insertion.
    std::map<unsigned,std::size_t> bySlot;
    std::map<int,std::size_t> byFrame;
    for(std::size_t i=0;i<entry.baseline.size();++i){bySlot.emplace(entry.baseline[i].slot,i);byFrame.emplace(int(entry.baseline[i].key.frame),i);}
    std::vector<int> match(fresh.size(),-1);std::set<std::size_t> used;
    if(frameMap){
        std::map<int,std::size_t> targets;std::set<int> oldFrames,newFrames;
        for(std::size_t i=0;i<fresh.size();++i)targets.emplace(int(fresh[i].key.frame),i);
        bool anchor=false;
        for(const auto& item:*frameMap){
            if(item.first<0||item.second<0||item.first>frame_limits::maximum||item.second>frame_limits::maximum||
                !oldFrames.insert(item.first).second||!newFrames.insert(item.second).second)
                throw std::invalid_argument("bone curve frame remap");
            const auto old=byFrame.find(item.first),target=targets.find(item.second);
            if(old==byFrame.end()||target==targets.end())throw std::invalid_argument("bone curve remap row");
            if(item.second==0)anchor=true;
            match[target->second]=int(old->second);used.insert(old->second);
        }
        if(!anchor)throw std::invalid_argument("bone curve remap has no frame zero");
    }else{
    for(std::size_t i=0;i<fresh.size();++i){auto found=bySlot.find(fresh[i].slot);
        if(found!=bySlot.end()&&(entry.baseline[found->second].key.frame==fresh[i].key.frame||
            (!entry.registrations.count(int(fresh[i].key.frame))&&SamePose(entry.baseline[found->second],fresh[i])))){
            match[i]=int(found->second);used.insert(found->second);}}
    for(std::size_t i=0;i<fresh.size();++i)if(match[i]<0){auto found=byFrame.find(int(fresh[i].key.frame));
        if(found!=byFrame.end()&&!used.count(found->second)){match[i]=int(found->second);used.insert(found->second);}}
    }
    std::map<int,int> frames;
    for(std::size_t i=0;i<fresh.size();++i)if(match[i]>=0)frames.emplace(int(entry.baseline[match[i]].key.frame),int(fresh[i].key.frame));
    Tracks tracks=entry.tracks;
    if(frameMap&&match[0]>=0){
        const auto sourceFrame=int(entry.baseline[match[0]].key.frame);
        for(auto& track:tracks){std::size_t at=0;std::string error;
            if(!FindOrInsert(track,sourceFrame,at,error))return false;
        }
    }
    for(auto& track:tracks){const auto original=track.keys;track.keys.clear();
        for(std::size_t i=0;i<original.size();++i){auto moved=frames.find(original[i].frame);if(moved==frames.end())continue;
            auto key=original[i];key.frame=moved->second;
            // Keep normalized handle positions when stretching an interval.
            if(i){auto previous=frames.find(original[i-1].frame);if(previous!=frames.end()&&previous->second<key.frame)
                key.inSlope*=double(original[i].frame-original[i-1].frame)/(key.frame-previous->second);}
            if(i+1<original.size()){auto next=frames.find(original[i+1].frame);if(next!=frames.end()&&next->second>key.frame)
                key.outSlope*=double(original[i+1].frame-original[i].frame)/(next->second-key.frame);}
            track.keys.push_back(key);
        }
        std::sort(track.keys.begin(),track.keys.end(),[](const auto&a,const auto&b){return a.frame<b.frame;});
        if(track.keys.empty()||track.keys.front().frame!=0)return false;
        // Deleting a middle key joins handles that previously belonged to
        // different intervals. Keep their slopes but fit their time weights.
        for(std::size_t i=1;i<track.keys.size();++i){auto& a=track.keys[i-1];auto& b=track.keys[i];
            const double sum=a.outWeight+b.inWeight;
            if(sum>0.9999){a.outWeight=std::clamp(a.outWeight*0.9998/sum,0.0001,0.9997);b.inWeight=0.9998-a.outWeight;}}
    }
    std::string error;
    for(std::size_t i=0;i<fresh.size();++i){const auto& native=fresh[i];const int frame=int(native.key.frame);
        const NativeKey* old=match[i]<0?nullptr:&entry.baseline[match[i]];
        const bool registered=entry.registrations.count(frame)!=0;
        const bool rotationChanged=!old||!SameRotation(old->key.rotation,native.key.rotation);
        std::array<double,3> reference{};
        for(int axis=0;axis<3;++axis)reference[axis]=ac::Evaluate(tracks[3+axis],frame).value;
        const auto angles=Angles(native.key.rotation,reference);
        for(int c=0;c<9;++c){auto& track=tracks[c];
            const double value=c<3?native.key.position[c]:c<6?angles[c-3]:ScaleValue(native.scale,c-6);
            const bool changed=!old||(c<3?native.key.position[c]!=old->key.position[c]:c<6?rotationChanged:
                ScaleValue(native.scale,c-6)!=ScaleValue(old->scale,c-6));
            const bool controlsChanged=old?Controls(*old,c)!=Controls(native,c):!bone_scale::Linear(Controls(native,c));
            if(!changed&&!controlsChanged&&!registered)continue;
            std::size_t at=0;
            if(!FindOrInsert(track,frame,at,error))return false;
            // Untouched float proxies must not quantize high precision values
            // or remove full Euler revolutions from an existing authored key.
            if(changed){const double tolerance=c<3?0:1e-5;
                if(c<3?float(track.keys[at].value)!=float(value):std::abs(track.keys[at].value-value)>tolerance)
                    track.keys[at].value=value;
            }
            if(controlsChanged&&at){const auto controls=Controls(native,c);
                // The native destination owns the interval beginning at the
                // preceding native row, even when this lane had no key there.
                std::size_t start=0;
                if(!FindOrInsert(track,int(fresh[i-1].key.frame),start,error))return false;
                at=std::size_t(std::lower_bound(track.keys.begin(),track.keys.end(),frame,[](const ac::Key& k,int f){return k.frame<f;})-track.keys.begin());
                auto& a=track.keys[at-1];auto& b=track.keys[at];
                const double x1=std::clamp(controls[0]/127.0,0.0002,0.9996),x2=std::clamp(controls[2]/127.0,x1+0.0002,0.9998);
                const double rate=(b.value-a.value)/double(b.frame-a.frame);
                a.outWeight=x1;b.inWeight=1-x2;a.outSlope=controls[1]/127.0/x1*rate;b.inSlope=(1-controls[3]/127.0)/(1-x2)*rate;
                a.tangent=b.tangent=ac::Tangent::Free;b.interpolation=ac::Interpolation::Bezier;
            }
        }
    }
    for(const auto& track:tracks)if(!ac::Validate(track,error))return false;
    entry.tracks=std::move(tracks);entry.baseline=std::move(fresh);entry.nativeHash=hash;entry.registrations.clear();
    return true;
}
bool Reconcile(const unsigned char* model,int bone,Entry& entry) {
    if(const auto* state=Current(model);state&&state->deferredEdits)return true;
    const auto hash=Hash(model,bone);if(!hash)return false;
    if(hash==entry.nativeHash&&entry.registrations.empty())return true;
    std::vector<NativeKey> fresh;if(!Snapshot(model,bone,fresh))return false;
    Entry next=entry;
    if(!ReconcileSnapshot(next,hash,std::move(fresh)))return false;
    SwapEntry(entry,next);return true;
}
std::string StableId(const unsigned char* model, int bone, int channel) {
    std::string id = "bone/" + std::to_string(bone) + "/" + std::to_string(channel) + "/";
    const auto* name = mdl::Mdl(model)->boneTable[bone].name;
    constexpr char hex[] = "0123456789abcdef";
    for (int i=0; i<20; ++i) { const auto b=static_cast<unsigned char>(name[i]); id+=hex[b>>4]; id+=hex[b&15]; }
    return id;
}
std::string PmmKey(int slot) { return "org.mikumikustudio.model." + std::to_string(slot) + ".boneCurve.v1"; }
}
struct RangeRetime::Impl {
    unsigned char* model=nullptr;
    const void* identity=nullptr;
    Curves curves;
    bool ready=false,active=false;
};
RangeRetime::RangeRetime(unsigned char* model,int first,int last,double scale) noexcept {
    try{
    impl_=std::make_unique<Impl>();
    impl_->model=model;
    if(!model||first<0||last<first||!std::isfinite(scale)||scale<=0)return;
    auto* state=Current(model);
    if(state&&state->deferredEdits)return;
    Synchronize(model);state=Current(model);
    if(!state){impl_->ready=true;return;}
    impl_->identity=state->identity;impl_->curves=state->curves;
    const auto mapped=[=](int frame){
        if(frame<first)return double(frame);
        const double span=std::trunc(double(last-first)*scale);
        return frame<=last?double(first)+std::trunc(double(frame-first)*scale):double(frame)+span-(last-first);
    };
    std::string error;
    for(auto& pair:impl_->curves){
        std::map<int,std::pair<unsigned,int>> winners;std::map<int,unsigned> counts;
        for(const auto& native:pair.second.baseline){const double frame=mapped(int(native.key.frame));
            if(!std::isfinite(frame)||frame<0||frame>frame_limits::maximum)return;
            const int destination=int(frame);++counts[destination];
            const auto found=winners.find(destination);
            if(found==winners.end()||native.slot>found->second.first)winners[destination]={native.slot,int(native.key.frame)};
        }
        for(auto& track:pair.second.tracks){
        if(std::all_of(track.keys.begin(),track.keys.end(),[&](const auto& key){return mapped(key.frame)==key.frame;}))continue;
        // Native registration iterates old pool slots, so the last slot wins
        // a collapsed frame (including zero). Sample missing sparse lane keys
        // at that source before merging, preserving their authored precision.
        for(const auto& winner:winners)if(counts.at(winner.first)>1){std::size_t at=0;
            if(!FindOrInsert(track,winner.second.second,at,error))return;}
        const auto original=track.keys;std::vector<std::size_t> chosen;track.keys.clear();
        for(std::size_t i=0;i<original.size();++i){
            const double frame=mapped(original[i].frame);
            if(!std::isfinite(frame)||frame<0||frame>frame_limits::maximum)return;
            auto key=original[i];key.frame=int(frame);
            const auto winner=winners.find(key.frame);
            if(winner!=winners.end()&&counts.at(key.frame)>1&&original[i].frame!=winner->second.second)continue;
            if(!track.keys.empty()&&track.keys.back().frame==key.frame){
                track.keys.back()=key;chosen.back()=i;
            }else{track.keys.push_back(key);chosen.push_back(i);}
        }
        for(std::size_t i=0;i<track.keys.size();++i){auto& key=track.keys[i];bool freezeAutomatic=false;
            if(i){const int oldSpan=original[chosen[i]].frame-original[chosen[i-1]].frame,newSpan=key.frame-track.keys[i-1].frame;
                key.inSlope*=double(oldSpan)/newSpan;
                freezeAutomatic=chosen[i-1]+1!=chosen[i]||oldSpan!=newSpan;}
            if(i+1<track.keys.size()){const int oldSpan=original[chosen[i+1]].frame-original[chosen[i]].frame,newSpan=track.keys[i+1].frame-key.frame;
                key.outSlope*=double(oldSpan)/newSpan;
                freezeAutomatic=freezeAutomatic||chosen[i]+1!=chosen[i+1]||oldSpan!=newSpan;}
            if(freezeAutomatic&&key.tangent==ac::Tangent::Automatic)key.tangent=ac::Tangent::Free;
            if(i&&chosen[i-1]+1!=chosen[i]){auto& previous=track.keys[i-1];const double sum=previous.outWeight+key.inWeight;
                if(sum>0.9999){previous.outWeight=std::clamp(previous.outWeight*0.9998/sum,0.0001,0.9997);key.inWeight=0.9998-previous.outWeight;}}
        }
        if(!ac::Validate(track,error))return;
        }
    }
    ++state->deferredEdits;impl_->active=true;impl_->ready=true;
    }catch(...){/* Preparation has not started the native edit. */}
}
RangeRetime::~RangeRetime(){
    if(impl_&&impl_->active)if(auto* state=Current(impl_->model);state&&state->identity==impl_->identity){
        --state->deferredEdits;
        // A failed registrar may have changed only part of the native pool.
        // Never attach the fully prepared curves to that incomplete result.
        try{Synchronize(impl_->model);}catch(...){/* Preserve authoring for a later reconciliation retry. */}
    }
}
bool RangeRetime::Ready()const noexcept{return impl_&&impl_->ready;}
bool RangeRetime::Complete() noexcept {
    try{
    if(!impl_)return false;
    if(!impl_->ready)return false;if(!impl_->active)return true;
    auto* state=Current(impl_->model);if(!state||state->identity!=impl_->identity)return false;
    for(auto& pair:impl_->curves){pair.second.baseline.clear();
        if(!Snapshot(impl_->model,pair.first,pair.second.baseline))return false;
        pair.second.nativeHash=Hash(impl_->model,pair.first);if(!pair.second.nativeHash)return false;
        pair.second.registrations.clear();}
    state->curves.swap(impl_->curves);--state->deferredEdits;impl_->active=false;return true;
    }catch(...){return false;}
}
bool Read(const unsigned char* model, int bone, Tracks& out) {
    auto* entry = Current(model, bone); if (!entry) return false;
    out = entry->tracks; return true;
}
bool Has(const unsigned char* model, int bone) {
    try{return Current(model,bone)!=nullptr;}
    catch(const std::bad_alloc&){return false;} // Keep the author; drawing may use the native fallback.
}
bool HasAuthoredTrack(const unsigned char* model, int bone) noexcept {
    const auto found = states.find(model);
    return model && found != states.end() && found->second.identity == mdl::Mdl(model)->boneTable &&
        found->second.curves.find(bone) != found->second.curves.end();
}
bool QuaternionInterpolation(const unsigned char* model, int bone) {
    const auto* entry=Current(model,bone);return entry && entry->quaternionInterpolation;
}
bool SetQuaternionInterpolation(unsigned char* model, int bone, bool enabled) {
    auto* entry=Current(model,bone);if(!entry)return false;
    entry->quaternionInterpolation=enabled;return true;
}
static void SampleRotation(const RotationTracks& tracks, double frame, float* out) {
    double first=-1e300,last=1e300;
    for(int c=0;c<3;++c) {
        const auto& keys=tracks[c]->keys;
        auto upper=std::upper_bound(keys.begin(),keys.end(),frame,[](double f,const ac::Key& key){return f<key.frame;});
        if(upper!=keys.end())last=std::min(last,double(upper->frame));
        if(upper!=keys.begin())first=std::max(first,double((upper-1)->frame));
    }
    if(first==-1e300 || last==1e300 || frame==first){Quaternion(tracks,frame,out);return;}
    float a[4],b[4];Quaternion(tracks,first,a);Quaternion(tracks,last,b);
    double dot=0;for(int i=0;i<4;++i)dot+=double(a[i])*b[i];
    if(dot<0){dot=-dot;for(float& value:b)value=-value;}
    const double t=(frame-first)/(last-first);
    double wa=1-t,wb=t;
    if(dot<0.9995){const double angle=std::acos(std::clamp(dot,0.0,1.0));const double sine=std::sin(angle);
        wa=std::sin((1-t)*angle)/sine;wb=std::sin(t*angle)/sine;}
    double norm=0;for(int i=0;i<4;++i){out[i]=float(wa*a[i]+wb*b[i]);norm+=double(out[i])*out[i];}
    norm=std::sqrt(norm);for(int i=0;i<4;++i)out[i]=float(out[i]/norm);
}
void SampleQuaternion(const Tracks& tracks, double frame, float* out) {
    SampleRotation(RotationTracks{&tracks[3],&tracks[4],&tracks[5]},frame,out);
}
void SampleAuthoredPose(const Tracks& tracks,bool quaternion,double frame,float* position,float* rotation,bone_scale::Matrix& scale) {
    for(int axis=0;axis<3;++axis)position[axis]=float(ac::Evaluate(tracks[axis],frame).value);
    if(quaternion)SampleQuaternion(tracks,frame,rotation);
    else Quaternion(RotationTracks{&tracks[3],&tracks[4],&tracks[5]},frame,rotation);
    scale=Scale(tracks,frame,scale);
}
std::array<double,3> EulerNear(const float* rotation,const std::array<double,3>& reference){return Angles(rotation,reference);}
double SampleQuaternionAngle(const Tracks& tracks, double frame, int axis, const ac::Track* edited) {
    RotationTracks rotation{&tracks[3],&tracks[4],&tracks[5]};
    if(edited)rotation[axis]=edited;
    float q[4];SampleRotation(rotation,frame,q);
    const double x=q[0],y=q[1],z=q[2],w=q[3];
    const double rx=std::asin(std::clamp(-2*(y*z-x*w),-1.0,1.0));
    double angles[]={rx,std::atan2(2*(x*z+y*w),1-2*(x*x+y*y)),std::atan2(2*(x*y+z*w),1-2*(x*x+z*z))};
    if(std::abs(std::cos(rx))<1e-7){angles[1]=std::atan2(-2*(x*z-y*w),1-2*(y*y+z*z));angles[2]=0;}
    const double value=angles[axis]*180/pi;
    const double reference=ac::Evaluate(*rotation[axis],frame).value;
    return value+360*std::round((reference-value)/360);
}
void Synchronize(const unsigned char* model) {
    if(auto* state=Current(model)){
        auto next=state->curves;
        for(auto& pair:next)Reconcile(model,pair.first,pair.second);
        state->curves.swap(next);
    }
}
void ReconcileRegisteredFrame(const unsigned char* model,int bone,int frame) noexcept {
    try{
        auto* state=Current(model);if(!state||state->deferredEdits||frame<0||frame>frame_limits::maximum)return;
        auto found=state->curves.find(bone);if(found!=state->curves.end())found->second.registrations.insert(frame);
    }catch(...){
        // A completed legacy registration cannot be rolled back by a failed
        // best-effort notification; set insertion retains its old value.
    }
}
bone_scale::Curve MirrorRate(const Tracks& tracks, int start, int end, int lane, bone_scale::Curve fallback) {
    const int first = lane == 4 ? 6 : lane;
    const int count = lane < 3 ? 1 : 3;
    std::optional<bone_scale::Curve> result;
    for (int axis = first; axis < first + count; ++axis) {
        const auto& track = tracks[axis];
        const auto it = std::lower_bound(track.keys.begin(), track.keys.end(), end,
            [](const auto& key, int frame) { return key.frame < frame; });
        if (it == track.keys.begin() || it == track.keys.end() || it->frame != end || (it - 1)->frame != start)
            return fallback;
        const auto& a = *(it - 1);
        const auto& b = *it;
        if (b.interpolation == ac::Interpolation::Step) return fallback;
        if (a.value == b.value && (b.interpolation == ac::Interpolation::Linear ||
            (a.outSlope == 0 && b.inSlope == 0))) continue;
        auto rate = bone_scale::LinearCurve();
        if (b.interpolation == ac::Interpolation::Linear) {
            const auto mapped = ac::LinearControls(track, std::size_t(it-track.keys.begin()));
            for (std::size_t i = 0; i < mapped.size(); ++i) rate[i] = std::uint8_t(mapped[i]);
        } else if (b.interpolation == ac::Interpolation::Bezier) {
            const double x1 = std::clamp(fallback[0]/127.0, 0.0002, 0.9996);
            const double x2 = std::clamp(fallback[2]/127.0, x1+0.0002, 0.9998);
            const double slope = (b.value-a.value)/double(b.frame-a.frame);
            rate = fallback;
            if (a.outWeight != x1 || b.inWeight != 1-x2 ||
                a.outSlope != fallback[1]/127.0/x1*slope ||
                b.inSlope != (1-fallback[3]/127.0)/(1-x2)*slope) {
                std::array<double,4> mapped{};
                if (!ac::GetMmdControls(track, std::size_t(it-track.keys.begin()), mapped)) return fallback;
                for (std::size_t i = 0; i < mapped.size(); ++i) rate[i] = std::uint8_t(mapped[i]);
            }
        }
        if (result && *result != rate) return fallback;
        result = rate;
    }
    return result.value_or(fallback);
}
bone_scale::Curve MirrorTiming(const Tracks& tracks, int previousFrame, bool existing,
                              mdl::BoneKey& key, bone_scale::Curve scaleCurve) {
    if(previousFrame<0)return scaleCurve;
    for(int lane=0;lane<4;++lane){
        auto rate=bone_scale::LinearCurve();
        if(existing)for(int k=0;k<4;++k)rate[k]=key.interpolation[lane+k*4];
        rate=MirrorRate(tracks,previousFrame,int(key.frame),lane,rate);
        for(int k=0;k<4;++k)key.interpolation[lane+k*4]=rate[k];
    }
    return MirrorRate(tracks,previousFrame,int(key.frame),4,scaleCurve);
}
bool Write(unsigned char* model, int bone, const Tracks& tracks, std::string& error) {
    error.clear();
    std::vector<unsigned> oldSlots;
    if (!Chain(model, bone, oldSlots)) { error="Invalid bone key chain."; return false; }
    std::set<int> frames;
    for (const auto& track : tracks) {
        if (!ac::Validate(track, error)) return false;
        if (track.discrete || track.keys.empty() || track.keys.front().frame != 0 || track.keys.back().frame > mikumikustudio::frame_limits::maximum) {
            error="Bone curves must keep frame zero and use representable nonnegative frame numbers."; return false;
        }
        for (const auto& key : track.keys) {
            if (!ValidComponent(key.value) || !ValidComponent(key.inSlope) || !ValidComponent(key.outSlope)) {
                error="Bone curve value or slope is too large."; return false;
            }
            frames.insert(key.frame);
        }
    }
    // A positive control hull also bounds weighted overshoot between keys.
    for(int c=6;c<9;++c){
        const auto& keys=tracks[c].keys;
        for(std::size_t i=0;i<keys.size();++i){
            if(!ValidScale(keys[i].value)){error="Scale must stay inside 0.001..1000.";return false;}
            if(i&&keys[i].interpolation==ac::Interpolation::Bezier){
                const auto&a=keys[i-1];const auto&b=keys[i];const double span=double(b.frame)-a.frame;
                if(!ValidHandle(c,a.value,a.outSlope,a.outWeight,span,true)||
                   !ValidHandle(c,b.value,b.inSlope,b.inWeight,span,false)){
                    error="Scale handles must stay inside 0.001..1000.";return false;
                }
            }
        }
    }
    try {
        auto& record = *mdl::Mdl(model);
        auto* pool = mdl::BoneKeys(model);
        auto capacity = mdl::BoneKeyCapacity(pool);
        std::vector<unsigned> slots = oldSlots;
        for (std::size_t i=record.boneCount; slots.size()<frames.size() && i<capacity; ++i)
            if (!pool[i].frame && std::find(oldSlots.begin(),oldSlots.end(),i)==oldSlots.end()) slots.push_back(unsigned(i));
        const auto missing = frames.size()>slots.size() ? frames.size()-slots.size() : 0;
        if (missing && !mdl::BoneKeyPoolEnsure(record, capacity+missing)) { error="Cannot allocate bone keys."; return false; }
        for (std::size_t i=0; i<missing; ++i) slots.push_back(unsigned(capacity+i));
        pool = mdl::BoneKeys(model);
        std::vector<mdl::BoneKey> keys; keys.reserve(frames.size());
        auto scaleState = bone_scale::Capture(model);
        const bool sameFrames=frames.size()==oldSlots.size()&&
            std::equal(frames.begin(),frames.end(),oldSlots.begin(),
                [&](int frame,unsigned slot){return pool[slot].frame==unsigned(frame);});
        std::size_t at=0;
        for (int frame : frames) {
            while (at+1<oldSlots.size() && pool[oldSlots[at+1]].frame<=unsigned(frame)) ++at;
            mdl::BoneKey key = pool[oldSlots[at]];
            key.frame=unsigned(frame);
            if(!sameFrames)key.allocated=1;
            key.previous=keys.empty()?0:slots[keys.size()-1];
            key.next=keys.size()+1<frames.size()?slots[keys.size()+1]:0;
            for (int c=0;c<3;++c) key.position[c]=float(ac::Evaluate(tracks[c],frame).value);
            Quaternion(tracks,frame,key.rotation);
            auto scaleCurve=bone_scale::LinearCurve();
            const bool existing=pool[oldSlots[at]].frame==unsigned(frame);
            if(existing)scaleCurve=bone_scale::KeyCurve(model,int(oldSlots[at]));
            scaleCurve=MirrorTiming(tracks,keys.empty()?-1:int(keys.back().frame),existing,key,scaleCurve);
            auto scale=Scale(tracks,frame,bone_scale::Sample(model,bone,frame));
            if(!bone_scale::Valid(scale)){error="Invalid bone scale.";return false;}
            scaleState.keys[int(slots[keys.size()])]=scale;
            const int slot=int(slots[keys.size()]);
            if(scaleCurve==bone_scale::LinearCurve())scaleState.curves.erase(slot);
            else scaleState.curves[slot]=scaleCurve;
            keys.push_back(key);
        }
        for(std::size_t i=frames.size();i<oldSlots.size();++i){scaleState.keys.erase(int(oldSlots[i]));scaleState.curves.erase(int(oldSlots[i]));}
        auto state = Current(model) ? *Current(model) : State{};
        state.identity=record.boneTable;
        Entry authored;authored.tracks=tracks;authored.baseline.reserve(keys.size());
        auto previous=state.curves.find(bone);
        if(previous!=state.curves.end())authored.quaternionInterpolation=previous->second.quaternionInterpolation;
        for(std::size_t i=0;i<keys.size();++i){
            const int slot=int(slots[i]);
            const auto rate=scaleState.curves.find(slot);
            authored.baseline.push_back({slots[i],keys[i],scaleState.keys.at(slot),
                rate==scaleState.curves.end()?bone_scale::LinearCurve():rate->second});
        }
        state.curves[bone]=std::move(authored);
        // Prepare all allocating work before publishing native keys and curves.
        auto& target=states[model];
        if(!bone_scale::Restore(model,std::move(scaleState))){error="Cannot store bone scale.";return false;}
        for(std::size_t i=0;i<keys.size();++i)pool[slots[i]]=keys[i];
        for(std::size_t i=keys.size();i<oldSlots.size();++i)pool[oldSlots[i]]={};
        record.searchCursor=int(record.boneCount);
        record.maxFrame=std::max(record.maxFrame,static_cast<std::uint32_t>(*frames.rbegin()));
        if(record.boneKeyCursors)record.boneKeyCursors[bone]=unsigned(bone);
        if(record.boneTrackActive)record.boneTrackActive[bone]=1;
        target=std::move(state);
        target.curves[bone].nativeHash=Hash(model,bone);
        return true;
    } catch(const std::exception& e) { error=e.what(); return false; }
}
void Evaluate(unsigned char* model, double frame) {
    if(!model||!std::isfinite(frame)||!mdl::Bones(model))return;
    auto* state=Current(model);if(!state)return;
    for(auto& pair:state->curves){
        if(!Reconcile(model,pair.first,pair.second))continue;
        auto& bone=mdl::Bones(model)[pair.first];const auto& tracks=pair.second.tracks;
        for(int c=0;c<3;++c)bone.trans[c]=float(ac::Evaluate(tracks[c],frame).value);
        if(pair.second.quaternionInterpolation)SampleQuaternion(tracks,frame,bone.rotQuat);
        else Quaternion(tracks,frame,bone.rotQuat);
        bone_scale::SetPose(model,pair.first,Scale(tracks,frame,bone_scale::Pose(model,pair.first)));
    }
}
void EvaluatePlayback(unsigned char* model, double frame) {
    if(!model||!std::isfinite(frame)||!mdl::Bones(model))return;
    auto* state=Current(model);if(!state)return;
    const auto boneCount = mdl::Mdl(model)->boneCount;
    for(auto& pair:state->curves){
        if(pair.first<0||unsigned(pair.first)>=boneCount)continue;
        auto& bone=mdl::Bones(model)[pair.first];const auto& tracks=pair.second.tracks;
        for(int c=0;c<3;++c)bone.trans[c]=float(ac::Evaluate(tracks[c],frame).value);
        if(pair.second.quaternionInterpolation)SampleQuaternion(tracks,frame,bone.rotQuat);
        else Quaternion(tracks,frame,bone.rotQuat);
        bone_scale::SetPose(model,pair.first,Scale(tracks,frame,bone_scale::Pose(model,pair.first)));
    }
}
void Forget(unsigned char* model){states.erase(model);}
void Reset(){states.clear();}
void CaptureUndo(unsigned char* model,unsigned ring){
    if(!model||ring>=30)return;
    Synchronize(model);
    auto& s=states[model];s.identity=mdl::Mdl(model)->boneTable;s.undo[ring]=s.curves;s.undoValid[ring]=true;s.redoValid[ring]=false;
}
void Undo(unsigned char* model,unsigned ring){auto* s=Current(model);if(s&&ring<30&&s->undoValid[ring]){s->redo[ring]=s->curves;s->redoValid[ring]=true;s->curves=s->undo[ring];}}
void Redo(unsigned char* model,unsigned ring){auto* s=Current(model);if(s&&ring<30&&s->redoValid[ring])s->curves=s->redo[ring];}
namespace {
bool SameEntry(const Entry& a,const Entry& b) noexcept {
    if(a.quaternionInterpolation!=b.quaternionInterpolation||a.nativeHash!=b.nativeHash||a.registrations!=b.registrations||a.baseline.size()!=b.baseline.size())return false;
    for(std::size_t i=0;i<a.baseline.size();++i){const auto& x=a.baseline[i];const auto& y=b.baseline[i];
        auto xKey=x.key,yKey=y.key;xKey.allocated=yKey.allocated=0;
        xKey.reserved[0]=xKey.reserved[1]=yKey.reserved[0]=yKey.reserved[1]=0;
        if(x.slot!=y.slot||std::memcmp(&xKey,&yKey,sizeof(xKey))||x.scale!=y.scale||x.scaleCurve!=y.scaleCurve)return false;}
    for(unsigned c=0;c<9;++c){const auto& x=a.tracks[c];const auto& y=b.tracks[c];
        if(x.discrete!=y.discrete||x.keys.size()!=y.keys.size())return false;
        for(std::size_t i=0;i<x.keys.size();++i){const auto& p=x.keys[i];const auto& q=y.keys[i];
            if(p.frame!=q.frame||p.value!=q.value||p.inSlope!=q.inSlope||p.outSlope!=q.outSlope||
                p.inWeight!=q.inWeight||p.outWeight!=q.outWeight||p.interpolation!=q.interpolation||p.tangent!=q.tangent)return false;
        }
    }
    return true;
}
bool SameCurves(const Curves& a,const Curves& b) noexcept {
    if(a.size()!=b.size())return false;
    auto right=b.begin();
    for(const auto& left:a){
        if(left.first!=right->first||!SameEntry(left.second,right->second))return false;
        ++right;
    }
    return true;
}
bool SameHistory(const State& a,const State& b) noexcept {
    if(a.identity!=b.identity||a.undoValid!=b.undoValid||a.redoValid!=b.redoValid||!SameCurves(a.curves,b.curves))return false;
    for(unsigned i=0;i<30;++i)if(!SameCurves(a.undo[i],b.undo[i])||!SameCurves(a.redo[i],b.redo[i]))return false;
    return true;
}
#if !MMD_ORIGINAL_PROFILE
class UndoCaptureState final:public native_history::SideState {
    unsigned char* model_;unsigned ring_;const void* identity_;
    State* expected_=nullptr;
    Curves current_,saved_;
public:
    UndoCaptureState(unsigned char* model,unsigned ring):model_(model),ring_(ring),identity_(mdl::Mdl(model)->boneTable){
        if(ring>=30)throw std::invalid_argument("bone curve undo ring");
        const auto found=states.find(model);expected_=found==states.end()?nullptr:&found->second;
        if(expected_&&expected_->identity!=identity_)throw std::invalid_argument("bone curve undo identity");
        if(!expected_)return;
        current_=expected_->curves;
        for(auto& pair:current_)if(!Reconcile(model,pair.first,pair.second))throw std::invalid_argument("bone curve undo source");
        saved_=current_;
    }
    bool IsCurrent()const noexcept override {
        if(mdl::Mdl(model_)->boneTable!=identity_)return false;
        const auto found=states.find(model_);const auto* current=found==states.end()?nullptr:&found->second;
        return current==expected_;
    }
    void Publish()noexcept override {
        if(!expected_)return;
        expected_->curves.swap(current_);expected_->undo[ring_].swap(saved_);
        expected_->undoValid[ring_]=true;expected_->redoValid[ring_]=false;
    }
};
#endif
class HistoryState final:public native_history::SideState {
    unsigned char* model_;
    bool present_;
    State before_,after_;
public:
    HistoryState(unsigned char* model,const std::vector<native_history::RingStep>& steps):model_(model),present_(states.find(model)!=states.end()) {
        if(!present_)return;
        before_=states.find(model)->second;after_=before_;
        if(after_.identity!=mdl::Mdl(model)->boneTable)return;
        // Reconcile only the candidate. The current edited curves must enter
        // redo even if no read/render observed the last native edit before undo.
        for(auto& pair:after_.curves)if(!Reconcile(model_,pair.first,pair.second))
            throw std::invalid_argument("bone curve history native track");
        for(const auto& step:steps){const auto ring=step.slot;
            if(step.redo){if(after_.redoValid[ring])after_.curves=after_.redo[ring];}
            else if(after_.undoValid[ring]){after_.redo[ring]=after_.curves;after_.redoValid[ring]=true;after_.curves=after_.undo[ring];}
        }
    }
    bool IsCurrent() const noexcept override {
        const auto it=states.find(model_);
        return present_?it!=states.end()&&SameHistory(it->second,before_):it==states.end();
    }
    void Publish() noexcept override {
        if(!present_)return;
        auto& live=states.find(model_)->second;
        live.curves.swap(after_.curves);
        for(unsigned i=0;i<30;++i){live.undo[i].swap(after_.undo[i]);live.redo[i].swap(after_.redo[i]);}
        live.undoValid.swap(after_.undoValid);live.redoValid.swap(after_.redoValid);std::swap(live.identity,after_.identity);
    }
};
}
#if !MMD_ORIGINAL_PROFILE
std::unique_ptr<native_history::SideState> PrepareUndoCapture(unsigned char* model,unsigned ring){
    if(!model)throw std::invalid_argument("bone curve undo model");
    return std::make_unique<UndoCaptureState>(model,ring);
}
#endif
std::unique_ptr<native_history::SideState> PrepareHistory(unsigned char* model,const std::vector<native_history::RingStep>& steps) {
    return std::make_unique<HistoryState>(model,steps);
}
#if !MMD_ORIGINAL_PROFILE
namespace {
std::vector<NativeKey> SnapshotTarget(const NativeKeyView& view,int bone,std::uint32_t boneCount) {
    if(!view.key||!view.scale||view.capacity>std::size_t(UINT32_MAX)||boneCount>view.capacity||bone<0||unsigned(bone)>=boneCount)
        throw std::invalid_argument("bone curve target view");
    std::vector<NativeKey> result;unsigned slot=unsigned(bone),previous=0,previousFrame=0;bool ended=false;
    for(std::size_t hops=0;hops<view.capacity;++hops){
        if(slot>=view.capacity||(hops&&slot<boneCount))throw std::invalid_argument("bone curve target slot");
        const auto* key=view.key(view.context,slot);bone_scale::Matrix scale;bone_scale::Curve curve;
        if(!key||(!hops&&key->frame)||(hops&&(key->frame<=previousFrame||key->previous!=previous))||
            key->frame>unsigned(frame_limits::maximum)||key->next>=view.capacity||
            !view.scale(view.context,slot,scale,curve)||!bone_scale::Valid(scale))throw std::invalid_argument("bone curve target chain");
        double norm=0;for(float value:key->position)if(!std::isfinite(value))throw std::invalid_argument("bone curve target position");
        for(float value:key->rotation){if(!std::isfinite(value))throw std::invalid_argument("bone curve target rotation");norm+=double(value)*value;}
        if(norm<1e-20)throw std::invalid_argument("bone curve target quaternion");
        for(auto value:curve)if(value>127)throw std::invalid_argument("bone curve target scale controls");
        for(auto value:key->interpolation)if(value>127)throw std::invalid_argument("bone curve target controls");
        result.push_back({slot,*key,scale,curve});
        if(!key->next){ended=true;break;}previous=slot;previousFrame=key->frame;slot=key->next;
    }
    if(!ended)throw std::invalid_argument("bone curve target cycle");
    return result;
}
std::uint64_t SnapshotHash(const std::vector<NativeKey>& native) noexcept {
    std::uint64_t hash=14695981039346656037ull;
    const auto bytes=[&](const void* p,std::size_t n){const auto* b=static_cast<const unsigned char*>(p);
        for(std::size_t i=0;i<n;++i){hash^=b[i];hash*=1099511628211ull;}};
    for(const auto& item:native){auto key=item.key;key.allocated=0;key.reserved[0]=key.reserved[1]=0;
        bytes(&key,sizeof(key));bytes(item.scale.v.data(),sizeof(float)*9);bytes(item.scaleCurve.data(),item.scaleCurve.size());}
    return hash;
}
}
namespace {
// Saturating retained-byte arithmetic shared by the capture budget and the
// charge reported by RetainedBytes.
void AddRetainedBytes(std::uint64_t& total,std::uint64_t count,std::uint64_t stride) noexcept {
    if(stride&&count>(UINT64_MAX-total)/stride)total=UINT64_MAX;
    else total+=count*stride;
}
struct SamplingEntry { Tracks tracks; bool quaternionInterpolation; };
using SamplingTracks=std::map<int,SamplingEntry>;
// The extra node covers the MSVC tree sentinel and its links/alignment.
constexpr std::uint64_t samplingNodeBytes=sizeof(SamplingTracks::value_type)+4*sizeof(void*);
}
struct AuthoringState::Impl {
    const unsigned char* model=nullptr;
    const void* bones=nullptr;
    std::uint32_t boneCount=0;
    const void* storedIdentity=nullptr;
    Curves curves;
    bool SameOwner(const unsigned char* value) const noexcept {
        return value&&value==model&&mdl::Mdl(value)->boneTable==bones&&mdl::Mdl(value)->boneCount==boneCount;
    }
    bool MatchesLive() const noexcept {
        if(!SameOwner(model))return false;
        const auto found=states.find(model);
        if(found==states.end())return curves.empty();
        // An empty storage entry can have been created solely for legacy
        // undo. Its identity does not constitute authored free-curve data.
        if(curves.empty())return found->second.curves.empty();
        return storedIdentity==found->second.identity&&SameCurves(curves,found->second.curves);
    }
};
AuthoringState::AuthoringState()=default;
AuthoringState::~AuthoringState()=default;
AuthoringState::AuthoringState(AuthoringState&&) noexcept=default;
AuthoringState& AuthoringState::operator=(AuthoringState&&) noexcept=default;
std::unique_ptr<AuthoringState> AuthoringState::Capture(const unsigned char* model) {
    if(!model)throw std::invalid_argument("bone curve authoring model");
    auto result=std::unique_ptr<AuthoringState>(new AuthoringState);
    result->impl_=std::make_unique<Impl>();auto& value=*result->impl_;
    value.model=model;value.bones=mdl::Mdl(model)->boneTable;value.boneCount=mdl::Mdl(model)->boneCount;
    if(value.boneCount&&!value.bones)throw std::invalid_argument("bone curve authoring bones");
    const auto found=states.find(model);
    if(found!=states.end()) {
        value.curves=found->second.curves;
        if(!value.curves.empty())value.storedIdentity=found->second.identity;
    }
    return result;
}
std::unique_ptr<AuthoringState> AuthoringState::Clone() const {
    if(!impl_)throw std::invalid_argument("bone curve authoring state");
    auto result=std::unique_ptr<AuthoringState>(new AuthoringState);
    result->impl_=std::make_unique<Impl>(*impl_);return result;
}
bool AuthoringState::Equals(const AuthoringState& other) const noexcept {
    if(!impl_||!other.impl_)return !impl_&&!other.impl_;
    return impl_->model==other.impl_->model&&impl_->bones==other.impl_->bones&&impl_->boneCount==other.impl_->boneCount&&
        (impl_->curves.empty()||impl_->storedIdentity==other.impl_->storedIdentity)&&SameCurves(impl_->curves,other.impl_->curves);
}
bool AuthoringState::Invalidate(int bone) noexcept {
    if(!impl_||bone<0||std::uint32_t(bone)>=impl_->boneCount)return false;
    return impl_->curves.erase(bone)!=0;
}
bool AuthoringState::SetQuaternionInterpolation(int bone, bool enabled) noexcept {
    if (!impl_ || !impl_->SameOwner(impl_->model) || impl_->storedIdentity != impl_->bones) return false;
    auto found = impl_->curves.find(bone);
    if (found == impl_->curves.end() || found->second.quaternionInterpolation == enabled) return false;
    found->second.quaternionInterpolation = enabled;
    return true;
}
bool AuthoringState::Read(int bone,Tracks& out) const {
    if(!impl_||!impl_->SameOwner(impl_->model)||impl_->storedIdentity!=impl_->bones)return false;
    const auto found=impl_->curves.find(bone);if(found==impl_->curves.end())return false;
    out=found->second.tracks;return true;
}
bool ValidateFreeTracks(const Tracks& tracks,std::string& error){
    for(const auto& track:tracks){
        if(!ac::Validate(track,error))return false;
        if(track.discrete||track.keys.empty()||track.keys.front().frame||track.keys.back().frame>frame_limits::maximum){error="Invalid free bone curve frames.";return false;}
        for(const auto& key:track.keys)if(!ValidComponent(key.value)||!ValidComponent(key.inSlope)||!ValidComponent(key.outSlope)){error="Free bone curve limit exceeded.";return false;}
    }
    for(unsigned c=6;c<9;++c){const auto& keys=tracks[c].keys;
        for(std::size_t i=0;i<keys.size();++i){if(!ValidScale(keys[i].value)){error="Invalid free bone curve scale.";return false;}
            if(i&&keys[i].interpolation==ac::Interpolation::Bezier){const auto& a=keys[i-1];const auto& b=keys[i];const double span=double(b.frame)-a.frame;
                if(!ValidHandle(c,a.value,a.outSlope,a.outWeight,span,true)||
                   !ValidHandle(c,b.value,b.inSlope,b.inWeight,span,false)){error="Invalid free bone curve scale hull.";return false;}}}
    }
    return true;
}
bool AuthoringState::Replace(int bone,const Tracks& tracks,const NativeKeyView& view) {
    if(!impl_||!impl_->SameOwner(impl_->model)||bone<0||unsigned(bone)>=impl_->boneCount||
        (!impl_->curves.empty()&&impl_->storedIdentity!=impl_->bones))throw std::invalid_argument("bone curve replacement owner");
    std::string error;
    if(!ValidateFreeTracks(tracks,error))throw std::invalid_argument(error);
    Entry next;next.tracks=tracks;next.baseline=SnapshotTarget(view,bone,impl_->boneCount);next.nativeHash=SnapshotHash(next.baseline);
    const auto found=impl_->curves.find(bone);
    if(found!=impl_->curves.end()) {
        next.quaternionInterpolation=found->second.quaternionInterpolation;
        if(SameEntry(found->second,next))return false;
    }
    if(found==impl_->curves.end())impl_->curves.emplace(bone,std::move(next));else SwapEntry(found->second,next);
    impl_->storedIdentity=impl_->bones;return true;
}
bool AuthoringState::ReconcileTarget(int bone,const NativeKeyView& view,const std::vector<int>& registrations,
    const std::vector<std::pair<int,int>>* frameMap,const std::pair<int,int>* replacedRange) {
    if(!impl_||!impl_->SameOwner(impl_->model)||bone<0||unsigned(bone)>=impl_->boneCount)
        throw std::invalid_argument("bone curve target owner");
    for(int frame:registrations)if(frame<0||frame>frame_limits::maximum)throw std::invalid_argument("bone curve registration frame");
    auto found=impl_->curves.find(bone);if(found==impl_->curves.end())return false;
    if(impl_->storedIdentity!=impl_->bones)throw std::invalid_argument("bone curve target author");
    auto native=SnapshotTarget(view,bone,impl_->boneCount);
    for(int frame:registrations){const auto at=std::lower_bound(native.begin(),native.end(),frame,
        [](const NativeKey& key,int f){return key.key.frame<unsigned(f);});
        if(at==native.end()||at->key.frame!=unsigned(frame))throw std::invalid_argument("missing registered bone frame");}
    const auto hash=SnapshotHash(native);Entry next=found->second;
    next.registrations.insert(registrations.begin(),registrations.end());
    if(!ReconcileSnapshot(next,hash,std::move(native),frameMap))throw std::invalid_argument("bone curve target reconciliation");
    if(replacedRange) {
        const auto [first,last]=*replacedRange;
        for(std::size_t i=0;i<next.tracks.size();++i) {
            const auto& old=found->second.tracks[i].keys;
            auto& track=next.tracks[i];
            const auto& fresh=track.keys;
            const auto firstAt=[&](const auto& keys) {return std::lower_bound(keys.begin(),keys.end(),first,
                [](const ac::Key& key,int frame){return key.frame<frame;});};
            const auto afterLast=[&](const auto& keys) {return std::upper_bound(keys.begin(),keys.end(),last,
                [](int frame,const ac::Key& key){return frame<key.frame;});};
            std::vector<ac::Key> merged(old.begin(),firstAt(old));
            merged.insert(merged.end(),firstAt(fresh),afterLast(fresh));
            merged.insert(merged.end(),afterLast(old),old.end());
            track.keys.swap(merged);
            std::string error;
            if(!ac::Validate(track,error))throw std::invalid_argument("bone curve range boundary: "+error);
        }
    }
    const bool changed=!SameEntry(next,found->second);SwapEntry(found->second,next);return changed;
}
bool AuthoringState::RetimeTarget(int bone,const NativeKeyView& source,const NativeKeyView& target,
    const std::vector<std::pair<int,int>>& frameMap) {
    if(!impl_||!impl_->SameOwner(impl_->model)||bone<0||unsigned(bone)>=impl_->boneCount)
        throw std::invalid_argument("bone curve retime owner");
    auto found=impl_->curves.find(bone);if(found==impl_->curves.end())return false;
    if(impl_->storedIdentity!=impl_->bones)throw std::invalid_argument("bone curve retime author");
    auto before=SnapshotTarget(source,bone,impl_->boneCount),after=SnapshotTarget(target,bone,impl_->boneCount);
    if(before.size()!=after.size()||frameMap.size()!=before.size())throw std::invalid_argument("bone curve retime map size");
    std::map<int,int> frames;
    for(std::size_t i=0;i<before.size();++i) {
        const auto& pair=frameMap[i];auto old=before[i].key,fresh=after[i].key;
        if(pair.first!=int(old.frame)||pair.second!=int(fresh.frame)||before[i].slot!=after[i].slot||
            (!i&&(pair.first||pair.second))||!frames.emplace(pair).second)
            throw std::invalid_argument("bone curve retime map row");
        old.frame=fresh.frame=0;old.allocated=fresh.allocated=0;
        old.reserved[0]=old.reserved[1]=fresh.reserved[0]=fresh.reserved[1]=0;
        if(std::memcmp(&old,&fresh,sizeof(old))||before[i].scale!=after[i].scale||before[i].scaleCurve!=after[i].scaleCurve)
            throw std::invalid_argument("bone curve retime changed payload");
    }
    Entry next=found->second;const auto sourceHash=SnapshotHash(before);
    if(!ReconcileSnapshot(next,sourceHash,std::move(before)))throw std::invalid_argument("bone curve retime source");
    for(const auto& track:next.tracks)for(const auto& key:track.keys)frames.emplace(key.frame,key.frame);
    int previous=-1;
    for(const auto& pair:frames) {
        if(pair.second<=previous||pair.second>frame_limits::maximum)throw std::invalid_argument("bone curve retime hidden collision");
        previous=pair.second;
    }
    for(auto& track:next.tracks) {
        const auto original=track.keys;
        for(auto& key:track.keys)key.frame=frames.at(key.frame);
        for(std::size_t i=1;i<track.keys.size();++i) {
            const auto oldSpan=original[i].frame-original[i-1].frame;
            const auto newSpan=track.keys[i].frame-track.keys[i-1].frame;
            if(oldSpan==newSpan)continue;
            const auto ratio=double(oldSpan)/newSpan;
            track.keys[i-1].outSlope*=ratio;track.keys[i].inSlope*=ratio;
        }
    }
    std::string error;if(!ValidateFreeTracks(next.tracks,error))throw std::invalid_argument(error);
    next.nativeHash=SnapshotHash(after);next.baseline=std::move(after);next.registrations.clear();
    const bool changed=!SameEntry(next,found->second);SwapEntry(next,found->second);return changed;
}
bool ReadDetached(const unsigned char* model,int bone,Tracks& out,bool* quaternion) {
    if(!model||bone<0||unsigned(bone)>=mdl::Mdl(model)->boneCount)return false;
    const auto state=states.find(model);if(state==states.end()||state->second.identity!=mdl::Mdl(model)->boneTable)return false;
    const auto authored=state->second.curves.find(bone);if(authored==state->second.curves.end())return false;
    // A model-wide editor reads every bone. Copy just this author's entry:
    // capturing the complete map for each bone would make that read quadratic.
    Entry next=authored->second;
    struct View { const unsigned char* model;std::size_t capacity; } context{model,mdl::BoneKeyCapacity(mdl::Mdl(model)->boneKeys)};
    NativeKeyView view;view.context=&context;view.capacity=context.capacity;
    view.key=[](const void* p,std::uint32_t slot)noexcept->const mdl::BoneKey*{
        const auto& source=*static_cast<const View*>(p);const auto* keys=mdl::Mdl(source.model)->boneKeys;
        return slot<source.capacity?&keys[slot]:nullptr;};
    view.scale=[](const void* p,std::uint32_t slot,bone_scale::Matrix& matrix,bone_scale::Curve& curve)noexcept{
        const auto* model=static_cast<const View*>(p)->model;
        matrix=bone_scale::Key(model,int(slot));curve=bone_scale::KeyCurve(model,int(slot));return true;};
    auto native=SnapshotTarget(view,bone,mdl::Mdl(model)->boneCount);const auto hash=SnapshotHash(native);
    if(!ReconcileSnapshot(next,hash,std::move(native)))throw std::invalid_argument("detached bone curve reconciliation");
    if(quaternion)*quaternion=next.quaternionInterpolation;
    out=std::move(next.tracks);return true;
}
bool CaptureCopyAuthoring(const unsigned char* model,const std::vector<int>& selectedBones,
    std::vector<CopyAuthoring>& out,std::string& error) {
    out.clear();error.clear();
    if(!model){error="Invalid bone curve copy model.";return false;}
    const auto* record=mdl::Mdl(model);
    // Do not use Current: even a stale deferred owner must be refused, and a
    // stale completed owner must remain in the registry without being pruned.
    const auto state=states.find(model);
    if(state!=states.end()&&state->second.deferredEdits){error="Unfinished bone curve copy source edit.";return false;}
    for(int bone:selectedBones)if(bone<0||unsigned(bone)>=record->boneCount){
        error="Invalid bone curve copy index.";return false;
    }
    if(selectedBones.empty()||state==states.end()||state->second.identity!=record->boneTable||state->second.curves.empty())return true;
    if(record->boneCount&&!record->boneTable){error="Invalid bone curve copy bones.";return false;}
    std::vector<CopyAuthoring> candidate;
    std::set<int> seen;
    try {
        for(int bone:selectedBones){
            const auto authored=state->second.curves.find(bone);
            // No author means no native lookup and no synthesized lane keys.
            if(authored==state->second.curves.end()||!seen.insert(bone).second)continue;
            if(!ValidateFreeTracks(authored->second.tracks,error))return false;
            CopyAuthoring entry{bone,{}};
            if(!ReadDetached(model,bone,entry.tracks,&entry.quaternionInterpolation)){
                error="Unavailable bone curve copy author.";return false;
            }
            if(!ValidateFreeTracks(entry.tracks,error))return false;
            candidate.push_back(std::move(entry));
        }
    } catch(const std::invalid_argument& failure) {
        error=failure.what();return false;
    }
    out.swap(candidate);return true;
}
bool DecodeVmdTracks(const unsigned char* model,const std::uint8_t* data,std::size_t size,int offset,
    const std::vector<int>* targets,std::vector<VmdTrackImport>& out,std::string& error){
    if(!model||offset<0||size<12||VmdBlockSize(data,size)!=size){error="Invalid bone curve extension.";return false;}
    const auto& record=*mdl::Mdl(model);if(record.boneCount&&!record.boneTable){error="Missing bone curve names.";return false;}
    std::vector<ac::NamedTrack> decoded;if(!ac::Decode(data+12,size-12,decoded,error))return false;
    std::map<std::string,const ac::Track*> byName;std::map<std::pair<int,int>,const ac::Track*> byIndex;
    for(const auto& item:decoded){const auto lane=item.id.find('/',5);
        if(item.id.rfind("bone/",0)!=0||lane==std::string::npos)continue;
        if(targets){const auto channelEnd=item.id.find('/',lane+1);if(channelEnd==std::string::npos)continue;
            unsigned source=0;int channel=0;
            const auto owner=std::from_chars(item.id.data()+5,item.id.data()+lane,source);
            const auto parsed=std::from_chars(item.id.data()+lane+1,item.id.data()+channelEnd,channel);
            if(owner.ec!=std::errc{}||owner.ptr!=item.id.data()+lane||parsed.ec!=std::errc{}||parsed.ptr!=item.id.data()+channelEnd||
                source>=targets->size()||channel<0||channel>9)continue;
            const int target=(*targets)[source];if(target>=0)byIndex.emplace(std::make_pair(target,channel),&item.track);
        }else byName.emplace(item.id.substr(lane+1),&item.track);
    }
    std::vector<VmdTrackImport> prepared;
    for(unsigned bone=0;bone<record.boneCount;++bone){Tracks tracks;bool complete=true;
        const auto findLane = [&](int channel) -> const ac::Track* {
            if(targets){
                const auto found=byIndex.find({int(bone),channel});
                return found==byIndex.end()?nullptr:found->second;
            }
            const auto id=StableId(model,int(bone),channel);
            const auto found=byName.find(id.substr(id.find('/',5)+1));
            return found==byName.end()?nullptr:found->second;
        };
        for(int c=0;c<9;++c){const auto* source=findLane(c);
            if(!source){complete=false;break;}tracks[c]=*source;
            for(auto& key:tracks[c].keys){if(key.frame<0||key.frame>frame_limits::maximum-offset){error="Bone curve frame is out of range.";return false;}key.frame+=offset;}
            if(tracks[c].keys.empty()){error="Empty bone curve.";return false;}
            if(tracks[c].keys.front().frame>0){auto anchor=tracks[c].keys.front();anchor.frame=0;anchor.inSlope=anchor.outSlope=0;
                tracks[c].keys.front().interpolation=ac::Interpolation::Step;tracks[c].keys.insert(tracks[c].keys.begin(),anchor);}
        }
        if(complete){
            const auto* mode=findLane(9);
            const bool quaternion=mode&&mode->keys.size()==1&&mode->keys.front().value==1;
            prepared.push_back({int(bone),std::move(tracks),quaternion});
        }
    }
    out.swap(prepared);return true;
}
bool AuthoringState::Sample(int bone,double frame,std::uint64_t targetNativeHash,
    float position[3],float rotation[4],bone_scale::Matrix& scale) const noexcept {
    if(!impl_||bone<0||std::uint32_t(bone)>=impl_->boneCount||!std::isfinite(frame)||
        !position||!rotation||!targetNativeHash||impl_->storedIdentity!=impl_->bones)return false;
    const auto found=impl_->curves.find(bone);
    if(found==impl_->curves.end()||found->second.nativeHash!=targetNativeHash)return false;
    SampleAuthoredPose(found->second.tracks,found->second.quaternionInterpolation,frame,position,rotation,scale);return true;
}
std::uint64_t AuthoringState::RetainedBytes() const noexcept {
    std::uint64_t bytes=sizeof(*this);if(!impl_)return bytes;
    const auto add=[&](std::uint64_t count,std::uint64_t stride) {
        if(stride&&count>(UINT64_MAX-bytes)/stride)bytes=UINT64_MAX;
        else bytes+=count*stride;
    };
    add(1,sizeof(Impl));
    // The allowance covers tree links/alignment; the extra node accounts for
    // the separately allocated sentinel used by the supported MSVC runtime.
    constexpr std::uint64_t nodeBytes=sizeof(Curves::value_type)+4*sizeof(void*);
    add(1,nodeBytes);add(impl_->curves.size(),nodeBytes);
    for(const auto& entry:impl_->curves){
        for(const auto& track:entry.second.tracks)add(track.keys.capacity(),sizeof(ac::Key));
        add(entry.second.baseline.capacity(),sizeof(NativeKey));
        add(1,registrationNodeBytes);add(entry.second.registrations.size(),registrationNodeBytes);
    }
    return bytes;
}
struct SamplingState::Impl {
    SamplingTracks tracks;
};
SamplingState::SamplingState()=default;
SamplingState::~SamplingState()=default;
SamplingState::SamplingState(SamplingState&&) noexcept=default;
SamplingState& SamplingState::operator=(SamplingState&&) noexcept=default;
std::unique_ptr<SamplingState> SamplingState::Capture(const unsigned char* model,
    std::uint64_t maxRetainedBytes) {
    if(!model)throw std::invalid_argument("bone curve sampling model");
    const auto* record=mdl::Mdl(model);
    if(record->boneCount&&!record->boneTable)throw std::invalid_argument("bone curve sampling bones");
    // Read the side table directly: Current would erase a stale owner, and no
    // capture path may synchronize, prune or otherwise rewrite live authoring.
    const State* source=nullptr;
    const auto found=states.find(model);
    if(found!=states.end()){
        // A range retime is a partial native operation even after its identity
        // goes stale, so refuse it before the identity comparison like CopyState.
        if(found->second.deferredEdits)throw std::invalid_argument("bone curve sampling deferred source");
        if(found->second.identity==record->boneTable)source=&found->second;
    }
    // The empty snapshot already charges its private object, one map sentinel
    // allowance and the node allowance for each captured entry.
    std::uint64_t lower=sizeof(SamplingState);
    AddRetainedBytes(lower,1,sizeof(Impl));
    AddRetainedBytes(lower,1,samplingNodeBytes);
    if(lower>maxRetainedBytes)throw std::length_error("bone curve sampling budget");
    if(source){
        // Key counts are lower bounds for the final vector capacities. Refuse a
        // clearly over-budget source before copying any track storage.
        for(const auto& pair:source->curves){
            AddRetainedBytes(lower,1,samplingNodeBytes);
            for(const auto& track:pair.second.tracks)AddRetainedBytes(lower,track.keys.size(),sizeof(ac::Key));
            if(lower>maxRetainedBytes)throw std::length_error("bone curve sampling budget");
        }
    }
    auto result=std::unique_ptr<SamplingState>(new SamplingState);
    result->impl_=std::make_unique<Impl>();
    if(source)for(const auto& pair:source->curves){
        const int bone=pair.first;
        if(bone<0||unsigned(bone)>=record->boneCount)throw std::invalid_argument("bone curve sampling bone");
        Entry entry=pair.second;
        const auto sourceHash=Hash(model,bone);
        if(!sourceHash)throw std::invalid_argument("bone curve sampling source chain");
        if(sourceHash!=entry.nativeHash||!entry.registrations.empty()){
            std::vector<NativeKey> fresh;
            if(!Snapshot(model,bone,fresh))throw std::invalid_argument("bone curve sampling source snapshot");
            if(!ReconcileSnapshot(entry,sourceHash,std::move(fresh)))
                throw std::invalid_argument("bone curve sampling source reconciliation");
        }
        // A frozen sample keeps the reconciled tracks only. The source-native
        // baseline, registrations and hash stay in the live side table.
        result->impl_->tracks.emplace(bone,SamplingEntry{std::move(entry.tracks),entry.quaternionInterpolation});
    }
    if(result->RetainedBytes()>maxRetainedBytes)throw std::length_error("bone curve sampling budget");
    return result;
}
const Tracks* SamplingState::FindCurves(int bone,bool& quaternion) const noexcept {
    quaternion=false;
    if(!impl_||bone<0)return nullptr;
    const auto& tracks=impl_->tracks;
    const auto found=tracks.find(bone);
    if(found==tracks.end())return nullptr;
    quaternion=found->second.quaternionInterpolation;
    return &found->second.tracks;
}
bool SamplingState::Sample(int bone,double frame,float position[3],float rotation[4],
    bone_scale::Matrix& scale) const noexcept {
    if(!position||!rotation||!std::isfinite(frame)||
        frame<0||frame>double(frame_limits::maximum))return false;
    bool quaternion;
    const auto* tracks=FindCurves(bone,quaternion);
    if(!tracks)return false;
    // Evaluate into locals so a nonfinite result cannot partially publish.
    float sampledPosition[3];
    float sampledRotation[4];
    bone_scale::Matrix sampledScale=scale;
    SampleAuthoredPose(*tracks,quaternion,frame,sampledPosition,sampledRotation,sampledScale);
    for(int channel=0;channel<3;++channel)if(!std::isfinite(sampledPosition[channel]))return false;
    for(int channel=0;channel<4;++channel)if(!std::isfinite(sampledRotation[channel]))return false;
    for(int component=0;component<9;++component)if(!std::isfinite(sampledScale.v[component]))return false;
    for(int channel=0;channel<3;++channel)position[channel]=sampledPosition[channel];
    for(int channel=0;channel<4;++channel)rotation[channel]=sampledRotation[channel];
    scale=sampledScale;
    return true;
}
bool SamplingState::Contains(int bone) const noexcept {
    return impl_&&impl_->tracks.find(bone)!=impl_->tracks.end();
}
std::uint64_t SamplingState::RetainedBytes() const noexcept {
    std::uint64_t bytes=sizeof(*this);
    if(!impl_)return bytes;
    AddRetainedBytes(bytes,1,sizeof(Impl));
    AddRetainedBytes(bytes,1,samplingNodeBytes);
    AddRetainedBytes(bytes,impl_->tracks.size(),samplingNodeBytes);
    for(const auto& pair:impl_->tracks)
        for(const auto& track:pair.second.tracks)
            AddRetainedBytes(bytes,track.keys.capacity(),sizeof(ac::Key));
    return bytes;
}
struct AuthoringRestore::Impl {
    unsigned char* model=nullptr;
    std::unique_ptr<AuthoringState> before,after;
    decltype(states)::node_type storage;
    bool published=false;
};
std::uint64_t DeletionPreparationBytes(const unsigned char* model,const AuthoringState* target) noexcept {
    if(!model||(target&&!target->impl_))return UINT64_MAX;
    const auto found=states.find(model);
    const auto* source=found==states.end()?nullptr:&found->second.curves;
    const auto* destination=target?&target->impl_->curves:source;
    std::uint64_t bytes=0;
    constexpr auto curveNode=sizeof(Curves::value_type)+4*sizeof(void*);
    const auto capture=[&](const Curves* curves) {
        AddRetainedBytes(bytes,1,sizeof(AuthoringState));
        AddRetainedBytes(bytes,1,sizeof(AuthoringState::Impl));
        AddRetainedBytes(bytes,1,curveNode); // Empty MSVC tree sentinel too.
        if(!curves)return;
        AddRetainedBytes(bytes,curves->size(),curveNode);
        for(const auto& entry:*curves) {
            for(const auto& track:entry.second.tracks)
                AddRetainedBytes(bytes,track.keys.capacity(),sizeof(ac::Key));
            AddRetainedBytes(bytes,entry.second.baseline.capacity(),sizeof(NativeKey));
            AddRetainedBytes(bytes,1,registrationNodeBytes);
            AddRetainedBytes(bytes,entry.second.registrations.size(),registrationNodeBytes);
        }
    };
    capture(source); // Validation snapshot; conservatively keep its charge.
    AddRetainedBytes(bytes,1,sizeof(AuthoringRestore));
    AddRetainedBytes(bytes,1,sizeof(AuthoringRestore::Impl));
    capture(source); // Restore's independently owned before state.
    capture(destination); // Restore's target clone.
    if(destination&&!destination->empty()) {
        constexpr auto registryNode=sizeof(decltype(states)::value_type)+4*sizeof(void*);
        AddRetainedBytes(bytes,1,registryNode); // privateStorage's sentinel.
        AddRetainedBytes(bytes,1,registryNode); // Extracted node, with State.
        // Preparing that node constructs only empty maps, never copies rings.
        constexpr auto emptyMaps=1+std::tuple_size<decltype(State::undo)>::value+
            std::tuple_size<decltype(State::redo)>::value;
        AddRetainedBytes(bytes,emptyMaps,curveNode);
    }
    return bytes;
}
AuthoringRestore::AuthoringRestore()=default;
AuthoringRestore::~AuthoringRestore()=default;
AuthoringRestore::AuthoringRestore(AuthoringRestore&&) noexcept=default;
AuthoringRestore& AuthoringRestore::operator=(AuthoringRestore&&) noexcept=default;
std::unique_ptr<AuthoringRestore> AuthoringRestore::Prepare(unsigned char* model,const AuthoringState& target) {
    if(!target.impl_||!target.impl_->SameOwner(model))throw std::invalid_argument("bone curve authoring owner");
    auto result=std::unique_ptr<AuthoringRestore>(new AuthoringRestore);
    result->impl_=std::make_unique<Impl>();auto& value=*result->impl_;value.model=model;
    value.before=AuthoringState::Capture(model);value.after=target.Clone();
    if(!value.after->impl_->curves.empty()) {
        // std::map node transfer does not allocate or rehash. Stage a node even
        // if live storage exists: an independently updated empty legacy ring
        // may create/remove storage without changing logical authoring state.
        decltype(states) privateStorage;
        const auto inserted=privateStorage.try_emplace(model);
        value.storage=privateStorage.extract(inserted.first);
    }
    return result;
}
bool AuthoringRestore::IsCurrent() const noexcept {
    return impl_&&!impl_->published&&impl_->before->impl_->MatchesLive();
}
bool AuthoringRestore::Publish() noexcept {
    if(!IsCurrent())return false;
    auto& value=*impl_;auto& target=*value.after->impl_;
    const auto found=states.find(value.model);
    if(found!=states.end()) {
        found->second.curves.swap(target.curves);
        // Empty authoring has no stored identity of its own. Retain the live
        // identity so existing legacy undo snapshots remain reachable.
        if(!found->second.curves.empty())found->second.identity=target.storedIdentity;
    } else if(!target.curves.empty()) {
        auto& prepared=value.storage.mapped();prepared.identity=target.storedIdentity;
        prepared.curves.swap(target.curves);
        states.insert(std::move(value.storage));
    }
    value.published=true;return true;
}

void MeasureResources(const unsigned char* model,plugins::resource_budget::Collector& out) {
    const auto it=states.find(model);if(it==states.end())return;
    const auto& state=it->second;out.Array(&state,1);
    const auto curves=[&](const Curves& values){out.Nodes(values);for(const auto& entry:values){
        for(const auto& track:entry.second.tracks)out.Vector(track.keys);
        out.Vector(entry.second.baseline);
        for(const auto& frame:entry.second.registrations)out.Add(&frame,1,registrationNodeBytes);
        out.Add(&entry.second.registrations,1,registrationNodeBytes);
    }};
    curves(state.curves);for(const auto& value:state.undo)curves(value);for(const auto& value:state.redo)curves(value);
}
#endif
void CopyState(const unsigned char* source,unsigned char* destination){
    if(!destination||source==destination)return;
    auto destinationState=states.find(destination);
    // An active destination range retime still owns its deferred counter.
    // Publishing now would replace it with zero, so its completion or
    // destructor would later decrement an already-zero count.
    if(destinationState!=states.end()&&destinationState->second.deferredEdits)
        throw std::invalid_argument("bone curve copy deferred destination");
    const auto* target=mdl::Mdl(destination);const void* targetBones=target->boneTable;const auto targetCount=target->boneCount;
    if(targetCount&&!targetBones)throw std::invalid_argument("bone curve copy destination");
    // Read the source side table directly. Current would erase a stale owner,
    // and Synchronize/Reconcile would rewrite live authoring.
    const State* sourceState=nullptr;
    if(source){
        const auto found=states.find(source);
        if(found!=states.end()){
            // A range retime owns a native pool that may be only partly
            // registered. Refuse the half-finished edit before preparing.
            if(found->second.deferredEdits)throw std::invalid_argument("bone curve copy deferred source");
            if(mdl::Mdl(source)->boneTable==found->second.identity)sourceState=&found->second;
        }
    }
    State candidate;
    candidate.identity=targetBones;
    if(sourceState){
        candidate.curves=sourceState->curves;
        for(auto& pair:candidate.curves){
            const int bone=pair.first;Entry& entry=pair.second;
            if(bone<0||unsigned(bone)>=targetCount)throw std::invalid_argument("bone curve copy destination bone");
            const auto sourceHash=Hash(source,bone);
            if(!sourceHash)throw std::invalid_argument("bone curve copy source chain");
            if(sourceHash!=entry.nativeHash||!entry.registrations.empty()){
                std::vector<NativeKey> fresh;
                if(!Snapshot(source,bone,fresh))throw std::invalid_argument("bone curve copy source snapshot");
                if(!ReconcileSnapshot(entry,sourceHash,std::move(fresh)))throw std::invalid_argument("bone curve copy source reconciliation");
            }
            // The caller restores the native scale table first. Only the
            // destination keys, scale and curve form this entry's baseline.
            const auto targetHash=Hash(destination,bone);
            if(!targetHash)throw std::invalid_argument("bone curve copy destination chain");
            entry.nativeHash=targetHash;entry.baseline.clear();
            if(!Snapshot(destination,bone,entry.baseline))throw std::invalid_argument("bone curve copy destination snapshot");
            entry.registrations.clear();
        }
    }
    const auto swapState=[](State& a,State& b) noexcept {
        std::swap(a.identity,b.identity);
        a.curves.swap(b.curves);
        std::swap(a.deferredEdits,b.deferredEdits);
        for(unsigned i=0;i<30;++i){a.undo[i].swap(b.undo[i]);a.redo[i].swap(b.redo[i]);}
        a.undoValid.swap(b.undoValid);a.redoValid.swap(b.redoValid);
    };
    if(destinationState!=states.end()){swapState(destinationState->second,candidate);return;}
    states.emplace(static_cast<const unsigned char*>(destination),std::move(candidate));
}
void ExchangeState(unsigned char* first,unsigned char* second){
    std::swap(states[first],states[second]);
    states[first].identity=mdl::Mdl(first)->boneTable;states[second].identity=mdl::Mdl(second)->boneTable;
}
void CapturePmm(const MMDApp& app,pmm_extension::Document& document){
    for(int slot=0;slot<255;++slot){
        auto* model=app.ModelSlot(slot);auto* s=Current(model);std::vector<ac::NamedTrack> tracks;
        if(s){std::vector<int> bones;for(const auto& pair:s->curves)bones.push_back(pair.first);
            for(int bone:bones)if(auto* entry=Current(model,bone)) {
                for(int c=0;c<9;++c)tracks.push_back({StableId(model,bone,c),entry->tracks[c]});
                if(entry->quaternionInterpolation){ac::Track flag;ac::Key key;key.value=1;flag.keys.push_back(key);tracks.push_back({StableId(model,bone,9),flag});}
            }}
        if(tracks.empty()){pmm_extension::Erase(document,PmmKey(slot));continue;}
        std::vector<std::uint8_t> bytes;std::string error;
        if(!ac::Encode(tracks,bytes,error))throw std::runtime_error(error);
        pmm_extension::Set(document,PmmKey(slot),std::move(bytes));
    }
}
void LoadPmm(const MMDApp& app,const pmm_extension::Document& document){
    for(int slot=0;slot<255;++slot){
        auto* model=app.ModelSlot(slot);const auto* payload=pmm_extension::Find(document,PmmKey(slot));
        if(!model||!payload)continue;
        std::vector<ac::NamedTrack> tracks;std::string error;
        if(!ac::Decode(payload->value.data(),payload->value.size(),tracks,error))continue;
        std::map<std::string,const ac::Track*> byId;for(const auto& track:tracks)byId.emplace(track.id,&track.track);
        State state;state.identity=mdl::Mdl(model)->boneTable;
        for(unsigned bone=0;bone<mdl::Mdl(model)->boneCount;++bone){
            Entry entry;bool complete=true;
            for(int c=0;c<9;++c){auto it=byId.find(StableId(model,bone,c));if(it==byId.end()||it->second->keys.empty()||it->second->keys.front().frame!=0){complete=false;break;}entry.tracks[c]=*it->second;}
            auto mode=byId.find(StableId(model,bone,9));
            entry.quaternionInterpolation=mode!=byId.end() && mode->second->keys.size()==1 && mode->second->keys.front().value==1;
            if(complete){entry.nativeHash=Hash(model,bone);if(entry.nativeHash&&Snapshot(model,bone,entry.baseline))state.curves[int(bone)]=std::move(entry);}
        }
        states[model]=std::move(state);
    }
}
bool DrawPreview(MMDApp& app){
    const int channel=int(SendMessageW(GetDlgItem(app.MainWindow(),panel::kInterpCurveCombo),CB_GETCURSEL,0,0));
    return DrawPreview(app,channel);
}
bool DrawPreview(MMDApp& app,int channel){
    auto* model=app.SelectedModel();if(!model)return false;
    const int bone=mdl::Mdl(model)->selectedBone;auto* entry=Current(model,bone);if(!entry)return false;
    int first = 0;
    int count = static_cast<int>(entry->tracks.size());
    if (channel < 3) {
        first = std::max(0, channel);
        count = 1;
    } else if (channel != bone_scale::kInterpBoneAll) {
        first = channel == bone_scale::kInterpScaleChannel ? 6 : 3;
        count = 3;
    }
    HDC dc=app.CurveDC();auto pen=CreatePen(PS_SOLID,1,RGB(app.UiTextRed(),app.UiTextGreen(),app.UiTextBlue()));
    auto old=SelectObject(dc,pen);
    for(int c=first;c<first+count;++c){const auto& track=entry->tracks[c];if(track.keys.size()<2)continue;
        auto at=std::lower_bound(track.keys.begin()+1,track.keys.end(),app.CurrentFrame(),[](const ac::Key& k,int f){return k.frame<f;});
        if(at==track.keys.end())at=track.keys.end()-1;
        const double start=(at-1)->frame,end=at->frame;std::array<double,128> values{};
        double low=1e300,high=-1e300;
        for(int x=0;x<128;++x){values[x]=entry->quaternionInterpolation && c>=3 && c<6 ? SampleQuaternionAngle(entry->tracks,start+(end-start)*x/127,c-3) : ac::Evaluate(track,start+(end-start)*x/127).value;low=std::min(low,values[x]);high=std::max(high,values[x]);}
        for(int x=0;x<128;++x){const int y=high-low>1e-12?127-int(127*(values[x]-low)/(high-low)):64;if(x)LineTo(dc,x,y);else MoveToEx(dc,x,y,nullptr);}
    }
    SelectObject(dc,old);DeleteObject(pen);return true;
}
std::size_t VmdBlockSize(const std::uint8_t* data,std::size_t size){
    if(!data||size<12||std::memcmp(data,"MMSBCRV1",8))return 0;
    std::uint32_t bytes=0;for(int i=0;i<4;++i)bytes|=std::uint32_t(data[8+i])<<(8*i);
    return bytes<=16u*1024*1024&&bytes<=size-12?std::size_t(bytes)+12:0;
}
bool CaptureVmd(const unsigned char* model,int offset,std::vector<std::uint8_t>& block,std::string& error){
    block.clear();auto* state=Current(model);if(!state)return true;
    std::vector<ac::NamedTrack> tracks;std::vector<int> bones;
    for(const auto& pair:state->curves)bones.push_back(pair.first);
    for(int bone:bones){auto* entry=Current(model,bone);if(!entry)continue;
        std::vector<unsigned> slots;if(!Chain(model,bone,slots))return false;
        std::size_t selected=0;for(auto slot:slots)selected+=mdl::Mdl(model)->boneKeys[slot].allocated!=0;
        if(!selected)continue;
        if(selected!=slots.size()){error="Select all keyframes of a free-curve bone before exporting VMD.";return false;}
        for(int c=0;c<9;++c){auto track=entry->tracks[c];
            for(auto& key:track.keys){if(key.frame<offset){error="Free bone curves cannot start before the VMD export range.";return false;}key.frame-=offset;}
            tracks.push_back({StableId(model,bone,c),std::move(track)});
        }
        if(entry->quaternionInterpolation){ac::Track flag;ac::Key key;key.value=1;flag.keys.push_back(key);tracks.push_back({StableId(model,bone,9),flag});}
    }
    if(tracks.empty())return true;
    std::vector<std::uint8_t> payload;if(!ac::Encode(tracks,payload,error))return false;
    if(payload.size()>16u*1024*1024){error="Bone curve extension is too large.";return false;}
    block.assign({'M','M','S','B','C','R','V','1'});
    for(int i=0;i<4;++i)block.push_back(std::uint8_t(payload.size()>>(8*i)));
    block.insert(block.end(),payload.begin(),payload.end());return true;
}
bool ApplyVmd(unsigned char* model,const std::uint8_t* data,std::size_t size,int offset,std::string& error){
    if(!model||offset<0||VmdBlockSize(data,size)!=size){error="Invalid bone curve extension.";return false;}
    std::vector<ac::NamedTrack> decoded;if(!ac::Decode(data+12,size-12,decoded,error))return false;
    std::map<std::string,const ac::Track*> byName;
    std::map<std::pair<int,int>,const ac::Track*> byIndex;
    const auto* unicodeTargets=extended_names::importedBoneTargets;
    for(const auto& item:decoded){
        const auto lane=item.id.find('/',5);
        if(item.id.rfind("bone/",0)!=0||lane==std::string::npos)continue;
        if(unicodeTargets){
            const auto channelEnd=item.id.find('/',lane+1);
            if(channelEnd==std::string::npos)continue;
            unsigned source=0;int channel=0;
            const auto owner=std::from_chars(item.id.data()+5,item.id.data()+lane,source);
            const auto parsed=std::from_chars(item.id.data()+lane+1,item.id.data()+channelEnd,channel);
            if(owner.ec!=std::errc{}||owner.ptr!=item.id.data()+lane||parsed.ec!=std::errc{}||parsed.ptr!=item.id.data()+channelEnd||source>=unicodeTargets->size()||channel<0||channel>=10)continue;
            const int target=(*unicodeTargets)[source];
            if(target>=0)byIndex.emplace(std::make_pair(target,channel),&item.track);
        }else byName.emplace(item.id.substr(lane+1),&item.track);
    }
    std::vector<std::pair<int,Tracks>> staged;
    std::map<int,bool> modes;
    for(unsigned bone=0;bone<mdl::Mdl(model)->boneCount;++bone){
        Tracks tracks;bool complete=true;
        for(int c=0;c<9;++c){auto id=StableId(model,bone,c);id.erase(0,id.find('/',5)+1);
            const ac::Track* source=nullptr;
            if(unicodeTargets){auto it=byIndex.find({int(bone),c});if(it!=byIndex.end())source=it->second;}
            else{auto it=byName.find(id);if(it!=byName.end())source=it->second;}
            if(!source){complete=false;break;}tracks[c]=*source;
            for(auto& key:tracks[c].keys){if(key.frame<0||key.frame>mikumikustudio::frame_limits::maximum-offset){error="Bone curve frame is out of range.";return false;}key.frame+=offset;}
            if(tracks[c].keys.empty()){error="Empty bone curve.";return false;}
            if(tracks[c].keys.front().frame>0){auto anchor=tracks[c].keys.front();anchor.frame=0;anchor.inSlope=anchor.outSlope=0;tracks[c].keys.front().interpolation=ac::Interpolation::Step;tracks[c].keys.insert(tracks[c].keys.begin(),anchor);}
        }
        if(!complete)continue;
        std::set<int> frames;for(const auto& track:tracks)for(const auto& key:track.keys)frames.insert(key.frame);
        std::vector<unsigned> slots;if(!Chain(model,bone,slots))return false;
        // A full free-track import must not delete unrelated native motion.
        for(auto slot:slots)if(!frames.count(int(mdl::BoneKeys(model)[slot].frame))){error="The free-curve VMD overlaps existing bone motion. Import it into an empty bone track.";return false;}
        auto modeId=StableId(model,bone,9);modeId.erase(0,modeId.find('/',5)+1);
        const ac::Track* mode=nullptr;
        if(unicodeTargets){auto it=byIndex.find({int(bone),9});if(it!=byIndex.end())mode=it->second;}
        else {auto it=byName.find(modeId);if(it!=byName.end())mode=it->second;}
        modes[int(bone)]=mode && mode->keys.size()==1 && mode->keys.front().value==1;
        staged.emplace_back(int(bone),std::move(tracks));
    }
    for(const auto& pair:staged){
        if(!Write(model,pair.first,pair.second,error))return false;
        SetQuaternionInterpolation(model,pair.first,modes[pair.first]);
    }
    return true;
}
}
