#define NOMINMAX
#include "mikumikustudio/model_motion_bake.hpp"
#include "bake_fbx.hpp"
#include "mikumikustudio/kinematic_bake.hpp"
#include "mikumikustudio/display_motion_snapshot.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/legacy_bake_vmd.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "../plugins/history_runtime.hpp"
#include "../plugins/native_history_commands.hpp"
#include "../plugins/native_model_keys.hpp"
#include "../plugins/native_model_paste.hpp"
#include "../plugins/native_pose_scope.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace mikumikustudio::model_motion_bake {
namespace {
using Row=motion_reduction::LegacySample;
namespace ac=animation_curve;
struct Stopped {};
struct Failure { std::wstring text; };
const wchar_t* Text(MMDApp& app,const wchar_t* zh,const wchar_t* en,const wchar_t* ja){
    return app.EnglishUI()==kUiChinese?zh:app.EnglishUI()==kUiEnglish?en:ja;
}
struct Source {
    MMDApp& app;
    const Request& request;
    const Progress& progress;
    unsigned char* raw;
    const mdl::ModelRecord& model;
    std::unique_ptr<BoneMotionSnapshot> motion;
    std::unique_ptr<DisplayMotionSnapshot> display;
    void Tick(int frame) const {
        if(progress&&!progress(frame,request.last))throw Stopped{};
        if(app.SelectedModel()!=raw)throw std::runtime_error("model changed");
    }
    Row Sample(int bone,int frame) const {
        BoneMotionSample value;
        const auto status=display?motion->PrepareKinematicChannels(bone,frame,*display,value):
            motion->SampleChannels(bone,frame,value);
        if(status!=BoneMotionStatus::Ok)
            throw std::runtime_error("invalid source pose");
        return FromPose(value,frame);
    }
    static Row FromPose(const BoneMotionSample& pose,int frame){
        Row row;row.key.frame=frame;row.key.allocated=1;
        std::copy(pose.position.begin(),pose.position.end(),row.key.position);
        std::copy(pose.rotation.begin(),pose.rotation.end(),row.key.rotation);
        for(int i=0;i<16;++i)row.key.interpolation[i]=i<8?20:107;
        row.key.physicsDisabled=pose.physicsDisabled;row.scale=pose.scale;
        return row;
    }
    std::vector<Row> Original(int bone) const {
        std::vector<Row> rows;
        const auto capacity=mdl::BoneKeyCapacity(model);
        for(unsigned index=bone;;){
            if(index>=capacity||rows.size()>=capacity)throw std::runtime_error("invalid bone chain");
            const auto& key=model.boneKeys[index];
            rows.push_back({key,bone_scale::Key(raw,index),bone_scale::KeyCurve(raw,index)});
            if(!key.next)break;
            index=key.next;
        }
        return rows;
    }
};
auto Lower(std::vector<Row>& rows,int frame){
    return std::lower_bound(rows.begin(),rows.end(),unsigned(frame),[](const Row& row,unsigned f){return row.key.frame<f;});
}
struct Output {
    int bone;
    std::vector<Row> rows;
    std::unique_ptr<bone_curve::Tracks> author;
    int first=0,last=0;
};
bool HasScaleBasis(const bone_scale::Matrix& m){
    for(int i=0;i<9;++i)if(i%4==0?m.v[i]<0:m.v[i]!=0)return true;
    return false;
}
void Reduce(const Source& source,Output& output){
    auto& rows=output.rows;
    auto begin=Lower(rows,source.request.first),end=Lower(rows,source.request.last+1);
    const auto bone=output.bone;
    if(bone_curve::HasAuthoredTrack(source.raw,bone)){
        bone_curve::Tracks old;
        std::string error;
        auto next=std::make_unique<bone_curve::Tracks>();
        bool quaternion=false;
        if(!bone_curve::ReadDetached(source.raw,bone,old,&quaternion)||
            !motion_reduction::ReduceAuthored(old,quaternion,source.request.first,source.request.last,
                source.request.tolerance,*next,error))throw std::runtime_error(error);
        std::set<int> frames;
        for(const auto& lane:*next)for(const auto& key:lane.keys)
            if(key.frame>=source.request.first&&key.frame<=source.request.last)frames.insert(key.frame);
        for(auto it=begin;it!=end;++it){
            // Free curves describe scale magnitudes. Native rows also carry
            // matrix bases and discrete physics changes that cannot be removed.
            if(HasScaleBasis(it->scale)||(it!=rows.begin()&&
                (it->key.physicsDisabled!=(it-1)->key.physicsDisabled||HasScaleBasis((it-1)->scale)))||
                (it+1!=rows.end()&&HasScaleBasis((it+1)->scale))){
                const int frame=int(it->key.frame);
                if(frames.insert(frame).second){
                    // The extended VMD mirror needs an authored key at every native row.
                    std::size_t index=0;
                    if(ac::InsertPreservingShape((*next)[0],frame,index,error)==ac::InsertResult::Rejected)
                        throw std::runtime_error(error);
                }
            }
        }
        std::vector<Row> mirror;
        for(int frame:frames){
            auto it=Lower(rows,frame);
            auto row=source.Sample(bone,frame);
            if(it!=rows.end()&&int(it->key.frame)==frame)row=*it;
            bone_curve::SampleAuthoredPose(*next,quaternion,frame,row.key.position,row.key.rotation,row.scale);
            if(!mirror.empty()){
                const int previous=int(mirror.back().key.frame);
                for(int lane=0;lane<4;++lane){
                    auto rate=bone_scale::LinearCurve();
                    if(lane!=3||!quaternion)rate=bone_curve::MirrorRate(*next,previous,frame,lane,rate);
                    for(int j=0;j<4;++j)row.key.interpolation[lane+4*j]=rate[j];
                }
                row.scaleCurve=bone_curve::MirrorRate(*next,previous,frame,4,bone_scale::LinearCurve());
            }
            mirror.push_back(row);
        }
        begin=rows.erase(begin,end);rows.insert(begin,mirror.begin(),mirror.end());
        output.author=std::move(next);
        return;
    }
    if(end-begin<3||source.model.boneTable[bone].type==mdl::BoneType::InertTip||
       source.model.boneTable[bone].type==mdl::BoneType::CoRotate)return;
    const int first=int(begin->key.frame),last=int((end-1)->key.frame);
    std::vector<Row> samples,kept;
    auto original=begin;
    for(int f=first;f<=last;++f){
        if((f-first)%128==0)source.Tick(f);
        samples.push_back(source.Sample(bone,f));
        if(original!=end&&int(original->key.frame)==f){
            std::copy_n(original->key.interpolation,16,samples.back().key.interpolation);
            samples.back().scaleCurve=original->scaleCurve;
            ++original;
        }
    }
    samples.front()=*begin;
    std::string error;
    std::set<int> cuts{first,last};
    const int selector=source.model.boneTable[bone].slotIndex;
    if(selector>=0&&source.display){
        // The native player can snap a whole bone interval across a parent switch.
        // Keep both integer sides so it cannot snap a newly fitted moving segment.
        for(unsigned i=0;i<source.display->KeyCount();++i){
            std::uint32_t frame=0;
            if(!source.display->KeyFrame(i,frame))throw std::runtime_error("invalid display frame");
            if(frame<=unsigned(first)||frame>unsigned(last))continue;
            DisplaySelectorSample state;
            if(source.display->SampleSelector(selector,frame,state)!=DisplayMotionStatus::Ok)
                throw std::runtime_error("invalid parent track");
            if(state.windowStart==frame){cuts.insert(int(frame)-1);cuts.insert(int(frame));}
        }
    }
    if(cuts.size()==2){
        if(!motion_reduction::ReduceLegacy(samples,source.request.tolerance,kept,error))throw std::runtime_error(error);
    }else{
        int start=first;
        for(int stop:cuts){
            if(stop==start)continue;
            std::vector<Row> piece(samples.begin()+(start-first),samples.begin()+(stop-first+1)),reduced;
            if(!motion_reduction::ReduceLegacy(piece,source.request.tolerance,reduced,error))throw std::runtime_error(error);
            kept.insert(kept.end(),reduced.begin()+(kept.empty()?0:1),reduced.end());
            start=stop;
        }
    }
    if(kept.size()>=std::size_t(end-begin))return;
    // Keep the endpoints of the existing intervals at either range boundary.
    begin=rows.erase(begin,end);rows.insert(begin,kept.begin(),kept.end());
}

void StageSwitches(const Source& source,const std::vector<int>& chains,bool enabled,plugins::ModelPasteSource& switches){
    switches.bakeIkSwitches=true;
    const auto& req=source.request;
    std::set<int> frames{req.first};
    for(unsigned i=0;i<source.display->KeyCount();++i){
        std::uint32_t frame;
        if(!source.display->KeyFrame(i,frame))throw std::runtime_error("invalid display frame");
        if(frame>unsigned(req.first)&&frame<=unsigned(req.last))frames.insert(int(frame));
    }
    if(req.last<frame_limits::maximum)frames.insert(req.last+1);
    for(int frame:frames){
        plugins::ModelDisplayPasteRecord row;row.frame=frame;row.ikTargetsResolved=true;
        if(source.display->SampleVisibility(frame,row.visible)!=DisplayMotionStatus::Ok)throw std::runtime_error("invalid visibility");
        bool needed=false;
        for(unsigned chain=0;chain<source.display->IkCount();++chain){
            mdl::IkClipboardState state{};
            if(source.display->SampleIk(chain,frame,state.enabled)!=DisplayMotionStatus::Ok)throw std::runtime_error("invalid IK flag");
            if(std::find(chains.begin(),chains.end(),int(chain))!=chains.end()){
                needed|=(bool(state.enabled)!=enabled);
                if(frame<=req.last)state.enabled=enabled;
            }
            row.ik.push_back(state);
            row.ikTargets.push_back(source.model.ikChains[chain].boneIndex);
        }
        if(!needed)continue;
        switches.displays.push_back(std::move(row));
    }
}

void StageOutsideParentClear(const Source& source,const std::vector<int>& bones,plugins::ModelPasteSource& switches){
    if(!source.display||!source.model.boneOrderCount)return;
    const auto& req=source.request;
    std::vector<int> slots;
    for(unsigned s=0;s<source.display->SelectorCount();++s){
        std::int32_t bone=-1;
        if(source.display->SelectorBone(s,bone)&&bone>=0&&
           std::find(bones.begin(),bones.end(),bone)!=bones.end())
            slots.push_back(static_cast<int>(s));
    }
    if(slots.empty())return;
    std::set<int> frames{req.first};
    for(unsigned i=0;i<source.display->KeyCount();++i){
        std::uint32_t frame=0;
        if(!source.display->KeyFrame(i,frame))throw std::runtime_error("invalid display frame");
        if(frame>unsigned(req.first)&&frame<=unsigned(req.last))frames.insert(int(frame));
    }
    if(req.last<frame_limits::maximum)frames.insert(req.last+1);
    for(int frame:frames){
        plugins::ModelDisplayPasteRecord row;row.frame=frame;row.ikTargetsResolved=true;
        if(source.display->SampleVisibility(frame,row.visible)!=DisplayMotionStatus::Ok)throw std::runtime_error("invalid visibility");
        for(unsigned chain=0;chain<source.display->IkCount();++chain){
            mdl::IkClipboardState state{};
            if(source.display->SampleIk(chain,frame,state.enabled)!=DisplayMotionStatus::Ok)throw std::runtime_error("invalid IK flag");
            row.ik.push_back(state);
            row.ikTargets.push_back(source.model.ikChains[chain].boneIndex);
        }
        bool changed=false;
        for(unsigned s=0;s<source.model.boneOrderCount;++s){
            DisplaySelectorSample state{};
            if(source.display->SampleSelector(s,frame,state)!=DisplayMotionStatus::Ok)throw std::runtime_error("invalid parent track");
            mdl::SelectorClipboardState out{};
            out.modelIndex=state.modelIndex;
            out.boneIndex=state.boneIndex;
            if(frame<=req.last&&std::find(slots.begin(),slots.end(),int(s))!=slots.end()){
                if(out.modelIndex!=-1||out.boneIndex!=-1)changed=true;
                out.modelIndex=-1;
                out.boneIndex=-1;
            }
            row.selectors.push_back(out);
        }
        if(changed||frame==req.last+1)switches.displays.push_back(std::move(row));
    }
}

void SpliceAuthor(const Source& source,Output& out,const std::vector<Row>& converted){
    if(!bone_curve::HasAuthoredTrack(source.raw,out.bone))return;
    auto tracks=std::make_unique<bone_curve::Tracks>();
    bool quaternion=false;
    if(!bone_curve::ReadDetached(source.raw,out.bone,*tracks,&quaternion))throw std::runtime_error("cannot read authored curves");
    const int first=source.request.first,last=source.request.last;
    const int left=std::max(0,first-1),right=std::min(frame_limits::maximum,last+1);
    const int channels=source.request.mode==Mode::FkToIk?3:6;
    std::string error;
    int previousRotation=0,nextRotation=frame_limits::maximum;
    if(quaternion&&channels==6)for(int c=3;c<6;++c)for(const auto& k:(*tracks)[c].keys){
        if(k.frame<left)previousRotation=std::max(previousRotation,k.frame);
        if(k.frame>right)nextRotation=std::min(nextRotation,k.frame);
    }
    auto leftPose=source.Sample(out.bone,left),rightPose=source.Sample(out.bone,right);
    std::array<double,3> leftReference,rightReference;
    for(int i=0;i<3;++i){
        leftReference[i]=ac::Evaluate((*tracks)[3+i],left).value;
        rightReference[i]=ac::Evaluate((*tracks)[3+i],right).value;
    }
    const auto leftAngles=bone_curve::EulerNear(leftPose.key.rotation,leftReference);
    const auto rightAngles=bone_curve::EulerNear(rightPose.key.rotation,rightReference);
    std::vector<std::array<double,3>> angles;
    if(channels==6)for(const auto& sample:converted)angles.push_back(bone_curve::EulerNear(sample.key.rotation,
        angles.empty()?leftAngles:angles.back()));
    for(int c=0;c<channels;++c){
        auto& lane=(*tracks)[c];
        const auto insert=[&](int f){
            std::size_t at=0;
            if(ac::InsertPreservingShape(lane,f,at,error)==ac::InsertResult::Rejected)throw std::runtime_error(error);
            return at;
        };
        if(c>=3&&quaternion){insert(previousRotation);if(nextRotation<frame_limits::maximum)insert(nextRotation);}
        const auto a=insert(left),b=insert(right);
        const auto leftKey=lane.keys[a],rightKey=lane.keys[b];
        auto unwrapped=[](double value,double reference){return value+360.*std::round((reference-value)/360.);};
        auto reference=leftKey.value;
        std::vector<ac::Key> keys(lane.keys.begin(),lane.keys.begin()+a);
        for(int f=left;f<=right;++f){
            ac::Key k=f==left?leftKey:f==right?rightKey:ac::Key{};
            k.frame=f;k.tangent=ac::Tangent::Free;
            if(f>left){k.interpolation=ac::Interpolation::Linear;k.inWeight=1./3;k.inSlope=0;}
            if(f<right){k.outWeight=1./3;k.outSlope=0;}
            if(f>=first&&f<=last)k.value=c<3?converted[f-first].key.position[c]:unwrapped(angles[f-first][c-3],reference);
            else if(c>=3&&quaternion)k.value=unwrapped(f==left?leftAngles[c-3]:rightAngles[c-3],k.value);
            reference=k.value;keys.push_back(k);
        }
        keys.insert(keys.end(),lane.keys.begin()+b+1,lane.keys.end());
        lane.keys.swap(keys);
    }
    if(!bone_curve::ValidateFreeTracks(*tracks,error))throw std::runtime_error(error);
    out.author=std::move(tracks);
}

// The controls of an old VMD belong to the incoming interval. A cut through
// that interval changes its time normalization. Bake the two flanking pieces
// up to their original anchors so every outside integer pose survives.
void SplicePose(const Source& source,Output& out,const std::vector<Row>& converted){
    SpliceAuthor(source,out,converted);
    auto& rows=out.rows;
    const int first=source.request.first,last=source.request.last;
    auto begin=Lower(rows,first),end=Lower(rows,last+1);
    int from=first,to=last;
    if(begin!=rows.begin()&&(begin==rows.end()||int(begin->key.frame)!=first)){
        from=begin==rows.end()?first-1:int((begin-1)->key.frame)+1;
    }else if(first>0&&begin!=rows.begin())from=int((begin-1)->key.frame)+1;
    if(end!=rows.end())to=int(end->key.frame);
    else if(last<frame_limits::maximum)to=last+1;
    if(source.model.boneTable[out.bone].slotIndex<0){
        const auto linear=[](const Row& row){
            if(!bone_scale::Linear(row.scaleCurve))return false;
            for(int lane=0;lane<4;++lane){
                const auto* p=row.key.interpolation+lane;
                if(p[0]!=p[4]||p[8]!=p[12])return false;
            }
            return true;
        };
        if(begin==rows.end()||linear(*begin))from=std::max(0,first-1);
        if(end==rows.end()||linear(*end))to=std::min(frame_limits::maximum,last+1);
    }
    if(out.author){
        // The free curves already preserve the two outside segments. Only
        // mirror the guard keys that were inserted in the authored lanes.
        from=std::max(0,first-1);
        to=std::min(frame_limits::maximum,last+1);
    }
    out.first=from;out.last=to;
    std::vector<Row> replacement;
    for(int frame=from;frame<=to;++frame){
        if((frame-from)%256==0)source.Tick(frame);
        replacement.push_back(frame>=first&&frame<=last?converted[frame-first]:source.Sample(out.bone,frame));
    }
    auto at=rows.erase(Lower(rows,from),Lower(rows,to+1));
    rows.insert(at,replacement.begin(),replacement.end());
}

MmsBoneMotionKeyV1 AbiRow(const Row& row){
    MmsBoneMotionKeyV1 key{};key.h={sizeof(key),1,0};key.frame=int(row.key.frame);
    key.flags=MMS_MOTION_KEY_NATIVE_CONTROLS|MMS_MOTION_KEY_PHYSICS_KNOWN;
    if(row.key.physicsDisabled)key.flags|=MMS_MOTION_KEY_PHYSICS_DISABLED;
    std::copy_n(row.key.position,3,key.position);std::copy_n(row.key.rotation,4,key.rotation);
    std::copy_n(row.key.interpolation,16,key.interpolation);
    std::copy(row.scale.v.begin(),row.scale.v.end(),key.scale);
    std::copy(row.scaleCurve.begin(),row.scaleCurve.end(),key.scaleInterpolation);
    return key;
}
void Publish(Source& source,std::vector<Output>& output,const plugins::ModelPasteSource& switches){
    auto& app=source.app;
    auto* history=plugins::NativeHistory(&app);
    if(!history)history=plugins::BoundNativePoseHistory(&app);
    if(!history||history->CheckNativeEdit()!=MMS_OK)throw std::runtime_error("history busy");
    std::vector<std::vector<MmsBoneMotionKeyV1>> storage(output.size());
    std::vector<plugins::BoneMotionRangeTrack> tracks;
    int first=source.request.first,last=source.request.last;
    for(const auto& item:output){first=std::min(first,item.first);last=std::max(last,item.last);}
    for(std::size_t i=0;i<output.size();++i){
        for(auto it=Lower(output[i].rows,first),end=Lower(output[i].rows,last+1);it!=end;++it)storage[i].push_back(AbiRow(*it));
        tracks.push_back({unsigned(output[i].bone),storage[i].data(),uint32_t(storage[i].size()),output[i].author.get()});
    }
    const auto slot=app.SelectedModelSlot();
    std::shared_ptr<plugins::HistoryChange> change;
    if(plugins::PlanModelMotionBake(app,slot,first,last,tracks,switches,change)!=MMS_OK)
        throw std::runtime_error("cannot prepare motion");
    if(!change)return;
    const bool ordinary=!plugins::BoundNativePoseHistory(&app);
    if(ordinary&&plugins::GuardOrdinaryTimelineChange(app,*history,slot,change)!=MMS_OK)throw std::runtime_error("history changed");
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
    if(history->PrepareNative(plugins::kModelMotionBakeHistoryLabel,std::move(change),transaction)!=MMS_OK||
       history->CommitNative(std::move(transaction))!=MMS_OK)throw std::runtime_error("cannot commit motion");
    if(ordinary)plugins::DiscardOrdinaryTimelineRedo(app,slot);
    plugins::PublishBoundPoseEdit(app,*history,true);
}

void Export(Source& source,Result& result){
    const auto& req=source.request;
    std::vector<legacy_bake_vmd::BoneTrack> bones;
    std::vector<legacy_bake_vmd::MorphTrack> morphs;
    for(int bone:req.bones){
        std::vector<Row> samples,kept;
        for(int f=req.first;f<=req.last;++f){
            if((f-req.first)%128==0)source.Tick(f);
            auto pose=source.Sample(bone,f);
            if(!bone_scale::Identity(pose.scale)){
                if(!req.omitLegacyScale)throw Failure{Text(source.app,L"所选骨骼含缩放或剪切。勾选「忽略缩放／剪切」可仅导出局部位移与旋转。",L"To export local translation and rotation without scale or shear, select Omit scale/shear.",L"ローカル移動・回転のみ出力するには「スケール等を省略」を選択してください。")};
                pose.scale=bone_scale::Matrix{};
            }
            samples.push_back(pose);
        }
        std::string error;
        if(!motion_reduction::ReduceLegacy(samples,req.tolerance,kept,error))throw std::runtime_error(error);
        legacy_bake_vmd::BoneTrack track{unsigned(bone)};
        for(const auto& row:kept)track.keys.push_back(row.key);
        result.before+=samples.size();result.after+=kept.size();bones.push_back(std::move(track));
    }
    for(int morph:req.morphs){
        ac::Track author;std::string error;
        if(!morph_curve::Read(source.raw,morph,author,error))throw std::runtime_error(error);
        legacy_bake_vmd::MorphTrack track{unsigned(morph)};
        for(int frame=req.first;frame<=req.last;++frame){
            if((frame-req.first)%128==0)source.Tick(frame);
            mdl::MorphKey key{};key.frame=frame;key.value=float(ac::Evaluate(author,frame).value);
            track.keys.push_back(key);
        }
        result.before+=track.keys.size();result.after+=track.keys.size();morphs.push_back(std::move(track));
    }
    source.Tick(req.last);
    if(!legacy_bake_vmd::Save(*req.destination,source.model,bones,req.first,req.last,result.message,source.app.EnglishUI(),morphs))
        throw Failure{result.message};
}
}
Result Run(MMDApp& app,const Request& req,const Progress& progress,const std::function<void()>& finishSampling){
    Result result;
    const auto reportRetained=[&] {
        if(!result.retainedOutput.empty())
            result.message+=std::wstring(Text(app,L"\n原文件保留在：",L"\nPrevious file retained at: ",L"\n元のファイルの保存先："))+result.retainedOutput;
    };
    try{
        auto* raw=app.SelectedModel();
        if(!raw||app.CameraMode()||req.first<0||req.last<req.first||req.last>frame_limits::maximum||
            (req.bones.empty()&&(req.mode!=Mode::LegacyFile||req.morphs.empty()))||
            ((req.mode==Mode::LegacyFile||IsFbxExport(req.mode))&&!req.destination))throw std::invalid_argument("invalid request");
        if(req.mode==Mode::LegacyFile&&req.last-req.first>frame_limits::legacyMaximum)
            throw Failure{Text(app,L"所选区间超过旧版 MMD 的帧范围。",L"The clip exceeds the original MMD frame limit.",L"選択範囲が旧 MMD のフレーム上限を超えています。")};
        Source source{app,req,progress,raw,*mdl::Mdl(raw)};
        for(int bone:req.bones)if(bone<0||unsigned(bone)>=source.model.boneCount)throw std::invalid_argument("invalid bone");
        source.Tick(req.first);
        if(IsFbxExport(req.mode)){
            ExportFbx(app,req,result,[&](int f){source.Tick(f);});
            result.success=true;
            reportRetained();
            return result;
        }
        if(!req.bones.empty()){
            source.motion=BoneMotionSnapshot::Capture(raw);
            if(!source.motion)throw std::runtime_error("invalid bone motion snapshot");
        }
        if(source.model.displayKeys)source.display=DisplayMotionSnapshot::Capture(raw);
        else if(source.model.boneOrderCount||source.model.ikChainCount)throw std::runtime_error("missing display keys");
        std::vector<Output> output;
        plugins::ModelPasteSource switches;
        if(req.mode==Mode::LegacyFile)Export(source,result);
        else {
            std::unique_ptr<kinematic_bake::Sampler> solver;
            const bool convert=req.mode==Mode::FkToIk||req.mode==Mode::IkToFk;
            const bool outsideParent=req.mode==Mode::OutsideParentBake;
            if(outsideParent){
                if(!source.display||!source.model.boneOrderCount)
                    throw Failure{Text(app,L"当前模型没有可烘焙的外亲关系。",L"The current model has no outside-parent relationships to bake.",L"現在のモデルには焼き込める外部親がありません。")};
                StageOutsideParentClear(source,req.bones,switches);
            }else if(convert){
                auto error=kinematic_bake::Sampler::Create(app,req.mode==Mode::FkToIk?kinematic_bake::Direction::FkToIk:
                    kinematic_bake::Direction::IkToFk,req.bones,solver);
                if(error==kinematic_bake::Error::NoChains)throw Failure{Text(app,L"所选骨骼没有关联的 IK 链。",L"No IK chains use the selected bones.",L"選択したボーンに関連する IK チェーンがありません。")};
                if(error!=kinematic_bake::Error::None)throw Failure{Text(app,L"无法读取所选 IK 链或其依赖骨骼。",L"The selected IK chains or their dependencies could not be evaluated.",L"選択 IK チェーンまたは依存ボーンを評価できません。")};
                StageSwitches(source,solver->Chains(),req.mode==Mode::FkToIk,switches);
            }else if(req.mode!=Mode::Reduce)throw std::invalid_argument("invalid bake mode");
            for(int bone:convert?solver->Bones():req.bones){
                Output edit{bone,source.Original(bone),nullptr,req.first,req.last};
                result.before+=Lower(edit.rows,req.last+1)-Lower(edit.rows,req.first);
                if(!convert&&!outsideParent){source.Tick(req.first);Reduce(source,edit);}
                output.push_back(std::move(edit));
            }
            if(outsideParent){
                std::vector<std::vector<Row>> sampled(output.size());
                for(int f=req.first;f<=req.last;++f){
                    source.Tick(f);
                    for(std::size_t b=0;b<output.size();++b){
                        sampled[b].push_back(source.Sample(output[b].bone,f));
                    }
                }
                for(std::size_t i=0;i<output.size();++i)SplicePose(source,output[i],sampled[i]);
            }else if(convert){
                std::vector<std::vector<Row>> sampled(output.size());
                std::vector<BoneMotionSample> pose;
                for(int f=req.first;f<=req.last;++f){
                    source.Tick(f);
                    if(solver->Sample(f,pose)!=kinematic_bake::Error::None||pose.size()!=output.size())
                        throw Failure{Text(app,L"原生求解器无法还原此姿态，帧 ",L"The native solver cannot reproduce the pose at frame ",L"元の姿勢を再現できないフレーム：")+std::to_wstring(f)};
                    for(std::size_t b=0;b<pose.size();++b)sampled[b].push_back(Source::FromPose(pose[b],f));
                }
                for(std::size_t i=0;i<output.size();++i)SplicePose(source,output[i],sampled[i]);
            }
            for(auto& edit:output)result.after+=Lower(edit.rows,req.last+1)-Lower(edit.rows,req.first);
            source.Tick(req.last);
            if(finishSampling)finishSampling();
            Publish(source,output,switches);
        }
        result.success=true;
    }catch(const Stopped&){result.cancelled=true;}
    catch(const Failure& failure){result.message=failure.text;}
    catch(const std::exception& e){
        result.message=Text(app,L"动作烘焙未完成。",L"Motion bake failed. ",L"モーション焼き込みに失敗しました。");
        const std::string reason=e.what();result.message.append(reason.begin(),reason.end());
    }
    reportRetained();
    return result;
}
}
