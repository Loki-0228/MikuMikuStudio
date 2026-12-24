#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "mikumikustudio/negative_frames.hpp"
#include "timeline_move_offset.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/morph_display_rows.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bone_scale_io.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/frame_clipboard.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/frame_scope.hpp"
#include "mikumikustudio/clipboard_layout.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/bone_motion_snapshot.hpp"
#include "mikumikustudio/display_motion_snapshot.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "negative_key_sampling.hpp"
#include "negative_key_data.hpp"
#include "negative_history.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "accessory_key_sampling.hpp"
#include "negative_camera_author_codec.hpp"
#include "negative_environment_author_codec.hpp"
#include "negative_value_codec.hpp"
#include "negative_copy_source.hpp"
#include "negative_selection.hpp"
#include "negative_rate.hpp"
#include "negative_value.hpp"
#include "camera_distance.hpp"
#include "mikumikustudio/interpolation_link.hpp"
#include "negative_model_sampling.hpp"
#include "negative_paste_authoring.hpp"
#include "negative_retime_authoring.hpp"
#include "../plugins/scene_object_history.hpp"
#include "../model/keyframe_common.hpp"
#include "../model/seek_rigid_source.hpp"
#include "../plugins/frame_copy_batch.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "../plugins/native_accessory_parent_history.hpp"
#include "../plugins/native_global_key_delete.hpp"
#include "../plugins/native_signed_key_delete.hpp"
#include "../plugins/native_model_keys.hpp"
#include "../plugins/native_key_move_source.hpp"
#include "../plugins/native_signed_key_delete.hpp"
#include "../plugins/native_key_commands.hpp"
#include "../plugins/history_runtime.hpp"
#include "../plugins/ui_timeline_draft.hpp"
#include "../window/timeline_rows.hpp"
#include "../plugins/native_signed_paste.hpp"
#include "../plugins/native_signed_paste_plan.hpp"
#include "../plugins/native_signed_paste_aggregate.hpp"
#include "../plugins/native_signed_global_convert.hpp"
#include "../plugins/native_signed_model_convert.hpp"
#include "../plugins/native_signed_display_convert.hpp"
#include "../plugins/native_object_commands.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/runtime_log.hpp"
#endif
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "../plugins/native_pose_scope.hpp"
#include "../plugins/native_history_commands.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <set>
#include <tuple>
#include <type_traits>
#include <limits>
#include <unordered_map>

namespace mikumikustudio {
void RefreshAfterFrameApply(MMDApp*);
void PaintTimelineKeys(MMDApp*);
void RegisterCameraState(MMDApp*,int);void RegisterLightState(MMDApp*,int);
void RegisterSelfShadowState(MMDApp*,int);void RegisterGravityKeyCurrent(MMDApp*,std::int32_t);
void RegisterAccessoryKey(MMDApp*,int,int);
}

namespace mikumikustudio::negative_frames {
#if !MMD_ORIGINAL_PROFILE
static bool RememberCameraParents(MMDApp&,const detail::Key&,std::array<bool,kModelSlotCount>&);
#endif
namespace {
using Values=std::array<double,16>;
using Key=detail::Key;
sampling::Family GlobalFamily(int kind) noexcept {
    return kind==2?sampling::Family::Camera:kind==3?sampling::Family::Light:
        kind==4?sampling::Family::Shadow:kind==5?sampling::Family::Gravity:sampling::Family::Accessory;
}
bool InActiveTimeline(MMDApp& app,const Key& key) noexcept {
    return app.CameraMode()?!key.model:key.model && key.model==app.SelectedModel();
}
struct BoundDrag;
struct State {
    std::shared_ptr<const char> lifetime=std::make_shared<const char>(0);
    std::vector<Key> keys,clipboard;
    struct Snapshot {
        std::vector<Key> keys;
        const unsigned char* model = nullptr;
#if MMD_ORIGINAL_PROFILE
        unsigned nativeCursor = 0;
#else
        legacy_undo::Receipt nativeCursor;
#endif
        bool drag = false;
        std::uint64_t legacyCursor = 0;
    };
    std::vector<Snapshot> undo,redo;
    std::vector<std::pair<std::size_t,int>> dragging;
    std::int64_t dragMin=0,dragMax=0;
    int dragOffset=0;
    bool dragHistory=false, boundDragOwned=false;
    std::shared_ptr<BoundDrag> boundDrag;
    // Bumped by every insert/remove/replace of the key vector. BeginDrag stores
    // the value it planned against; Drag refuses stale positions once they no
    // longer describe that vector.
    std::uint64_t keysGeneration=0,dragGeneration=0;
#if !MMD_ORIGINAL_PROFILE
    struct {
        std::uint64_t generation = 0;
        const unsigned char* model = nullptr;
        std::vector<std::size_t> indices;
        bool valid = false;
    } rateOrder;
#endif
    std::uint64_t legacyCursor = 0, legacySerial = 0;
};
std::map<const MMDApp*,State> states;
// The caller has already resolved key.model to a live slot. A whole
// timeline scan can check the active model once for all of its keys.
bool CurrentModelTrack(const mdl::ModelRecord* record, const Key& key) noexcept {
    if(record && key.identity==record->boneTable && key.target<0) {
        if(key.target==-1)return true;
        if(key.target<=-1000000)return std::int64_t(-1000000)-key.target<record->boneOrderCount;
        return std::int64_t(-2)-key.target<record->ikChainCount;
    }
    return record && key.identity==(key.morph ? static_cast<const void*>(record->morphs) : record->boneTable) &&
        key.target>=0 && key.target<int(key.morph ? record->morphCount : record->boneCount);
}
bool Current(const MMDApp& app,const Key& key) {
    if(!key.model) {
        if(key.target>=1000 && key.target<1255)return app.AccessorySlot(key.target-1000)==key.identity && key.identity;
        return key.identity==&app && key.target>=2 && key.target<=5;
    }
    for(int slot=0;slot<255;++slot)if(app.ModelSlot(slot)==key.model)
        return CurrentModelTrack(mdl::Mdl(key.model),key);
    return false;
}
MMDApp* Owner(unsigned char* model) {
    if(!g_Block || !model)return nullptr;
    for(int slot=0;slot<255;++slot)if(g_Block->ModelSlot(slot)==model)return g_Block;
    return nullptr;
}
State::Snapshot Snapshot(const State& state) {
    const auto* model=g_Block && !g_Block->CameraMode() ? g_Block->SelectedModel() : nullptr;
#if MMD_ORIGINAL_PROFILE
    const auto cursor = model ? mdl::Mdl(model)->undoState[0] : 0;
#else
    const auto cursor = model ? legacy_undo::Capture(*mdl::Mdl(model)) : legacy_undo::Receipt{};
#endif
    return {state.keys,model,cursor,false,state.legacyCursor};
}
void History(State& state) {
    state.undo.push_back(Snapshot(state));
    if(state.undo.size()>30)state.undo.erase(state.undo.begin());
    state.redo.clear();
    state.legacyCursor = ++state.legacySerial;
}
// End the private drag transaction. The pending snapshot is removed only when
// it still sits on top and made no net change; an older drag record the user
// can still undo is never popped.
void AbortDrag(State& state) {
    state.boundDrag.reset(); state.boundDragOwned=false;
    if(state.dragHistory && state.dragOffset==0 && !state.undo.empty() && state.undo.back().drag) {
        state.legacyCursor = state.undo.back().legacyCursor;
        state.undo.pop_back();
    }
    state.dragging.clear();state.dragHistory=false;state.dragOffset=0;state.dragGeneration=0;
}
Values Pose(unsigned char* model,int target,bool morph) {
    Values values{};auto& record=*mdl::Mdl(model);
    if(target<0) {
        if(target==-1)values[0]=record.loadComplete;
        else if(target<=-1000000) {
            const auto& reference=mdl::BoneOrder(model)[-1000000-target];
            values[0]=double(reference.linkedModel);values[1]=double(reference.linkedBone);
        } else values[0]=mdl::IkChains(model)[-2-target].enabled;
        return values;
    }
    if(morph)values[0]=record.morphs[target].value;
    else {
        const auto& bone=record.boneTable[target];
        std::copy_n(bone.trans,3,values.begin());
        std::copy_n(bone.rotQuat,4,values.begin()+3);
        const auto scale=bone_scale::Pose(model,target);
        std::copy(scale.v.begin(),scale.v.end(),values.begin()+7);
    }
    return values;
}
void Apply(unsigned char* model,int target,bool morph,const Values& values) {
    auto& record=*mdl::Mdl(model);
    if(target<0) {
        if(target==-1)record.loadComplete=values[0]!=0;
        else if(target<=-1000000) {
            auto& reference=mdl::BoneOrder(model)[-1000000-target];
            reference.linkedModel=int(values[0]);reference.linkedBone=int(values[1]);
        } else mdl::IkChains(model)[-2-target].enabled=values[0]!=0;
        return;
    }
    if(morph)record.morphs[target].value=values[0];
    else {
        auto& bone=record.boneTable[target];
        std::copy_n(values.begin(),3,bone.trans);
        std::copy_n(values.begin()+3,4,bone.rotQuat);
        bone_scale::Matrix scale;std::copy_n(values.begin()+7,9,scale.v.begin());
        bone_scale::SetPose(model,target,scale);
    }
}
bool Valid(const Values& values,bool morph) {
    for(double value:values)if(!std::isfinite(value) || std::abs(value)>std::numeric_limits<float>::max())return false;
    if(morph)return true;
    double norm=0;for(int i=3;i<7;++i)norm+=double(values[i])*values[i];
    bone_scale::Matrix scale;std::copy_n(values.begin()+7,9,scale.v.begin());
    return norm>1e-20 && bone_scale::Valid(scale);
}
bool Integer(double value,double first,double last) {
    return std::isfinite(value) && value>=first && value<=last && std::trunc(value)==value;
}
int SignedEnvironmentIndex(const MMDApp& app, const Key& key) noexcept {
    if (key.model || key.identity != &app || key.frame >= 0 ||
        key.target < int(Global::Light) || key.target > int(Global::Gravity)) return -1;
    return key.target - int(Global::Light);
}
int SignedAccessorySlot(const MMDApp& app, const Key& key) noexcept {
    if (key.model || key.morph || key.frame >= 0 || key.target < 1000 ||
        key.target >= 1000 + int(kModelSlotCount) || !Current(app, key)) return -1;
    return key.target - 1000;
}

bool GlobalValid(const Values& values,int kind) {
    for(double value:values)if(!std::isfinite(value) || std::abs(value)>std::numeric_limits<float>::max())return false;
    if(kind==2)return Integer(values[8],0,1) && Integer(values[9],-1,254) && Integer(values[10],-1,frame_limits::maximum) && values[7]>=0 && values[7]<=180;
    if(kind==3)return true;
    if(kind==4)return Integer(values[0],0,2);
    if(kind==5)return Integer(values[4],std::numeric_limits<std::int32_t>::min(),std::numeric_limits<std::int32_t>::max()) && Integer(values[5],0,1);
    return kind>=1000 && kind<1255 && Integer(values[8],0,1) && Integer(values[9],0,1) &&
        Integer(values[10],-1,254) && Integer(values[11],-1,frame_limits::maximum);
}
void Upsert(State& state,const Key& key,bool registerPose=false) {
    // Every key insertion goes through here; end a live drag before the vector
    // it planned against changes shape.
    AbortDrag(state);
    auto found=std::find_if(state.keys.begin(),state.keys.end(),[&](const Key& existing) {
        return existing.model==key.model && existing.identity==key.identity && existing.morph==key.morph &&
            existing.target==key.target && existing.frame==key.frame;
    });
    if(found==state.keys.end())state.keys.push_back(key);
    else {
        // A pose registration carries no replacement handles. Keep the
        // original controls and deactivate only axes whose endpoints changed.
        auto incoming=found->author;
        *found=key;
        if(registerPose&&incoming&&incoming->Author()&&incoming->Author()->Data().valueOverrides)
            found->author=std::move(incoming);
    }
    // Any insertion or replacement invalidates press-time indices and key
    // identity; the next Drag drops its stale plan instead of writing through
    // it.
    ++state.keysGeneration;
}
int GlobalRow(MMDApp& app,const Key& key) {
    if(key.target>=1000) {
        for(int band=0;band<200 && app.state.jointLineMap[band]>=0;++band)
            if(app.state.jointLineMap[band]==key.target-1000)return 4+band;
        return -1;
    }
    return key.target-2;
}
struct KeyRows {
    const mdl::ModelRecord* model;
    morph_display::Rows morphs;
#if !MMD_ORIGINAL_PROFILE
    std::optional<timeline_rows::BoneRows> bones;
#endif
    explicit KeyRows(MMDApp* app)
        : model(app->CameraMode() ? nullptr : mdl::Mdl(app->SelectedModel())), morphs(model) {
#if !MMD_ORIGINAL_PROFILE
        if(model && timeline_rows::Current(app)) bones.emplace(app,model);
#endif
    }
};
bool VisibleRow(const Key& key,int row) {
    if(row<0||row>=200)return false;
    if(row||!key.model||key.target<0)return true;
#if MMD_ORIGINAL_PROFILE
    return false;
#else
    return !key.morph && unsigned(key.target)==mdl::Mdl(key.model)->displayRootBone;
#endif
}
template<class Function>
void ForEachRow(MMDApp& app,const Key& key,const KeyRows& rows,Function function) {
    if(!key.model) { function(GlobalRow(app,key)); return; }
    if(!rows.model || mdl::Mdl(key.model)!=rows.model) return;
    if(key.target<0) {
#if !MMD_ORIGINAL_PROFILE
        // In a published tree row zero belongs to the root bone. The
        // display/IK row can be scrolled out of view.
        if(rows.bones) {
            const auto line=rows.model->boneListSelLine;
            if(line>0 && line<200)function(line);
            return;
        }
#endif
        function(0);
        return;
    }
    const auto emit=[&](int link){ function(link<0 ? -link : link); };
    if(key.morph) { rows.morphs.ForEach(key.target,emit); return; }
#if !MMD_ORIGINAL_PROFILE
    if(rows.bones) { rows.bones->ForEach(key.target,emit); return; }
#endif
    // Before the first panel publication keep the legacy single-link lookup.
    const auto* links=rows.model->boneKeyIndices;
    const auto link=links ? static_cast<std::int32_t>(links[key.target]) : 0;
    if(link>-200 && link<200)emit(link);
}
template<class Predicate>
bool AnyRow(MMDApp& app,const Key& key,const KeyRows& rows,Predicate predicate) {
    // Aggregate all occurrences before a click or range mutates this key.
    bool hit=false;
    ForEachRow(app,key,rows,[&](int row){hit=hit || predicate(row);});
    return hit;
}
Values GlobalPose(MMDApp* app,int kind) {
    Values values{};
    if(kind>=1000) {
        const auto* object=app->AccessorySlot(kind-1000);if(!object)return values;
        for(int i=0;i<3;++i){values[i]=object->position[i];values[3+i]=object->rotation[i];}
        values[6]=object->scale;values[7]=object->opacity;values[8]=object->visible;values[9]=object->shadowEnabled;
        values[10]=double(object->parentModel);values[11]=double(object->parentBone);
    } else if(kind==2) {
        for(int i=0;i<3;++i){values[i]=app->CameraPositionAxis(i);values[3+i]=app->CameraRotation()[i];}
        values[6]=app->CameraDistance();values[7]=app->CameraFov();values[8]=app->CameraPerspective();
        values[9]=app->CameraParentModel();values[10]=app->CameraParentBone();
    } else if(kind==3)for(int i=0;i<3;++i){values[i]=app->LightDirection()[i];values[3+i]=app->LightColor()[i];}
    else if(kind==4){values[0]=float(app->SelfShadowMode());values[1]=app->ShadowDistance();}
    else {values[0]=app->GravityMagnitude();for(int i=0;i<3;++i)values[1+i]=app->GravityDirection()[i];
        values[4]=app->GravityNoise();values[5]=float(app->GravityNoiseEnabled());}
    return values;
}
void ApplyGlobal(MMDApp* app,int kind,const Values& values) {
    if(kind>=1000) {
        const auto slot=unsigned(kind-1000);
        auto* object=app->AccessorySlot(slot);if(!object)return;
#if !MMD_ORIGINAL_PROFILE
        plugins::AccessoryAttachmentEvaluation attachment(app,slot);
#endif
        for(int i=0;i<3;++i){object->position[i]=values[i];object->rotation[i]=values[3+i];}
        object->scale=values[6];object->opacity=values[7];object->visible=values[8]!=0;object->shadowEnabled=values[9]!=0;
        object->parentModel=int(values[10]);object->parentBone=int(values[11]);
#if !MMD_ORIGINAL_PROFILE
        attachment.Complete({object->parentModel,object->parentBone});
#endif
    } else if(kind==2) {
        for(int i=0;i<3;++i){app->CameraPositionAxis(i)=values[i];app->CameraRotation()[i]=values[3+i];}
        app->CameraDistance()=values[6];app->CameraFov()=float(values[7]);app->CameraPerspective()=values[8]!=0;
        app->CameraParentModel()=int(values[9]);app->CameraParentBone()=int(values[10]);
    } else if(kind==3){
        for(int i=0;i<3;++i){app->LightDirection()[i]=values[i];app->LightColor()[i]=values[3+i];}
        app->ApplyTimelineLightState();
    }
    else if(kind==4){app->SelfShadowMode()=int(values[0]);app->ShadowDistance()=values[1];}
    else {app->GravityMagnitude()=values[0];for(int i=0;i<3;++i)app->GravityDirection()[i]=values[1+i];
        app->GravityNoise()=int(values[4]);app->GravityNoiseEnabled()=values[5]!=0;}
}
Values GlobalZero(MMDApp* app,int kind) {
    auto values=GlobalPose(app,kind);
    if(kind>=1000 && app->AccessoryKeys(kind-1000)) {
        const auto& key=app->AccessoryKeys(kind-1000)[0];
        for(int i=0;i<3;++i){values[i]=key.position[i];values[3+i]=key.rotation[i];}
        values[6]=key.scale;values[7]=key.opacity;values[8]=key.visible;values[9]=key.shadowEnabled;
        values[10]=double(key.parentModel);values[11]=double(key.parentBone);
    } else if(kind==2 && app->CameraKeys()) {
        const auto& key=app->CameraKeys()[0];
        for(int i=0;i<3;++i){values[i]=key.eye[i];values[3+i]=key.target[i];}
        values[6]=key.distance;values[7]=float(key.fov);values[8]=key.perspective;
        values[9]=double(key.parentModel);values[10]=double(key.parentBone);
    } else if(kind==3 && app->LightKeys()) {
        const auto& key=app->LightKeys()[0];for(int i=0;i<3;++i){values[i]=key.direction[i];values[3+i]=key.color[i];}
    } else if(kind==4 && app->ShadowKeys()){values[0]=app->ShadowKeys()[0].mode;values[1]=app->ShadowKeys()[0].distance;}
    else if(kind==5 && app->GravityKeys()) {
        const auto& key=app->GravityKeys()[0];values[0]=key.acceleration;
        for(int i=0;i<3;++i)values[1+i]=key.direction[i];values[4]=double(key.noise);values[5]=key.noiseEnabled;
    }
    return values;
}
void Changed(MMDApp* app) {app->SceneModified()=1;if(app->MainWindow()){PanelPaint(app);PostViewRefresh(app);RefreshControls(app);}}
void U32(std::vector<std::uint8_t>& bytes,std::uint32_t value) {
    for(int i=0;i<4;++i)bytes.push_back(std::uint8_t(value>>(8*i)));
}
bool SameAuthoredKey(const Key& a,const Key& b) noexcept {
    // Selection and clipboard offsets are UI state, not authored key data.
    return detail::SameKeyData(a,b);
}
bool SameKeys(const std::vector<Key>& left,const std::vector<Key>& right) noexcept {
    if(left.size()!=right.size())return false;
    for(std::size_t i=0;i<left.size();++i) {
        const auto& a=left[i];const auto& b=right[i];
        if(!SameAuthoredKey(a,b))return false;
    }
    return true;
}
#if !MMD_ORIGINAL_PROFILE
// A retained scene object can be absent while unrelated tracks are edited.
// Its dormant keys must survive unchanged, but cannot themselves be edited.
// Comparing the dormant subsequences also handles active inserts/removals
// without allocating or dereferencing an absent object's storage.
bool SameDormantKeys(const MMDApp& app,const std::vector<Key>& a,const std::vector<Key>& b) noexcept {
    std::size_t i=0,j=0;
    for(;;) {
        while(i<a.size() && Current(app,a[i]))++i;
        while(j<b.size() && Current(app,b[j]))++j;
        if(i==a.size() || j==b.size())return i==a.size() && j==b.size();
        if(!SameAuthoredKey(a[i],b[j]))return false;
        ++i;++j;
    }
}
const void* GlobalPool(MMDApp* app,int kind) noexcept {
    if(kind==2)return app->CameraKeys();if(kind==3)return app->LightKeys();
    if(kind==4)return app->ShadowKeys();if(kind==5)return app->GravityKeys();
    return kind>=1000&&kind<1255?app->AccessoryKeys(kind-1000):nullptr;
}
struct GlobalPosePublication {
    MMDApp* app;int kind,frame;const void* identity;const void* pool;
    Values before,after,zero;
    bool IsCurrent()const noexcept {
        if(app->CurrentFrame()!=frame || GlobalPool(app,kind)!=pool)return false;
        if(kind>=1000 && app->AccessorySlot(kind-1000)!=identity)return false;
        return GlobalPose(app,kind)==before && GlobalZero(app,kind)==zero;
    }
    void Publish()const noexcept {
        if(kind==2&&(before[6]!=after[6]||before[7]!=after[7]||before[8]!=after[8]))
            app->cameraProjectionRefreshPending=true;
        ApplyGlobal(app,kind,after);
    }
};
bool SameChannel(const Key& a,const Key& b) noexcept {
    return a.model==b.model&&a.identity==b.identity&&a.target==b.target&&a.morph==b.morph;
}
const Key* TargetZero(const std::vector<Key>& zeros,const Key& key) noexcept {
    const auto found=std::find_if(zeros.begin(),zeros.end(),[&](const Key& value){return SameChannel(value,key);});
    return found==zeros.end()?nullptr:&*found;
}
std::vector<Key> CaptureDeletionZeros(MMDApp& app,const DeletionTargets& targets,std::uint64_t& budget) {
    if((targets.globals&&!targets.globals->IsCurrent())||(targets.model&&!targets.model->IsCurrent()))
        throw std::invalid_argument("stale positive deletion target");
    std::size_t count=targets.globals?targets.globals->ZeroTargets().size():0;
    const auto countModel = [&](unsigned slot, const plugins::PreparedModelKeyDeletion& model) {
        if (slot >= kModelSlotCount || !app.ModelSlot(slot) || model.ModelObject() != app.ModelSlot(slot))
            throw std::invalid_argument("negative deletion target model mismatch");
        count += model.BoneZeroTargets().size() + model.MorphZeroTargets().size();
        if (const auto* display = model.DisplayZeroTarget()) count += 1 + display->ik.size() + display->selectors.size();
    };
    if (targets.model) countModel(targets.modelSlot, *targets.model);
    if (targets.models) for (const auto& model : *targets.models) countModel(model.slot, *model.candidate);
    if(targets.morphZeros)count+=targets.morphZeros->size();
    if(count>budget/(2*sizeof(Key)))throw std::length_error("negative deletion zero target budget");
    budget-=count*2*sizeof(Key);std::vector<Key> result;result.reserve(count);
    const auto add=[&](Key key) {
        if(!Current(app,key)||TargetZero(result,key))throw std::invalid_argument("invalid duplicate deletion zero target");
        if(key.model?(key.target>=0&&!Valid(key.values,key.morph)):!GlobalValid(key.values,key.target))
            throw std::invalid_argument("invalid deletion zero values");
        result.push_back(std::move(key));
    };
    if(targets.globals)for(const auto& target:targets.globals->ZeroTargets()) {
        using Kind=curve_host::Kind;Key key;key.identity=&app;
        switch(target.kind) {
        case Kind::Camera:key.target=2;break;case Kind::Light:key.target=3;break;
        case Kind::Shadow:key.target=4;break;case Kind::Gravity:key.target=5;break;
        case Kind::Accessory:
            if(target.slot>=255)throw std::invalid_argument("negative accessory target slot");
            key.target=1000+int(target.slot);key.identity=target.object;break;
        default:throw std::invalid_argument("negative global target kind");
        }
        std::copy(target.zeroPose.begin(),target.zeroPose.end(),key.values.begin());
        // Negative keys own the enabled byte, not the native gravity word's
        // upper reserved bytes, which remain owned by the positive participant.
        if(key.target==5) {
            if(!Integer(key.values[5],0,UINT32_MAX))throw std::invalid_argument("negative gravity target word");
            key.values[5]=std::uint32_t(key.values[5])&0xffu;
        }
        add(std::move(key));
    }
    const auto addModel = [&](unsigned slot, const plugins::PreparedModelKeyDeletion& candidate) {
        auto* model=app.ModelSlot(slot);const auto& r=*mdl::Mdl(model);
        const auto make=[&](int index,bool morph) {Key key;key.model=model;key.identity=morph?static_cast<const void*>(r.morphs):r.boneTable;key.target=index;key.morph=morph;return key;};
        for(const auto& target:candidate.BoneZeroTargets()) {
            if(target.bone>=r.boneCount||!target.zeroPose.writePose)throw std::invalid_argument("negative bone target");
            auto key=make(int(target.bone),false);
            std::copy(target.zeroPose.position.begin(),target.zeroPose.position.end(),key.values.begin());
            std::copy(target.zeroPose.rotation.begin(),target.zeroPose.rotation.end(),key.values.begin()+3);
            std::copy(target.zeroPose.scale.v.begin(),target.zeroPose.scale.v.end(),key.values.begin()+7);add(std::move(key));
        }
        for(const auto& target:candidate.MorphZeroTargets()) {
            if(target.morph>=r.morphCount)throw std::invalid_argument("negative morph target");
            auto key=make(int(target.morph),true);key.values[0]=target.zeroWeight;add(std::move(key));
        }
        if(const auto* display=candidate.DisplayZeroTarget()) {
            if(display->ik.size()!=r.ikChainCount||display->selectors.size()!=r.boneOrderCount)
                throw std::invalid_argument("negative display target extent");
            auto key=make(-1,false);key.values[0]=display->visible;add(std::move(key));
            for(unsigned i=0;i<r.ikChainCount;++i){auto value=make(-2-int(i),false);value.values[0]=display->ik[i];add(std::move(value));}
            for(unsigned i=0;i<r.boneOrderCount;++i){auto value=make(-1000000-int(i),false);value.values[0]=display->selectors[i].linkedModel;value.values[1]=display->selectors[i].linkedBone;add(std::move(value));}
        }
    };
    if (targets.model) addModel(targets.modelSlot, *targets.model);
    if (targets.models) for (const auto& model : *targets.models) addModel(model.slot, *model.candidate);
    if(targets.morphZeros) {
        if(targets.modelSlot>=kModelSlotCount||!app.ModelSlot(targets.modelSlot))
            throw std::invalid_argument("negative morph baseline model mismatch");
        auto* model=app.ModelSlot(targets.modelSlot);
        for(const auto& target:*targets.morphZeros) {
            const auto& record=*mdl::Mdl(model);
            if(target.morph>=record.morphCount)throw std::invalid_argument("negative morph baseline index");
            Key key{model,record.morphs,int(target.morph),0,true};
            key.values[0]=target.zeroWeight;
            add(std::move(key));
        }
    }
    return result;
}
bool SameGlobalTrack(const std::vector<Key>& a,const std::vector<Key>& b,int kind,const void* identity) noexcept {
    std::size_t i=0,j=0;
    for(;;) {
        while(i<a.size()&&(a[i].model||a[i].target!=kind||a[i].identity!=identity))++i;
        while(j<b.size()&&(b[j].model||b[j].target!=kind||b[j].identity!=identity))++j;
        if(i==a.size()||j==b.size())return i==a.size()&&j==b.size();
        if(!SameAuthoredKey(a[i],b[j]))return false;
        ++i;++j;
    }
}
std::vector<GlobalPosePublication> PrepareGlobalPoses(MMDApp* app,const std::vector<Key>& source,const std::vector<Key>& target,
    const std::vector<Key>& zeros,std::uint64_t& budget,bool preserveDrafts) {
    std::vector<GlobalPosePublication> result;
    if(app->CurrentFrame()>=0)return result;
    for(const auto* list:{&source,&target,&zeros})for(const auto& changed:*list) {
        if(changed.model || !Current(*app,changed) || (!TargetZero(zeros,changed)&&SameGlobalTrack(source,target,changed.target,changed.identity)))continue;
        if(std::any_of(result.begin(),result.end(),[&](const auto& pose){return pose.kind==changed.target&&pose.identity==changed.identity;}))continue;
        const int kind=changed.target,frame=app->CurrentFrame();
        const auto* pool=GlobalPool(app,kind);
        if(!pool)throw std::invalid_argument("negative history requires a native zero-frame baseline");
        const auto sourceZero=GlobalZero(app,kind);
        const auto* replacement=TargetZero(zeros,changed);
        const auto zero=replacement?replacement->values:sourceZero;
        if(!GlobalValid(zero,kind))throw std::invalid_argument("invalid negative history baseline");
        for(const auto& key:target)if(!key.model&&key.target==kind&&key.identity==changed.identity&&Current(*app,key)) {
            if(!GlobalValid(key.values,kind))throw std::invalid_argument("invalid negative history values");
        }
        Key zeroKey;zeroKey.values=zero;if(replacement)zeroKey.author=replacement->author;
        sampling::Result sampled;
        if(!sampling::Track(target,GlobalFamily(kind),frame,zeroKey,sampled,[&](const Key& key){
            return !key.model&&key.target==kind&&key.identity==changed.identity&&Current(*app,key);}))
            throw std::invalid_argument("invalid negative history author sample");
        auto after=sampled.values;
        if(!GlobalValid(after,kind))throw std::invalid_argument("invalid negative history sample");
        const auto before=GlobalPose(app,kind);
        if(preserveDrafts) {
            if(!GlobalValid(before,kind))throw std::invalid_argument("invalid negative movement current pose");
            Key sourceKey;sourceKey.values=sourceZero;sampling::Result registered;
            if(!sampling::Track(source,GlobalFamily(kind),frame,sourceKey,registered,[&](const Key& key){
                return !key.model&&key.target==kind&&key.identity==changed.identity&&Current(*app,key);}))
                throw std::invalid_argument("invalid negative movement source sample");
            // Compare at the precision of the live fields. Discrete lanes stay
            // integral so large parent/noise values cannot alias through float.
            auto expected=registered.values;
            for(unsigned i=0;i<expected.size();++i) {
                const bool floating=kind==2?i<8:kind==3?i<6:kind==4?i==1:kind==5?i<4:i<8;
                if(floating)expected[i]=float(expected[i]);
            }
            if(before!=expected)after=before;
        }
        if(2*sizeof(GlobalPosePublication)>budget)throw std::length_error("negative global pose budget");budget-=2*sizeof(GlobalPosePublication);
        result.push_back({app,kind,frame,changed.identity,pool,before,after,sourceZero});
    }
    return result;
}
struct PhysicsFlags {
    MMDApp* app;unsigned char* model;const void* table;unsigned char* flags;
    std::vector<std::pair<unsigned,std::uint8_t>> before;
    bool Current(bool forward)const noexcept {
        bool live=false;for(int slot=0;slot<255;++slot)live|=app->ModelSlot(slot)==model;
        if(!live)return false;const auto& record=*mdl::Mdl(model);
        if(record.boneTable!=table || record.bonePhysicsState!=flags)return false;
        for(const auto& item:before)if(item.first>=record.boneCount || flags[item.first]!=(forward?item.second:0))return false;
        return true;
    }
    void Publish(bool forward)const noexcept {for(const auto& item:before)flags[item.first]=forward?0:item.second;}
};
// Frozen native sources and owned pose drafts live only during preparation.
// Publication exchanges scale storage before writing local channels; it never
// calls a seek, solver, SetPose, or an allocating registration API.
struct FrozenPool {
    const void* pointer=nullptr;std::size_t count=0,width=0;
    std::vector<unsigned char> bytes;
    void Capture(const void* data,std::size_t capacity,std::size_t stride) {
        if(!data || !capacity)throw std::invalid_argument("negative pose baseline pool missing");
        if(capacity>(64ull*1024*1024)/stride)throw std::length_error("negative pose source budget");
        pointer=data;count=capacity;width=stride;
        const auto* begin=static_cast<const unsigned char*>(data);bytes.assign(begin,begin+capacity*stride);
    }
    bool Current(const void* data,std::size_t capacity)const noexcept {
        return data==pointer && capacity==count && !std::memcmp(data,bytes.data(),bytes.size());
    }
};
struct FrozenBoneTracks {
    const mdl::BoneKey* pool = nullptr;
    std::uint64_t identity = 0;
    std::size_t capacity = 0;
    std::vector<mdl::BoneKeySnapshot> keys;

    // Capture only the tracks sampled by the negative pose candidate. The
    // motion snapshot has already validated their links and ownership.
    void Capture(const mdl::ModelRecord& model, unsigned bone, std::uint64_t& budget) {
        pool = model.boneKeys;
        identity = mdl::BoneKeyPoolIdentity(pool);
        capacity = mdl::BoneKeyCapacity(model);
        for (unsigned slot = bone;; slot = pool[slot].next) {
            if (slot >= capacity || budget < 2 * sizeof(mdl::BoneKeySnapshot))
                throw std::length_error("negative bone source budget");
            budget -= 2 * sizeof(mdl::BoneKeySnapshot);
            keys.push_back({static_cast<int>(slot), pool[slot]});
            if (!pool[slot].next) break;
        }
    }
    bool Current(const mdl::ModelRecord& model) const noexcept {
        return model.boneKeys == pool && mdl::BoneKeyCapacity(model) == capacity &&
            mdl::BoneKeyPoolIdentity(pool) == identity &&
            std::all_of(keys.begin(), keys.end(), [&](const auto& row) {
                return std::memcmp(pool + row.keyIndex, &row.key, sizeof(row.key)) == 0;
            });
    }
};
struct ModelPosePublication {
    struct Channel {Key key;Values before,after;unsigned char dirty=0,targetDirty=0;bool needsZero=false;};
    MMDApp* app=nullptr;unsigned char* model=nullptr;
    mdl::BoneRecord* bones=nullptr;mdl::MorphRecord* morphs=nullptr;
    unsigned boneCount=0,morphCount=0;unsigned char* flags=nullptr;
    std::vector<Channel> channels;
    struct PhysicsChannel {
        unsigned index;
        unsigned next;
        unsigned char rigid, disabled, zeroMode, nextMode;
        int arm;
        std::array<float, 7> backup{};
        kfa::BoneSeekPhysics plan;

        bool Current(const mdl::ModelRecord& record) const noexcept {
            const auto& bone = record.boneTable[index];
            const auto& zero = record.boneKeys[index];
            if (bone.hasRigidBody != rigid || bone.physicsDisabled != disabled ||
                zero.physicsDisabled != zeroMode || zero.next != next ||
                (next && record.boneKeys[next].physicsDisabled != nextMode)) return false;
            return !plan.useWorkingPose || (arm == bone.rigidIdx &&
                !std::memcmp(backup.data(), bone.ikBackup, sizeof(backup)));
        }
    };
    int playbackPhysics = 0;
    const mdl::BoneKey* physicsKeys = nullptr;
    std::size_t physicsCapacity = 0;
    const mdl::RigidRecord* rigids = nullptr;
    unsigned rigidCount = 0;
    std::vector<PhysicsChannel> physicsChannels;
    std::vector<kfa::SeekRigidSource> rigidSources;
    std::vector<mdl::BoneOrderEntry> targetSelectors;
    FrozenBoneTracks boneTracks;
    FrozenPool morphPool,displayPool,orderPool,ikPool;
    std::vector<FrozenPool> displayNested;
    std::size_t orderCount=0,ikCount=0;
    bool displaySource=false;
    std::vector<std::pair<mdl::BoneType,int>> metadata;
    bone_scale::Values beforeScales,afterScales;
    std::unique_ptr<bone_scale::PoseStorageLease> lease;
    std::unique_ptr<bone_scale::AuthoringRestore> scaleGuard;
    std::unique_ptr<bone_curve::AuthoringRestore> curveGuard;
    morph_curve::AuthoredLayers layers;
    bool hasBones=false,hasMorphs=false,zeroBones=false,zeroMorphs=false,zeroDisplay=false;
    bool PrepareZeroPhysics(unsigned index, const plugins::PreparedModelKeyDeletion* targets,
        std::uint64_t& budget) {
        const auto& record = *mdl::Mdl(model);
        const auto& bone = bones[index];
        if (!bone.hasRigidBody || app->PlaybackPhysicsMode() < 2 ||
            (unsigned(bone.type) > unsigned(mdl::BoneType::Effector) && bone.type != mdl::BoneType::FixedAxis)) return false;
        physicsKeys = record.boneKeys;
        physicsCapacity = mdl::BoneKeyCapacity(record);
        if (!physicsKeys || index >= physicsCapacity) throw std::invalid_argument("missing rigid bone zero key");
        const auto& zero = physicsKeys[index];
        if (zero.frame || zero.next >= physicsCapacity) throw std::invalid_argument("invalid rigid bone zero track");
        const unsigned char nextMode = zero.next ? physicsKeys[zero.next].physicsDisabled : 0;
        auto targetZero = zero;
        mdl::BoneKey targetNext{};
        targetNext.physicsDisabled = nextMode;
        if (targets) {
            const auto& rows = targets->BoneZeroTargets();
            const auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& row) { return row.bone == index; });
            if (it != rows.end()) {
                targetZero.physicsDisabled = it->zeroPhysics;
                targetNext.physicsDisabled = it->nextDisablesPhysics;
            }
        }
        playbackPhysics = app->PlaybackPhysicsMode();
        const auto plan = kfa::PlanBoneSeekPhysics(bone, targetZero, &targetNext, true, playbackPhysics);
        rigids = record.rigidTable; rigidCount = record.rigidCount;
        const auto charge = [&](std::uint64_t size) {
            if (size > budget) throw std::length_error("negative rigid pose budget");
            budget -= size;
        };
        charge(2 * sizeof(PhysicsChannel));
        PhysicsChannel channel{index,zero.next,bone.hasRigidBody,bone.physicsDisabled,zero.physicsDisabled,
            nextMode,bone.rigidIdx,{},plan};
        if (plan.useWorkingPose) std::memcpy(channel.backup.data(), bone.ikBackup, sizeof(channel.backup));
        physicsChannels.push_back(channel);
        if (plan.mode != bone.physicsDisabled && rigidCount && rigidSources.empty()) {
            if (!rigids) throw std::invalid_argument("missing rigid body table");
            charge(std::uint64_t(rigidCount) * sizeof(kfa::SeekRigidSource));
            rigidSources.reserve(rigidCount);
            for (unsigned i = 0; i < rigidCount; ++i) {
                const auto& rigid = rigids[i];
                auto* body = static_cast<btRigidBody*>(rigid.body);
                rigidSources.push_back({i,body,rigid.boneIndex,body ? body->getCollisionFlags() : 0,
                    rigid.mode,rigid.staticFlag,rigid.kinematicFlag});
            }
        }
        return plan.useWorkingPose;
    }
    bool IsCurrent()const noexcept {
        for(const auto& c:channels)if(!Current(*app,c.key))return false;
        const auto& r=*mdl::Mdl(model);
        if(r.boneTable!=bones || r.morphs!=morphs || r.boneCount!=boneCount || r.morphCount!=morphCount)return false;
        if (!physicsChannels.empty()) {
            if (app->PlaybackPhysicsMode() != playbackPhysics || r.rigidTable != rigids ||
                r.rigidCount != rigidCount || r.boneKeys != physicsKeys ||
                mdl::BoneKeyCapacity(r) != physicsCapacity) return false;
            for (const auto& channel : physicsChannels) if (!channel.Current(r)) return false;
            for (const auto& source : rigidSources) if (!source.IsCurrent(rigids[source.slot])) return false;
        }
        if(hasBones) {
            if(r.bonePhysicsState!=flags || !lease->IsCurrent() || !bone_scale::PoseValuesEqual(model,beforeScales))return false;
            if(zeroBones && (!boneTracks.Current(r) || !scaleGuard->IsCurrent() || !curveGuard->IsCurrent()))return false;
        }
        if(hasBones || displaySource)for(unsigned i=0;i<boneCount;++i)if(r.boneTable[i].type!=metadata[i].first || r.boneTable[i].slotIndex!=metadata[i].second)return false;
        if(displaySource) {
            if(r.boneOrderCount!=orderCount || r.ikChainCount!=ikCount || !displayPool.Current(r.displayKeys,mdl::KeyPoolCapacity(r.displayKeys)) ||
                (orderCount && !orderPool.Current(r.boneOrderTable,orderCount)) || (ikCount && !ikPool.Current(r.ikChains,ikCount)))return false;
            for(const auto& nested:displayNested)if(!nested.Current(nested.pointer,nested.count))return false;
        }
        if(zeroMorphs) {
            if(!morphPool.Current(r.morphKeys,mdl::MorphKeyCapacity(r)))return false;
            try {if(!morph_curve::LayersUnchanged(model,layers))return false;}catch(...){return false;}
        }
        for(const auto& c:channels) {
            if(Pose(model,c.key.target,c.key.morph)!=c.before)return false;
            if(!c.key.morph && c.key.target>=0 && flags && flags[c.key.target]!=c.dirty)return false;
        }
        return true;
    }
    void Publish()noexcept {
        for (const auto& channel : physicsChannels) {
            kfa::ApplyBoneSeekPhysics(model, int(channel.index), bones[channel.index], channel.plan);
            if (channel.plan.mode != channel.disabled || channel.plan.rearm) app->PhysicsResetPending() = 1;
        }
        if(hasBones)bone_scale::ExchangePoseValues(model,afterScales);
        auto& r=*mdl::Mdl(model);
        // Native negative seek first samples registered frame zero, then
        // overlays negative parent references. Preserve that window baseline.
        if(!targetSelectors.empty())std::copy(targetSelectors.begin(),targetSelectors.end(),mdl::BoneOrder(model));
        for(const auto& c:channels) {
            if(c.key.morph)r.morphs[c.key.target].value=float(c.after[0]);
            else if(c.key.target<0)Apply(model,c.key.target,false,c.after);
            else {
                auto& b=r.boneTable[c.key.target];
                std::copy_n(c.after.begin(),3,b.trans);
                std::copy_n(c.after.begin()+3,4,b.rotQuat);
            }
        }
    }
};
bool SameModelTrack(const std::vector<Key>& a,const std::vector<Key>& b,const Key& changed) {
    const auto matches=[&](const Key& k){return k.model==changed.model && k.identity==changed.identity && k.target==changed.target && k.morph==changed.morph;};
    std::size_t n=0,m=0;
    for(const auto& k:a)if(matches(k)) {
        ++n;
        const auto found=std::find_if(b.begin(),b.end(),[&](const Key& other){return matches(other)&&other.frame==k.frame;});
        if(found==b.end() || !SameAuthoredKey(*found,k))return false;
    }
    for(const auto& k:b)if(matches(k))++m;
    return n==m;
}
std::vector<ModelPosePublication> PrepareModelPoses(MMDApp* app,const std::vector<Key>& source,
    const std::vector<Key>& target,const PhysicsFlags* physics,bool forward,const std::vector<Key>& zeros,std::uint64_t& budget,
    const DeletionTargets* deletionTargets,bool preserveDrafts) {
    std::vector<ModelPosePublication> result;
    const auto charge=[&](std::uint64_t bytes){if(bytes>budget)throw std::length_error("negative pose transaction budget");budget-=bytes;};
    const auto chargeCopies=[&](std::uint64_t bytes,unsigned copies){if(bytes>budget/copies)throw std::length_error("negative pose source copies budget");charge(bytes*copies);};
    if(app->CurrentFrame()>=0)return result;
    for(const auto* list:{&source,&target,&zeros})for(const auto& changed:*list) {
        if(!changed.model || (!TargetZero(zeros,changed)&&SameModelTrack(source,target,changed)))continue;
        if(!Current(*app,changed))throw std::invalid_argument("negative target model is absent");
        auto pose=std::find_if(result.begin(),result.end(),[&](const auto& p){return p.model==changed.model;});
        if(pose==result.end()) {
            charge(2*sizeof(ModelPosePublication));
            result.emplace_back();pose=std::prev(result.end());pose->app=app;pose->model=changed.model;
            const auto& r=*mdl::Mdl(changed.model);pose->bones=r.boneTable;pose->morphs=r.morphs;
            pose->boneCount=r.boneCount;pose->morphCount=r.morphCount;pose->flags=r.bonePhysicsState;
        }
        if(std::any_of(pose->channels.begin(),pose->channels.end(),[&](const auto& c){return c.key.target==changed.target&&c.key.morph==changed.morph;}))continue;
        ModelPosePublication::Channel c;c.key=changed;c.before=Pose(changed.model,changed.target,changed.morph);
        if(preserveDrafts && changed.target>=0 && !Valid(c.before,changed.morph))
            throw std::invalid_argument("invalid negative movement current model pose");
        c.after=c.before;c.dirty=!changed.morph && changed.target>=0 && pose->flags?pose->flags[changed.target]:0;
        charge(2*sizeof(ModelPosePublication::Channel));
        pose->channels.push_back(std::move(c));
        pose->hasBones|=!changed.morph&&changed.target>=0;pose->hasMorphs|=changed.morph;
    }
    for(auto& p:result) {
        const auto& r=*mdl::Mdl(p.model);
        const plugins::PreparedModelKeyDeletion* nativeTargets = nullptr;
        const auto copySelectors = [&](const plugins::PreparedModelKeyDeletion* model) {
            if (!model || model->ModelObject() != p.model) return;
            nativeTargets = model;
            if (const auto* display = model->DisplayZeroTarget()) {
                chargeCopies(display->selectors.size()*sizeof(mdl::BoneOrderEntry),2);
                p.targetSelectors=display->selectors;
            }
        };
        if (deletionTargets) {
            copySelectors(deletionTargets->model);
            if (deletionTargets->models) for (const auto& model : *deletionTargets->models) copySelectors(model.candidate);
        }
        std::unique_ptr<BoneMotionSnapshot> bones;
        std::unique_ptr<morph_curve::SamplingState> morphs;
        for(auto& c:p.channels) {
            c.targetDirty=c.dirty;
            if(!c.key.morph && c.key.target>=0 && physics && physics->model==p.model)for(const auto& flag:physics->before)
                if(flag.first==unsigned(c.key.target)){c.targetDirty=forward?0:flag.second;break;}
            const auto keyAtOrAfter=std::any_of(target.begin(),target.end(),[&](const Key& k){
                return k.model==p.model&&k.identity==c.key.identity&&k.target==c.key.target&&k.morph==c.key.morph&&k.frame>=app->CurrentFrame();});
            const auto anyKey=std::any_of(target.begin(),target.end(),[&](const Key& k){
                return k.model==p.model&&k.identity==c.key.identity&&k.target==c.key.target&&k.morph==c.key.morph;});
            c.needsZero=c.key.target<0?!anyKey:!keyAtOrAfter;
            if(c.key.morph)p.zeroMorphs|=c.needsZero||preserveDrafts||(deletionTargets&&deletionTargets->preserveMorphDrafts);
            else if(c.key.target<0)p.zeroDisplay|=c.needsZero||preserveDrafts;
            // A prepared native zero already owns and validates its source.
            else p.zeroBones|=c.needsZero&&!c.targetDirty&&!TargetZero(zeros,c.key);
        }
        if(p.hasBones) {
            // Charge owned pose maps conservatively before allocating their nodes.
            charge(std::uint64_t(r.boneCount)*384+sizeof(ModelPosePublication));
            p.lease=bone_scale::PoseStorageLease::Prepare(p.model);
            charge(p.lease->RetainedBytes());
            p.beforeScales=bone_scale::PoseValues(p.model);p.afterScales=p.beforeScales;
            for(unsigned i=0;i<r.boneCount;++i)p.metadata.emplace_back(r.boneTable[i].type,r.boneTable[i].slotIndex);
        }
        std::unique_ptr<bone_curve::AuthoringState> zeroCurves;
        std::optional<bone_scale::AuthoringState> zeroScale;
        if(p.zeroBones) {
            bones=BoneMotionSnapshot::Capture(p.model,budget);charge(bones->RetainedBytes());
            for (const auto& c : p.channels)
                if (!c.key.morph && c.key.target >= 0 && c.needsZero && !c.targetDirty && !TargetZero(zeros,c.key))
                    p.boneTracks.Capture(r, static_cast<unsigned>(c.key.target), budget);
            zeroScale=bone_scale::AuthoringState::Capture(p.model);chargeCopies(zeroScale->RetainedBytes(),3);
            p.scaleGuard=bone_scale::AuthoringRestore::Prepare(p.model,*zeroScale,mdl::BoneKeyCapacity(r));
            zeroCurves=bone_curve::AuthoringState::Capture(p.model);chargeCopies(zeroCurves->RetainedBytes(),3);
            p.curveGuard=bone_curve::AuthoringRestore::Prepare(p.model,*zeroCurves);
        }
        if(p.zeroMorphs) {
            charge(std::uint64_t(mdl::MorphKeyCapacity(r))*sizeof(mdl::MorphKey));
            p.morphPool.Capture(r.morphKeys,mdl::MorphKeyCapacity(r),sizeof(mdl::MorphKey));
            morphs=morph_curve::SamplingState::Capture(p.model,budget);charge(morphs->RetainedBytes());
            std::string error;if(!morph_curve::CaptureLayers(p.model,p.layers,error))throw std::invalid_argument(error);
            charge(p.layers.RetainedBytes());
        }
        std::unique_ptr<DisplayMotionSnapshot> display;
        const auto ensureDisplay=[&]() {
            if(display)return;
            display=DisplayMotionSnapshot::Capture(p.model,budget);charge(display->RetainedBytes());
            p.displaySource=true;p.orderCount=r.boneOrderCount;p.ikCount=r.ikChainCount;
            charge(std::uint64_t(mdl::KeyPoolCapacity(r.displayKeys))*sizeof(mdl::DisplayKey));
            p.displayPool.Capture(r.displayKeys,mdl::KeyPoolCapacity(r.displayKeys),sizeof(mdl::DisplayKey));
            if(p.metadata.empty()){charge(std::uint64_t(r.boneCount)*2*sizeof(p.metadata[0]));for(unsigned i=0;i<r.boneCount;++i)p.metadata.emplace_back(r.boneTable[i].type,r.boneTable[i].slotIndex);}
            if(p.orderCount){charge(p.orderCount*sizeof(mdl::BoneOrderEntry));p.orderPool.Capture(r.boneOrderTable,p.orderCount,sizeof(mdl::BoneOrderEntry));}
            if(p.ikCount){charge(p.ikCount*sizeof(mdl::IkChain));p.ikPool.Capture(r.ikChains,p.ikCount,sizeof(mdl::IkChain));}
            // Capture validated reachable payloads; unused native slots may have
            // no nested allocation. The shallow frozen pool guards each pointer.
            // Nested buffers remain owned by this unchanged native display pool
            // under the shared-history mutation gate. These are equality checks,
            // not independent lifetime leases for arbitrary external writes.
            unsigned index=0;
            do {
                const auto& k=r.displayKeys[index];
                if(p.orderCount){charge(p.orderCount*sizeof(mdl::BoneReference));charge(2*sizeof(FrozenPool));p.displayNested.emplace_back();p.displayNested.back().Capture(k.selectorStates,p.orderCount,sizeof(mdl::BoneReference));}
                if(p.ikCount){charge(p.ikCount);charge(2*sizeof(FrozenPool));p.displayNested.emplace_back();p.displayNested.back().Capture(k.ikStates,p.ikCount,1);}
                index=k.next;
            }while(index);
        };
        if(p.zeroDisplay||!p.targetSelectors.empty())ensureDisplay();
        for(auto& c:p.channels) {
            // Keep unregistered drafts unless this transaction clears their flag.
            if(!c.key.morph && c.key.target>=0 && c.targetDirty)continue;
            Values zero{};
            const auto* replacement=TargetZero(zeros,c.key);
            const bool workingZero = !c.key.morph && c.key.target >= 0 &&
                p.PrepareZeroPhysics(unsigned(c.key.target), nativeTargets, budget);
            if(c.needsZero && replacement)zero=replacement->values;
            else if(c.needsZero && c.key.morph) {
                float value=0;if(!morphs->Sample(c.key.target,0,value))throw std::invalid_argument("negative morph baseline sample");zero[0]=value;
            } else if(c.needsZero && c.key.target<0) {
                if(c.key.target<=-1000000) {
                    DisplaySelectorSample value;
                    if(display->SampleSelector(-1000000-c.key.target,0,value)!=DisplayMotionStatus::Ok)throw std::invalid_argument("negative selector baseline");
                    zero[0]=value.modelIndex;zero[1]=value.boneIndex;
                } else {
                    std::uint8_t value=0;
                    const auto status=c.key.target==-1?display->SampleVisibility(0,value):display->SampleIk(-2-c.key.target,0,value);
                    if(status!=DisplayMotionStatus::Ok)throw std::invalid_argument("negative display baseline");zero[0]=value;
                }
            } else if (c.needsZero && workingZero) {
                plugins::BoneEvaluationView view;
                view.context = r.boneKeys; view.keyCapacity = mdl::BoneKeyCapacity(r);
                view.key = [](const void* pool, std::uint32_t slot) noexcept {
                    return static_cast<const mdl::BoneKey*>(pool) + slot;
                };
                view.scale = &*zeroScale; view.curves = zeroCurves.get();
                if (r.boneTable[c.key.target].slotIndex >= 0) ensureDisplay();
                view.selectors = static_cast<const mdl::BoneOrderEntry*>(r.boneOrderTable);
                view.selectorCount = r.boneOrderCount;
                plugins::BoneEvaluationSample value;
                if (plugins::SampleBoneEvaluation(r.boneTable[c.key.target], unsigned(c.key.target), r.boneCount,
                        p.playbackPhysics, 0, view, value, &view) != MMS_OK)
                    throw std::invalid_argument("invalid negative bone working pose");
                std::copy(value.position.begin(),value.position.end(),zero.begin());
                std::copy(value.rotation.begin(),value.rotation.end(),zero.begin()+3);
                std::copy(value.scale.v.begin(),value.scale.v.end(),zero.begin()+7);
            } else if(c.needsZero) {
                BoneMotionSample value;
                auto status=bones->SampleChannels(c.key.target,0,value);
                if(status==BoneMotionStatus::ExternalParent || status==BoneMotionStatus::UnsupportedBone) {
                    ensureDisplay();status=bones->PrepareKinematicChannels(c.key.target,0,*display,value);
                }
                if(status!=BoneMotionStatus::Ok)throw std::invalid_argument("negative registered bone baseline");
                std::copy(value.position.begin(),value.position.end(),zero.begin());
                std::copy(value.rotation.begin(),value.rotation.end(),zero.begin()+3);
                std::copy(value.scale.v.begin(),value.scale.v.end(),zero.begin()+7);
            }
            const auto matches=[&](const Key& k){return k.model==p.model&&k.identity==c.key.identity&&k.target==c.key.target&&k.morph==c.key.morph;};
            if((preserveDrafts && (c.key.morph || c.key.target<0)) ||
                (c.key.morph && deletionTargets && deletionTargets->preserveMorphDrafts)) {
                Values sourceZero{},registered{};
                if(c.key.morph) {
                    float value=0;if(!morphs->Sample(c.key.target,0,value))throw std::invalid_argument("negative movement morph source baseline");
                    Key sourceKey;sourceKey.values[0]=value;sampling::Result sampled;
                    if(!sampling::Track(source,sampling::Family::Morph,app->CurrentFrame(),sourceKey,sampled,matches))
                        throw std::invalid_argument("negative movement morph source sample");
                    registered[0]=float(sampled.values[0]);
                } else {
                    if(c.key.target<=-1000000) {
                        DisplaySelectorSample value;
                        if(display->SampleSelector(-1000000-c.key.target,0,value)!=DisplayMotionStatus::Ok)
                            throw std::invalid_argument("negative movement selector source baseline");
                        sourceZero[0]=value.modelIndex;sourceZero[1]=value.boneIndex;
                    } else {
                        std::uint8_t value=0;
                        const auto status=c.key.target==-1?display->SampleVisibility(0,value):display->SampleIk(-2-c.key.target,0,value);
                        if(status!=DisplayMotionStatus::Ok)throw std::invalid_argument("negative movement display source baseline");
                        sourceZero[0]=value;
                    }
                    registered=sampling::Step(source,app->CurrentFrame(),sourceZero,matches);
                }
                // Movement preserves current edits; deletion retains its own
                // reevaluation semantics. Replay compares the current source,
                // never a draft captured at the original mouse press.
                if(c.before!=registered)continue;
            }
            if(c.key.target<0)c.after=sampling::Step(target,app->CurrentFrame(),zero,matches);
            else {
                Key zeroKey;zeroKey.values=zero;if(replacement)zeroKey.author=replacement->author;
                sampling::Result sampled;
                if(!sampling::Track(target,c.key.morph?sampling::Family::Morph:sampling::Family::Bone,
                    app->CurrentFrame(),zeroKey,sampled,matches))throw std::invalid_argument("invalid negative model author sample");
                c.after=sampled.values;
            }
            if(c.key.target>=0 && !Valid(c.after,c.key.morph))throw std::invalid_argument("invalid prepared negative model pose");
            if(!c.key.morph && c.key.target>=0) {
                bone_scale::Matrix scale;std::copy_n(c.after.begin()+7,9,scale.v.begin());
                if(!bone_scale::Valid(scale))throw std::invalid_argument("invalid prepared negative scale");
                if(scale==bone_scale::Matrix{})p.afterScales.erase(c.key.target);else p.afterScales[c.key.target]=scale;
            }
        }
    }
    return result;
}
class NegativeChange final:public SelectedDeletion {
    MMDApp* app_;std::shared_ptr<const char> lifetime_;
    std::vector<Key> before_,after_;
    std::shared_ptr<PhysicsFlags> flags_;
    bool environmentTimelineMove_ = false;
    bool publishKeys_=true, retiming_=false, canCreate_=false, globalRange_=false, validatePoseParents_=false, authorOnly_=false;
    struct CameraRegistration { int frame; Values before, after; };
    std::unique_ptr<CameraRegistration> cameraRegistration_;
public:
    struct MoveOwner {
        unsigned kind,slot;const void* object;
        std::shared_ptr<plugins::RetainedSceneObject> owner;
        const mdl::BoneRecord* bones=nullptr;unsigned boneCount=0;
        bool Current(const MMDApp& app)const noexcept {
            const void* live=kind==MMS_OBJECT_MODEL?static_cast<const void*>(app.ModelSlot(slot)):
                static_cast<const void*>(app.AccessorySlot(slot));
            if(!owner||!owner->Present()||live!=object||!plugins::SceneObjectPresent(object,owner->Id()))return false;
            return kind!=MMS_OBJECT_MODEL || (mdl::Mdl(app.ModelSlot(slot))->boneTable==bones&&mdl::Mdl(app.ModelSlot(slot))->boneCount==boneCount);
        }
    };
    static MoveOwner RetainMoveOwner(MMDApp& app,unsigned kind,unsigned slot) {
        const void* object=kind==MMS_OBJECT_MODEL?static_cast<const void*>(app.ModelSlot(slot)):
            static_cast<const void*>(app.AccessorySlot(slot));
        MoveOwner value{kind,slot,object,plugins::RetainSceneObject(app,kind,slot)};
        if(kind==MMS_OBJECT_MODEL){const auto& model=*mdl::Mdl(app.ModelSlot(slot));value.bones=model.boneTable;value.boneCount=model.boneCount;}
        return value;
    }
private:
    std::vector<MoveOwner> moveOwners_;
    struct InitialTimeline {
        bool enabled=false,camera=false;unsigned slot=0;unsigned char* model=nullptr;
        bool Matches(MMDApp& app)const noexcept {
            return !enabled || ((app.CameraMode()!=0)==camera &&
                (camera || (app.SelectedModelSlot()==slot && app.SelectedModel()==model)));
        }
    } initialTimeline_;
    struct Prepared final:PreparedSelectedChange {
        // Identity of one live key at preparation time. Values are authored
        // data and stay in the key vectors; only the transient selection is
        // part of this snapshot.
        struct SelectionStamp {
            unsigned char* model;const void* identity;int target,frame;bool morph,selected,current;
            bool Matches(const Key& key)const noexcept {
                return model==key.model && identity==key.identity && target==key.target && frame==key.frame && morph==key.morph;
            }
        };
        MMDApp* app;std::shared_ptr<const char> lifetime;int frame=0;
        std::uint64_t generation=0;std::vector<Key> keys;InitialTimeline timeline;
        bool statePresent=false,publishKeys=true,consumed=false;
        decltype(states)::node_type newState;
        std::shared_ptr<PhysicsFlags> flags;bool forward=true;
        std::vector<GlobalPosePublication> poses;
        std::vector<ModelPosePublication> modelPoses;
        std::vector<MoveOwner> moveOwners;
        struct PoseParent {MoveOwner owner;std::uint64_t generation;};
        std::vector<PoseParent> poseParents;
        void VisitRetainedOwners(void* context,SelectedOwnerVisitor visit)const override {
            for(const auto& owner:moveOwners)visit(context,owner.owner);
            for(const auto& parent:poseParents)visit(context,parent.owner.owner);
        }
        MmsResult CapturePoseParents(std::uint64_t& budget) {
            std::array<bool,kModelSlotCount> needed{};
            const auto parent=[&](double model,double bone) {
                if(model==-1)return;
                if(!Integer(model,0,kModelSlotCount-1)||!Integer(bone,0,frame_limits::maximum)||!app->ModelSlot(unsigned(model)))
                    throw std::invalid_argument("negative move pose parent model");
                const auto& record=*mdl::Mdl(app->ModelSlot(unsigned(model)));
                if(!record.boneTable||bone>=record.boneCount)throw std::invalid_argument("negative move pose parent bone");
                needed[unsigned(model)]=true;
            };
            for(const auto& pose:poses) {
                const int lane=pose.kind==2?9:pose.kind>=1000?10:-1;
                if(lane>=0)for(const auto* value:{&pose.before,&pose.after,&pose.zero})parent((*value)[lane],(*value)[lane+1]);
            }
            for(const auto& pose:modelPoses) {
                for(const auto& channel:pose.channels)if(!channel.key.morph&&channel.key.target<=-1000000) {
                    parent(channel.before[0],channel.before[1]);parent(channel.after[0],channel.after[1]);
                }
                for(const auto& selector:pose.targetSelectors)parent(selector.linkedModel,selector.linkedBone);
            }
            const auto count=std::count(needed.begin(),needed.end(),true);
            if(std::uint64_t(count)>budget/sizeof(PoseParent))return MMS_E_MEMORY;
            budget-=std::uint64_t(count)*sizeof(PoseParent);poseParents.reserve(count);
            if(poseParents.capacity()>std::size_t(count)) {
                const auto extra=(poseParents.capacity()-count)*sizeof(PoseParent);
                if(extra>budget)return MMS_E_MEMORY;budget-=extra;
            }
            for(unsigned slot=0;slot<needed.size();++slot)if(needed[slot]) {
                std::uint64_t bytes=0;
                if(const auto result=plugins::MeasureGlobalDeletionParentPreparation(*app,slot,bytes))return result;
                if(bytes>budget)return MMS_E_MEMORY;budget-=bytes;
                MmsObjectRef identity{};
                if(!plugins::FindSceneObjectIdentity(app->ModelSlot(slot),identity))return MMS_E_NOT_READY;
                poseParents.push_back({RetainMoveOwner(*app,MMS_OBJECT_MODEL,slot),identity.generation});
            }
            return MMS_OK;
        }
        // Live key order captured in preparation. Publication swaps the prepared
        // keys without allocating, so the merge of surviving live selection is
        // computed in preparation and validated against this stamp.
        std::vector<SelectionStamp> selection;
        bool IsCurrent()const noexcept override {
            for(const auto& owner:moveOwners)if(!owner.Current(*app))return false;
            for(const auto& parent:poseParents) {
                MmsObjectRef identity{};
                if(!parent.owner.Current(*app)||!plugins::FindSceneObjectIdentity(parent.owner.object,identity)||identity.generation!=parent.generation)return false;
            }
            const auto found=states.find(app);
            if(consumed || !timeline.Matches(*app) || app->CurrentFrame()!=frame || (flags && !flags->Current(forward)))return false;
            if(statePresent?(found==states.end() || found->second.lifetime!=lifetime || found->second.keysGeneration!=generation):found!=states.end())return false;
            static const std::vector<Key> empty;
            const auto& live=statePresent?found->second.keys:empty;
            if(live.size()!=selection.size())return false;
            for(std::size_t i=0;i<selection.size();++i) {
                const auto& stamp=selection[i];const auto& key=live[i];
                if(!stamp.Matches(key) || stamp.selected!=key.selected || stamp.current!=Current(*app,key))return false;
            }
            return SameDormantKeys(*app,live,keys) &&
                std::all_of(poses.begin(),poses.end(),[](const auto& pose){return pose.IsCurrent();}) &&
                std::all_of(modelPoses.begin(),modelPoses.end(),[](const auto& pose){return pose.IsCurrent();});
        }
        void Publish()noexcept override {
            if(publishKeys) {
                if(!statePresent&&!states.insert(std::move(newState)).inserted)std::terminate();
                auto& state=states.find(app)->second;state.keys.swap(keys);++state.keysGeneration;
            }
            if(flags)flags->Publish(forward);
            for(const auto& pose:poses)pose.Publish();
            for(auto& pose:modelPoses)pose.Publish();
            consumed=true;
        }
    };
    static bool Measure(std::size_t count,std::size_t width,std::uint64_t& bytes)noexcept {
        if(count>std::numeric_limits<std::uint64_t>::max()/width)return false;
        bytes=std::uint64_t(count)*width;return true;
    }
    // Shared body of the initial commit and history replay. Initial publication
    // keeps the planned after-state selection. Replay copies the target keys and
    // keeps the live selection of keys that still exist; restored keys keep the
    // selection recorded by the snapshot.
    MmsResult PrepareCandidate(bool forward,bool initial,std::unique_ptr<PreparedSelectedChange>& out,
        const DeletionTargets* targets=nullptr,std::uint64_t* remaining=nullptr) {
        out.reset();const auto found=states.find(app_);
        static const std::vector<Key> empty;
        const auto& live=found==states.end()?empty:found->second.keys;
        const bool creating=canCreate_&&forward&&found==states.end();
        if((initial && !initialTimeline_.Matches(*app_)) ||
            (lifetime_?(!creating&&(found==states.end() || found->second.lifetime!=lifetime_)):!live.empty()) ||
            (!SameKeys(live,forward?before_:after_) || (flags_ && !flags_->Current(forward))))return MMS_E_STALE;
        if(publishKeys_&&found!=states.end()&&found->second.keysGeneration==UINT64_MAX)return MMS_E_NOT_READY;
        if(!SameDormantKeys(*app_,before_,after_))return MMS_E_STALE;
        if(retiming_&&initial)for(std::size_t i=0;i<live.size();++i)
            if(live[i].selected!=before_[i].selected)return MMS_E_STALE;
        const auto* history=plugins::BoundNativePoseHistory(app_);
        const auto limit=history?history->MaxBytes():256ull*1024*1024;
        const auto retained=RetainedBytes();
        if(retained>limit)return MMS_E_MEMORY;
        // The selection snapshot and the target copy share the transient budget
        // already granted to pose preparation. RetainedBytes stays the record
        // charge; these candidates are transient and never enter it.
        std::uint64_t budget=std::min<std::uint64_t>(64ull*1024*1024,limit-retained);
        if(remaining)budget=std::min(budget,*remaining);
        const auto granted=budget;
        const auto charge=[&](std::uint64_t bytes){if(bytes>budget)return false;budget-=bytes;return true;};
        if(!charge(sizeof(Prepared)))return MMS_E_MEMORY;
        auto next=std::make_unique<Prepared>();next->app=app_;next->lifetime=lifetime_;next->frame=app_->CurrentFrame();
        next->statePresent=found!=states.end();next->publishKeys=publishKeys_;
        if(next->statePresent){next->lifetime=found->second.lifetime;next->generation=found->second.keysGeneration;}
        if(creating) {
            if(!charge(sizeof(State)+4*sizeof(void*)))return MMS_E_MEMORY;
            decltype(states) staged;
            auto& state=staged.try_emplace(app_).first->second;
            state.lifetime=lifetime_;
            next->newState=staged.extract(app_);
        }
        if(!charge(moveOwners_.size()*sizeof(moveOwners_[0])))return MMS_E_MEMORY;
        for(const auto& owner:moveOwners_)if(!owner.Current(*app_))return MMS_E_STALE;
        next->moveOwners=moveOwners_;
        next->flags=flags_;next->forward=forward;
        if(initial)next->timeline=initialTimeline_;
        const auto& target=forward?after_:before_;
        std::uint64_t bytes=0;
        if(!Measure(target.size(),sizeof(Key),bytes) || !charge(bytes))return MMS_E_MEMORY;
        next->keys=target;
        if(next->keys.capacity()>target.size() &&
            (!Measure(next->keys.capacity()-target.size(),sizeof(Key),bytes) || !charge(bytes)))return MMS_E_MEMORY;
        if(!Measure(live.size(),sizeof(Prepared::SelectionStamp),bytes) || !charge(bytes))return MMS_E_MEMORY;
        next->selection.reserve(live.size());
        if(next->selection.capacity()>live.size() &&
            (!Measure(next->selection.capacity()-live.size(),sizeof(Prepared::SelectionStamp),bytes) || !charge(bytes)))return MMS_E_MEMORY;
        for(const auto& key:live)next->selection.push_back({key.model,key.identity,key.target,key.frame,key.morph,key.selected,Current(*app_,key)});
        if((!initial&&retiming_)||authorOnly_) {
            // Retiming and author-only replacement preserve row order. Carry
            // the current selection by index; authors do not own UI marks.
            if(next->keys.size()!=live.size())return MMS_E_STALE;
            for(std::size_t i=0;i<live.size();++i)next->keys[i].selected=live[i].selected;
        }
        if(!initial&&!retiming_&&!authorOnly_)for(auto& key:next->keys) {
            if (environmentTimelineMove_ && key.selected && !key.model &&
                ((key.identity == app_ && key.target >= int(Global::Camera) && key.target <= int(Global::Gravity)) ||
                 SignedAccessorySlot(*app_, key) >= 0)) continue;
            const auto match=std::find_if(next->selection.begin(),next->selection.end(),
                [&](const Prepared::SelectionStamp& stamp){return stamp.Matches(key);});
            if(match!=next->selection.end())key.selected=match->selected;
        }
        std::vector<Key> zeros;if(targets&&app_->CurrentFrame()<0)zeros=CaptureDeletionZeros(*app_,*targets,budget);
        next->poses=PrepareGlobalPoses(app_,live,next->keys,zeros,budget,retiming_||globalRange_);
        if (cameraRegistration_ && next->frame == cameraRegistration_->frame) {
            constexpr auto camera = int(Global::Camera);
            const auto& registration = *cameraRegistration_;
            const auto& expected = forward ? registration.before : registration.after;
            const auto& desired = forward ? registration.after : registration.before;
            const auto current = GlobalPose(app_, camera);
            if (initial && current != expected) return MMS_E_STALE;
            // At its own frame the registration owns the captured draft.
            // Elsewhere, or after an independent draft, keep normal sampling.
            if (current == expected) {
                const auto pose = std::find_if(next->poses.begin(), next->poses.end(),
                    [=](const auto& entry) { return entry.kind == camera && entry.identity == app_; });
                if (pose != next->poses.end()) pose->after = desired;
                else {
                    if (!GlobalPool(app_, camera)) return MMS_E_NOT_READY;
                    if (!charge(2 * sizeof(GlobalPosePublication))) return MMS_E_MEMORY;
                    next->poses.push_back({app_, camera, next->frame, app_, GlobalPool(app_, camera),
                        current, desired, GlobalZero(app_, camera)});
                }
            }
        }
        next->modelPoses=PrepareModelPoses(app_,live,next->keys,flags_.get(),forward,zeros,budget,targets,retiming_);
        if(retiming_||validatePoseParents_)if(const auto result=next->CapturePoseParents(budget))return result;
        if(!next->IsCurrent())return MMS_E_STALE;
        if(remaining)*remaining-=granted-budget;
        out=std::move(next);return MMS_OK;
    }
public:
    NegativeChange(MMDApp& app,const State& state,std::vector<Key> next,unsigned char* model,bool trackTimeline=false,bool publishKeys=true,bool retiming=false):app_(&app),lifetime_(state.lifetime),before_(state.keys),after_(std::move(next)),publishKeys_(publishKeys),retiming_(retiming){
        if(trackTimeline){initialTimeline_.enabled=true;initialTimeline_.camera=app.CameraMode()!=0;
            if(!initialTimeline_.camera){initialTimeline_.slot=app.SelectedModelSlot();initialTimeline_.model=app.SelectedModel();}}
        if(model && mdl::Mdl(model)->bonePhysicsState) {
            const auto& record=*mdl::Mdl(model);flags_=std::make_shared<PhysicsFlags>();
            flags_->app=&app;flags_->model=model;flags_->table=record.boneTable;flags_->flags=record.bonePhysicsState;
            for(unsigned bone=0;bone<record.boneCount;++bone)if(record.boneSelection[bone])flags_->before.emplace_back(bone,record.bonePhysicsState[bone]);
        }
    }
    void CaptureMoveOwners() {
        std::set<std::pair<unsigned,unsigned>> retained;
        const auto retain=[&](unsigned kind,unsigned slot) {
            if(slot>=kModelSlotCount)throw std::invalid_argument("negative move owner slot");
            if(retained.emplace(kind,slot).second) {
                moveOwners_.push_back(RetainMoveOwner(*app_,kind,slot));
            }
        };
        using Track=std::tuple<unsigned char*,const void*,int,bool>;
        const auto track=[](const Key& key){return Track{key.model,key.identity,key.target,key.morph};};
        std::set<Track> touched;
        for(std::size_t i=0;i<before_.size();++i)if(before_[i].frame!=after_[i].frame)touched.insert(track(before_[i]));
        for(const auto& key:before_) {
            if(!touched.count(track(key)))continue;
            if(key.model) {
                unsigned slot=0;for(;slot<kModelSlotCount&&app_->ModelSlot(slot)!=key.model;++slot){}
                retain(MMS_OBJECT_MODEL,slot);
            } else if(key.target>=1000)retain(MMS_OBJECT_ACCESSORY,unsigned(key.target-1000));
            const int parentLane=key.model?(key.target<=-1000000?0:-1):(key.target==2?9:key.target>=1000?10:-1);
            if(parentLane>=0&&key.values[parentLane]!=-1) {
                if(!Integer(key.values[parentLane],0,kModelSlotCount-1))throw std::invalid_argument("negative move parent slot");
                const auto slot=unsigned(key.values[parentLane]);
                const auto* model=app_->ModelSlot(slot);
                if(!model||!Integer(key.values[parentLane+1],0,frame_limits::maximum)||
                    !mdl::Mdl(model)->boneTable||key.values[parentLane+1]>=mdl::Mdl(model)->boneCount)
                    throw std::invalid_argument("negative move key parent bone");
                retain(MMS_OBJECT_MODEL,slot);
            }
        }
    }
    void VisitRetainedOwners(void* context,void (*visit)(void*,const std::shared_ptr<plugins::RetainedSceneObject>&))const override {
        for(const auto& owner:moveOwners_)visit(context,owner.owner);
    }
    explicit NegativeChange(MMDApp& app,bool retiming=false):app_(&app),publishKeys_(false),retiming_(retiming) {
        initialTimeline_.enabled=true;initialTimeline_.camera=app.CameraMode()!=0;
        if(!initialTimeline_.camera){initialTimeline_.slot=app.SelectedModelSlot();initialTimeline_.model=app.SelectedModel();}
    }
    NegativeChange(MMDApp& app,std::vector<Key> next):NegativeChange(app) {
        lifetime_=std::make_shared<const char>(0);after_=std::move(next);publishKeys_=true;canCreate_=true;
    }
    void UseGlobalRange() noexcept { globalRange_=true; }
    void UseEnvironmentTimelineMove() noexcept { UseGlobalRange(); environmentTimelineMove_ = true; }
    void UseGlobalAuthorEdit() noexcept { globalRange_=authorOnly_=true; }
    void UseCameraRange(int first,int last) {
        globalRange_=validatePoseParents_=true;
        std::array<bool,kModelSlotCount> seen{};
        const auto retain = [&](const Values& values) {
            if(values[9]==-1)return;
            if(!Integer(values[9],0,kModelSlotCount-1)||!Integer(values[10],0,frame_limits::maximum))
                throw std::invalid_argument("invalid camera range parent");
            const auto slot=unsigned(values[9]);
            const auto* model=mdl::Mdl(app_->ModelSlot(slot));
            if(!model||!model->boneTable||values[10]>=model->boneCount)
                throw std::invalid_argument("invalid camera range parent bone");
            if(!seen[slot]){RetainTargetModel(slot);seen[slot]=true;}
        };
        for(const auto* keys:{&before_,&after_})for(const auto& key:*keys) {
            if(key.model||key.identity!=app_||key.target!=2||key.frame<first||key.frame>last)continue;
            retain(key.values);
        }
        if (cameraRegistration_) { retain(cameraRegistration_->before); retain(cameraRegistration_->after); }
    }
    void UseCameraRegistration(int frame, const Values& before, const Values& after) {
        cameraRegistration_ = std::make_unique<CameraRegistration>(CameraRegistration{frame, before, after});
        UseCameraRange(frame, frame);
    }
    void UseParentedAuthorEdit(const std::array<bool,kModelSlotCount>& parents,unsigned extraOwners=0) {
        UseGlobalAuthorEdit();
        validatePoseParents_=true;
        moveOwners_.reserve(std::count(parents.begin(),parents.end(),true)+extraOwners);
        for(unsigned slot=0;slot<parents.size();++slot)if(parents[slot])RetainTargetModel(slot);
    }
    void UseAccessoryAuthorEdit(unsigned slot,const std::array<bool,kModelSlotCount>& parents) {
        UseParentedAuthorEdit(parents,1);
        moveOwners_.push_back(RetainMoveOwner(*app_,MMS_OBJECT_ACCESSORY,slot));
    }
    void UseAccessoryRange(unsigned slot,int first,int last) {
        globalRange_=validatePoseParents_=true;
        moveOwners_.push_back(RetainMoveOwner(*app_,MMS_OBJECT_ACCESSORY,slot));
        const auto* accessory=app_->AccessorySlot(slot);
        const int target=1000+int(slot);
        std::array<bool,kModelSlotCount> parents{};
        for(const auto* keys:{&before_,&after_}) {
            const Key* terminal=nullptr;
            for(const auto& row:*keys) {
                if(row.model||row.identity!=accessory||row.target!=target||row.frame>=0)continue;
                if(!terminal||row.frame>terminal->frame)terminal=&row;
            }
            if(!terminal)continue;
            const auto author=detail::ActiveZeroIncoming(*terminal,authoring::Family::Accessory);
            if(!author||!author->Author())continue;
            const auto& lanes=author->Author()->Data().lanes;
            struct TailParents {const MMDApp& app;std::array<bool,kModelSlotCount>& slots;};
            TailParents context{*app_,parents};
            if(!accessory_key_sampling::VisitAuthoredParents(lanes[10].track,lanes[11].track,&context,
                [](void* opaque,int model,int bone) {
                    auto& data=*static_cast<TailParents*>(opaque);
                    const auto* record=mdl::Mdl(data.app.ModelSlot(model));
                    if(record&&record->boneTable&&bone>=0&&unsigned(bone)<record->boneCount)data.slots[model]=true;
                }))throw std::invalid_argument("invalid accessory tail parents");
        }
        for(const auto* keys:{&before_,&after_})for(const auto& row:*keys) {
            if(row.model||row.identity!=accessory||row.target!=target||
                row.frame<first||row.frame>last||row.values[10]==-1)continue;
            if(!Integer(row.values[10],0,kModelSlotCount-1)||
                !Integer(row.values[11],0,frame_limits::maximum))
                throw std::invalid_argument("invalid accessory range parent");
            const auto modelSlot=static_cast<unsigned>(row.values[10]);
            const auto* model=mdl::Mdl(app_->ModelSlot(modelSlot));
            if(!model||!model->boneTable||row.values[11]>=model->boneCount)
                throw std::invalid_argument("invalid accessory range parent bone");
            parents[modelSlot]=true;
        }
        for(unsigned modelSlot=0;modelSlot<parents.size();++modelSlot)
            if(parents[modelSlot])RetainTargetModel(modelSlot);
    }
    void RetainTargetModel(unsigned slot) { moveOwners_.push_back(RetainMoveOwner(*app_,MMS_OBJECT_MODEL,slot)); }
    void UseExplicitBoneRanges() noexcept { initialTimeline_.enabled = false; }
    MmsResult Prepare(bool forward,std::unique_ptr<plugins::PreparedHistoryChange>& out)override {
        out.reset();std::unique_ptr<PreparedSelectedChange> candidate;
        const auto result=PrepareCandidate(forward,false,candidate);
        if(!result)out=std::move(candidate);return result;
    }
    MmsResult PrepareInitial(plugins::SharedHistory&,bool,std::unique_ptr<plugins::PreparedHistoryChange>& out)override {
        out.reset();std::unique_ptr<PreparedSelectedChange> candidate;
        const auto result=PrepareCandidate(true,true,candidate);
        if(!result)out=std::move(candidate);return result;
    }
    MmsResult PrepareSigned(bool forward,bool initial,const DeletionTargets& targets,std::uint64_t& remaining,
        std::unique_ptr<PreparedSelectedChange>& out) noexcept override {
        out.reset();
        if(app_->CurrentFrame()<frame_limits::minimum||app_->CurrentFrame()>frame_limits::maximum||(!forward&&initial))return MMS_E_ARGUMENT;
        if((targets.globals&&targets.globals->OwnerApp()!=app_)||(targets.model&&targets.model->OwnerApp()!=app_))return MMS_E_ARGUMENT;
        if((targets.globals&&!targets.globals->IsCurrent())||(targets.model&&!targets.model->IsCurrent()))return MMS_E_STALE;
        if (targets.models) for (const auto& model : *targets.models) {
            if (!model.candidate || model.candidate->OwnerApp() != app_) return MMS_E_ARGUMENT;
            if (!model.candidate->IsCurrent()) return MMS_E_STALE;
        }
        try {return PrepareCandidate(forward,initial,out,&targets,&remaining);}
        catch(const std::bad_alloc&){return MMS_E_MEMORY;}
        catch(const std::length_error&){return MMS_E_MEMORY;}
        catch(const std::invalid_argument&){return MMS_E_ARGUMENT;}
        catch(...){return MMS_E_FAILED;}
    }
    uint64_t RetainedBytes()const noexcept override {
        auto bytes=detail::AddBytes(sizeof(*this)+256,detail::RetainedKeyBytes(before_));
        bytes=detail::AddBytes(bytes,moveOwners_.capacity()*sizeof(moveOwners_[0]));
        bytes=detail::AddBytes(bytes,detail::RetainedKeyBytes(after_));
        if (cameraRegistration_) bytes = detail::AddBytes(bytes, sizeof(CameraRegistration));
        return detail::AddBytes(bytes,flags_?sizeof(PhysicsFlags)+256+
            flags_->before.capacity()*sizeof(flags_->before[0]):0);
    }
};
#endif
bool CommitRegistration(MMDApp* app,State& state,std::vector<Key> keys,unsigned char* model=nullptr,
                        const char* label="Register negative keys",bool trackTimeline=false,
                        const std::array<bool,kModelSlotCount>* cameraParents=nullptr) {
    bool physicsChange=false;
    if(model) {const auto& record=*mdl::Mdl(model);if(record.bonePhysicsState)for(unsigned bone=0;bone<record.boneCount;++bone)
        physicsChange|=record.boneSelection[bone] && record.bonePhysicsState[bone]!=0;}
    if(!physicsChange && SameKeys(state.keys,keys)){state.keys.swap(keys);return true;}
#if !MMD_ORIGINAL_PROFILE
    if(auto* history=plugins::BoundNativePoseHistory(app)) {
        try {
            auto change=std::make_shared<NegativeChange>(*app,state,std::move(keys),model,trackTimeline);
            if(cameraParents)change->UseParentedAuthorEdit(*cameraParents);
            std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
            if(history->PrepareNative(label,std::move(change),transaction,
                    plugins::SharedHistory::NativeIntent::ExplicitCommit) || history->CommitNative(std::move(transaction)))return false;
            plugins::PublishBoundPoseEdit(*app,*history);return true;
        } catch(...) {return false;}
    }
#endif
    History(state);state.keys.swap(keys);++state.keysGeneration;app->SceneModified()=1;return true;
}
void PreserveZeroIncoming(const State& state,Key& row) {
    const auto old=std::find_if(state.keys.begin(),state.keys.end(),[&](const Key& key){
        return !key.model&&key.identity==row.identity&&key.target==row.target&&key.frame==row.frame;
    });
    if(old==state.keys.end())return;
    row.zeroIncoming=old->zeroIncoming;
    row.zeroIncomingFrom=old->zeroIncomingFrom;
}
#if !MMD_ORIGINAL_PROFILE
#include "negative_camera_registration.inc"
#endif
bool RegisterGlobalImpl(MMDApp* app,Global kind,int frame) try {
    if(!app || frame>=0 || frame<frame_limits::minimum)return false;
    auto values=GlobalPose(app,int(kind));if(!GlobalValid(values,int(kind)))return false;
    auto& state=states[app];AbortDrag(state);State pending;pending.keys=state.keys;
    Key row{nullptr,app,int(kind),frame,false,true,values};
#if !MMD_ORIGINAL_PROFILE
    if(kind==Global::Camera) {
        for(auto& previous:pending.keys) {
            if(previous.model||previous.identity!=app||previous.target!=int(kind)||previous.frame!=frame)continue;
            if(previous.author) {
                std::array<bool,kModelSlotCount> parents{};
                if(!RegisterCameraEndpoint(*app,previous,row,parents))return false;
                previous=std::move(row);
                return CommitRegistration(app,state,std::move(pending.keys),nullptr,"Register camera key",false,&parents);
            }
            previous=std::move(row);
            return CommitRegistration(app,state,std::move(pending.keys));
        }
        pending.keys.push_back(std::move(row));
        return CommitRegistration(app,state,std::move(pending.keys));
    }
#endif
    if(kind==Global::Light||kind==Global::Shadow||kind==Global::Gravity)PreserveZeroIncoming(state,row);
    Upsert(pending,row,true);return CommitRegistration(app,state,std::move(pending.keys));
} catch(...) {
    return false;
}
void EvaluateGlobalsImpl(MMDApp* app,double frame) {
    auto found=states.find(app);if(found==states.end() || !std::isfinite(frame) || frame>=0)return;
    std::vector<int> kinds;
    for(const auto& key:found->second.keys)if(!key.model && Current(*app,key) && std::find(kinds.begin(),kinds.end(),key.target)==kinds.end())kinds.push_back(key.target);
    for(int kind:kinds) {
        std::vector<const Key*> keys;
        for(const auto& key:found->second.keys)if(!key.model && key.target==kind && Current(*app,key))keys.push_back(&key);
        if(keys.empty())continue;
        Key zero;zero.values=GlobalZero(app,kind);sampling::Result sampled;
        if(sampling::Track(keys,GlobalFamily(kind),frame,zero,sampled,[](const Key&){return true;}))
            ApplyGlobal(app,kind,sampled.values);
    }
}
std::uint32_t Read32(const std::uint8_t* bytes) {
    return std::uint32_t(bytes[0])|(std::uint32_t(bytes[1])<<8)|(std::uint32_t(bytes[2])<<16)|(std::uint32_t(bytes[3])<<24);
}
std::uint32_t PayloadCrc32(const std::vector<std::uint8_t>& bytes) {
    bone_scale_io::PrefixFingerprint fingerprint;
    fingerprint.Append(bytes.data(),bytes.size());
    return fingerprint.crc32();
}
constexpr char kPmmNativeBone[]="org.mikudancestudio.timeline.negative_bone_native.v1";
constexpr std::size_t kNativeBoneStride=28;
constexpr char kPmmNativeCamera[]="org.mikudancestudio.timeline.negative_camera_native.v1";
constexpr std::size_t kNativeCameraStride=28;
constexpr std::size_t kPmmKeyStride=164;
#if !MMD_ORIGINAL_PROFILE
constexpr char kPmmAuthoredCamera[]="org.mikudancestudio.timeline.negative_camera_authored.v1";
constexpr char kPmmAuthoredEnvironment[]="org.mikudancestudio.timeline.negative_environment_authored.v1";
constexpr char kPmmAuthoredAccessory[]="org.mikudancestudio.timeline.negative_accessory_authored.v1";
constexpr char kPmmEnvironmentTail[]="org.mikudancestudio.timeline.negative_environment_tail.v1";
constexpr char kPmmAccessoryTail[]="org.mikudancestudio.timeline.negative_accessory_tail.v1";
struct GlobalAuthorEntry { uint32_t row; authoring::Ptr data; };

bool EnvironmentTarget(uint32_t target) noexcept {
    return target>=uint32_t(Global::Light) && target<=uint32_t(Global::Gravity);
}
bool AccessoryTarget(uint32_t target) noexcept {
    return target>=1000 && target<1255;
}
int EnvironmentTarget(curve_host::Kind kind) noexcept {
    switch(kind) {
    case curve_host::Kind::Light:return int(Global::Light);
    case curve_host::Kind::Shadow:return int(Global::Shadow);
    case curve_host::Kind::Gravity:return int(Global::Gravity);
    default:return 0;
    }
}

void AppendGlobalAuthor(std::vector<uint8_t>& bytes,uint32_t row,const std::vector<uint8_t>& payload) {
    if(payload.size()>UINT32_MAX-8 || bytes.size()>UINT32_MAX-8-payload.size())
        throw std::length_error("negative global author record too large");
    U32(bytes,row);
    U32(bytes,uint32_t(payload.size()));
    bytes.insert(bytes.end(),payload.begin(),payload.end());
}

void StoreGlobalAuthors(pmm_extension::Document& document,const char* key,std::vector<uint8_t>&& bytes,
    uint32_t count,uint32_t crc) {
    if(!count){pmm_extension::Erase(document,key);return;}
    for(int i=0;i<4;++i){bytes[4+i]=uint8_t(count>>(8*i));bytes[8+i]=uint8_t(crc>>(8*i));}
    pmm_extension::Set(document,key,std::move(bytes));
}

bool DecodeCameraAuthors(const std::vector<uint8_t>& values,const std::vector<uint8_t>& keys,
    uint32_t keyCount,const uint8_t* cameraNative,uint32_t nativeCount,std::vector<GlobalAuthorEntry>& out) {
    if (values.size()<12 || Read32(values.data())!=1) return false;
    // The previous program may have retained the unknown record while editing
    // base rows. A stale binding must not be applied to the resulting offsets.
    if (Read32(values.data()+8)!=PayloadCrc32(keys)) return false;
    const auto count=Read32(values.data()+4);
    if (!count || count>keyCount || count>(values.size()-12)/9) return false;
    std::vector<GlobalAuthorEntry> candidate;
    size_t offset=12;
    uint32_t nextNative=0;
    for(uint32_t j=0;j<count;++j) {
        if (values.size()-offset<8) return false;
        const auto row=Read32(values.data()+offset), length=Read32(values.data()+offset+4);
        offset+=8;
        if (row>=keyCount || (j&&row<=candidate.back().row) || !length || length>values.size()-offset) return false;
        const auto* base=keys.data()+8+size_t(row)*kPmmKeyStride;
        if (Read32(base)!=255 || Read32(base+4)!=2 || Read32(base+8)!=2) return false;
        while(nextNative<nativeCount && Read32(cameraNative+size_t(nextNative)*kNativeCameraStride)<row) ++nextNative;
        if(nextNative<nativeCount && Read32(cameraNative+size_t(nextNative)*kNativeCameraStride)==row) return false;
        auto author=camera_author_codec::Decode(values.data()+offset,length);
        if (!author) return false;
        candidate.push_back({row,std::move(author)});
        offset+=length;
    }
    if (offset!=values.size()) return false;
    out.swap(candidate);
    return true;
}

enum class ScalarAuthorRecord { Environment, EnvironmentTail, Accessory, AccessoryTail };

bool DecodeScalarAuthors(const std::vector<uint8_t>& values,const std::vector<uint8_t>& keys,
    uint32_t keyCount,ScalarAuthorRecord type,std::vector<GlobalAuthorEntry>& out) {
    if(values.size()<12 || Read32(values.data())!=1 || Read32(values.data()+8)!=PayloadCrc32(keys))
        return false;
    const bool accessoryTail=type==ScalarAuthorRecord::AccessoryTail;
    const bool accessory=accessoryTail || type==ScalarAuthorRecord::Accessory;
    const bool tail=accessoryTail || type==ScalarAuthorRecord::EnvironmentTail;
    const auto count=Read32(values.data()+4);
    if(!count || count>keyCount || count>(values.size()-12)/24 || (tail&&count>(accessoryTail?255u:3u)))return false;
    std::vector<GlobalAuthorEntry> candidate;
    std::array<bool,255> seen{};
    size_t offset=12;
    for(uint32_t i=0;i<count;++i) {
        if(values.size()-offset<8)return false;
        const auto row=Read32(values.data()+offset), length=Read32(values.data()+offset+4);
        offset+=8;
        if(row>=keyCount || (i && row<=candidate.back().row) || length>values.size()-offset)return false;
        const auto* base=keys.data()+8+size_t(row)*kPmmKeyStride;
        const auto target=Read32(base+8);
        const auto frame=static_cast<int32_t>(Read32(base+12));
        const auto matchingTarget=accessory ? AccessoryTarget(target) : EnvironmentTarget(target);
        if(Read32(base)!=255 || Read32(base+4)!=2 || !matchingTarget ||
            frame>=0 || frame<frame_limits::minimum)return false;
        if(tail) {
            const auto track=target-(accessoryTail?1000u:uint32_t(Global::Light));
            if(seen[track])return false;
            seen[track]=true;
        }
        auto author=environment_author_codec::Decode(values.data()+offset,length,GlobalFamily(int(target)));
        if(!author)return false;
        if(tail) {
            if(const auto& curves=author->Author()) {
                for(const auto& lane:curves->Data().lanes)
                    if(lane.track.keys.front().frame!=frame||lane.track.keys.back().frame!=0)return false;
            }
        }
        candidate.push_back({row,std::move(author)});
        offset+=length;
    }
    if(offset!=values.size())return false;
    out.swap(candidate);
    return true;
}

void RemapGlobalAuthorParents(const MMDApp& app,const std::vector<PmmModelAdaptation>& adaptations,
    unsigned modelLane,std::vector<GlobalAuthorEntry>& entries) {
    if(adaptations.empty())return;
    for(auto& entry:entries) {
        const auto& authored=entry.data->Author();
        if(!authored)continue;
        const auto& source=authored->Data();
        if(source.valueOverrides)continue;
        animation_curve::Track mapped;
        if(!curve_host::RemapPmmParentTracks(app,source.lanes[modelLane].track,source.lanes[modelLane+1].track,
            adaptations,mapped))continue;
        auto curves=source;
        curves.lanes[modelLane+1].track=std::move(mapped);
        entry.data=authoring::Make(source.family,authoring::Mode::Authored,entry.data->Native(),authoring::Freeze(curves));
    }
}
#endif
const std::uint8_t* SelectionFlags(const pmm_extension::Document& document,
                                 const std::vector<std::uint8_t>& keys,std::uint32_t count) {
    const auto* record=pmm_extension::Find(document,kPmmSelectionKey);
    if(!record)return nullptr;
    const auto& bytes=record->value;
    // Older writers preserve unknown records, so flags only apply to the exact
    // v1 key payload captured alongside them. Bad optional metadata never drops keys.
    if(bytes.size()!=std::uint64_t(count)+12 || Read32(bytes.data())!=1 ||
       Read32(bytes.data()+4)!=count || Read32(bytes.data()+8)!=PayloadCrc32(keys))return nullptr;
    if(std::any_of(bytes.begin()+12,bytes.end(),[](std::uint8_t flag){return flag>1;}))return nullptr;
    return bytes.data()+12;
}
std::vector<Key> NativeClipboard(MMDApp* app) {
    std::vector<Key> out;const auto& counts=app->ClipboardCounts();auto* model=app->SelectedModel();
    const auto global=[&](int kind,unsigned frame,const Values& values) {
        if(frame>unsigned(frame_limits::maximum))return;
        const void* identity=kind>=1000 ? static_cast<const void*>(app->AccessorySlot(kind-1000)) : app;
        if(identity)out.push_back({nullptr,identity,kind,int(frame),false,true,values});
    };
    if(model && !app->CameraMode()) {
        const auto& record=*mdl::Mdl(model);
        for(unsigned i=0;app->BoneClipboard() && i<counts.bones;++i) {
            const auto& source=app->BoneClipboard()[i];if(source.frame>unsigned(frame_limits::maximum))continue;
            int target=frame_clipboard::BoneTarget(app,model,i);
            if(target==frame_clipboard::kMissingTarget)continue;
            if(target<0) {
                for(unsigned candidate=0;candidate<record.boneCount;++candidate)
                    if(!std::strncmp(record.boneTable[candidate].name,source.name,20)){
                        if(target>=0)return {};
                        target=int(candidate);
                    }
                if(target<0)return {};
            }
            if(target>=0) {
                Values values{};std::copy_n(source.position,3,values.begin());std::copy_n(source.rotation,4,values.begin()+3);
                const auto scale=bone_scale::Clipboard(app,int(i),false);std::copy(scale.v.begin(),scale.v.end(),values.begin()+7);
                if(Valid(values,false))out.push_back({model,record.boneTable,target,int(source.frame),false,true,values});
            }
        }
        for(unsigned i=0;app->MorphClipboard() && i<counts.morphs;++i) {
            const auto& source=app->MorphClipboard()[i];if(source.frame>unsigned(frame_limits::maximum))continue;
            int target=frame_clipboard::MorphTarget(app,model,i);
            if(target==frame_clipboard::kMissingTarget)continue;
            if(target<0) {
                for(unsigned candidate=0;candidate<record.morphCount;++candidate)
                    if(!std::strncmp(record.morphs[candidate].name,source.name,20)){
                        if(target>=0)return {};
                        target=int(candidate);
                    }
                if(target<0)return {};
            }
            if(target>=0) {
                Values values{};values[0]=source.value;
                if(Valid(values,true))out.push_back({model,record.morphs,target,int(source.frame),true,true,values});
            }
        }
        for(unsigned i=0;app->DisplayClipboard() && i<counts.displays;++i) {
            const auto& source=app->DisplayClipboard()[i];if(source.frame>unsigned(frame_limits::maximum))continue;
            const auto add=[&](int target,Values values){out.push_back({model,record.boneTable,target,int(source.frame),false,true,values});};
            Values values{};values[0]=source.visible;add(-1,values);
            for(int j=0;source.ikStates && j<source.ikCount;++j)for(unsigned k=0;k<record.ikChainCount;++k) {
                const int bone=mdl::IkChains(model)[k].boneIndex;
                if(bone>=0 && bone<int(record.boneCount) && !std::strncmp(record.boneTable[bone].name,source.ikStates[j].boneName,20)) {
                    values={};values[0]=source.ikStates[j].enabled;add(-2-int(k),values);
                }
            }
        }
    }
    if(app->CameraMode()) {
        for(unsigned i=0;app->CameraClipboard() && i<counts.cameras;++i) {
            const auto& source=app->CameraClipboard()[i];Values values{};
            for(int j=0;j<3;++j){values[j]=source.eye[j];values[3+j]=source.target[j];}
            values[6]=source.distance;values[7]=float(source.fov);values[8]=source.perspective;
            values[9]=double(source.parentModel);values[10]=double(source.parentBone);global(2,source.frame,values);
        }
        for(unsigned i=0;app->LightClipboard() && i<counts.lights;++i) {
            const auto& source=app->LightClipboard()[i];Values values{};
            for(int j=0;j<3;++j){values[j]=source.direction[j];values[3+j]=source.color[j];}global(3,source.frame,values);
        }
        for(unsigned i=0;app->ShadowClipboard() && i<counts.shadows;++i) {
            const auto& source=app->ShadowClipboard()[i];Values values{};values[0]=source.mode;values[1]=source.distance;global(4,source.frame,values);
        }
        for(unsigned i=0;app->GravityClipboard() && i<counts.gravity;++i) {
            const auto& source=app->GravityClipboard()[i];Values values{};values[0]=source.acceleration;
            for(int j=0;j<3;++j)values[1+j]=source.direction[j];values[4]=double(source.noise);values[5]=source.noiseEnabled;global(5,source.frame,values);
        }
        for(unsigned i=0;app->AccessoryClipboard() && i<counts.accessories;++i) {
            const auto& source=app->AccessoryClipboard()[i];if(source.slot>=255)continue;Values values{};
            for(int j=0;j<3;++j){values[j]=source.position[j];values[3+j]=source.rotation[j];}
            values[6]=source.scale;values[7]=source.opacity;values[8]=source.visible;values[9]=source.shadowEnabled;
            values[10]=double(source.parentModel);values[11]=double(source.parentBone);global(1000+source.slot,source.frameOffset,values);
        }
    }
    return out;
}
bool PasteTarget(MMDApp* app,Key& key) {
    if(!Current(*app,key))return false;
    if(!key.model)return app->CameraMode()!=0;
    auto* destination=app->CameraMode() ? nullptr : app->SelectedModel();
    if(!destination)return false;
    if(destination==key.model)return true;
    const auto& source=*mdl::Mdl(key.model);
    const auto& target=*mdl::Mdl(destination);
    int index=-1;
    if(key.target>=0) {
        const char* name=key.morph ? source.morphs[key.target].name : source.boneTable[key.target].name;
        const unsigned count=key.morph ? target.morphCount : target.boneCount;
        unsigned wanted=0;
        for(int i=0;i<key.target;++i)
            if(!std::strncmp(name,key.morph ? source.morphs[i].name : source.boneTable[i].name,20))++wanted;
        unsigned occurrence=0;
        for(unsigned i=0;i<count;++i)if(!std::strncmp(name,key.morph ? target.morphs[i].name : target.boneTable[i].name,20)) {
            if(occurrence++==wanted){index=int(i);break;}
        }
        if(index<0)return false;
    } else if(key.target==-1)index=-1;
    else if(key.target>-1000000) {
        const int bone=mdl::IkChains(key.model)[-2-key.target].boneIndex;
        if(bone<0 || bone>=int(source.boneCount))return false;
        for(unsigned i=0;i<target.ikChainCount;++i) {
            const int targetBone=mdl::IkChains(destination)[i].boneIndex;
            if(targetBone>=0 && targetBone<int(target.boneCount) &&
               !std::strncmp(source.boneTable[bone].name,target.boneTable[targetBone].name,20)) {
                index=-2-int(i);break;
            }
        }
        if(index==-1)return false;
    } else return false;
    key.model=destination;key.target=index;
    key.identity=key.morph ? static_cast<const void*>(target.morphs) : target.boneTable;
    return true;
}
int NativeSelectionFirst(MMDApp* app,bool* any=nullptr) {
    if(any)*any=false;
    int first=frame_limits::maximum;
    const auto scan=[&](const auto* keys,std::size_t capacity,bool model) {
        for(std::size_t i=0;keys && i<capacity;++i) {
            bool marked;
            if constexpr (std::is_same_v<std::decay_t<decltype(keys[i])>,mdl::BoneKey> ||
                          std::is_same_v<std::decay_t<decltype(keys[i])>,mdl::MorphKey> ||
                          std::is_same_v<std::decay_t<decltype(keys[i])>,mdl::DisplayKey>)marked=keys[i].allocated!=0;
            else marked=keys[i].selected!=0;
            (void)model;
            if(marked){if(any)*any=true;first=std::min(first,int(keys[i].frame));}
        }
    };
    if(!app->CameraMode() && app->SelectedModel()) {
        const auto& record=*mdl::Mdl(app->SelectedModel());
        scan(record.boneKeys,mdl::BoneKeyCapacity(record),true);
        scan(record.morphKeys,mdl::MorphKeyCapacity(record.morphKeys),true);
        scan(record.displayKeys,mdl::KeyPoolCapacity(record.displayKeys),true);
    } else {
        scan(app->CameraKeys(),mdl::KeyPoolCapacity(app->CameraKeys()),false);
        scan(app->LightKeys(),mdl::KeyPoolCapacity(app->LightKeys()),false);
        scan(app->ShadowKeys(),mdl::KeyPoolCapacity(app->ShadowKeys()),false);
        scan(app->GravityKeys(),mdl::KeyPoolCapacity(app->GravityKeys()),false);
        for(int i=0;i<255;++i)scan(app->AccessoryKeys(i),mdl::KeyPoolCapacity(app->AccessoryKeys(i)),false);
    }
    return first;
}
#include "negative_bound_commands.inc"
#if !MMD_ORIGINAL_PROFILE
plugins::SharedHistory* TimelineMoveHistory(MMDApp& app) noexcept {
    if (auto* bound = plugins::BoundNativePoseHistory(&app)) return bound;
    return plugins::NativeHistory(&app);
}
#endif
#include "negative_bound_drag.inc"
}
#if !MMD_ORIGINAL_PROFILE
bool DeletionInteractionReady(MMDApp& app,bool historyTraversal) noexcept try {
    const auto found=states.find(&app);
    const State* state=found==states.end()?nullptr:&found->second;
    return NegativeInteractionReady(app,state,historyTraversal) &&
        app.CurrentFrame()>=frame_limits::minimum && app.CurrentFrame()<=frame_limits::maximum &&
        DeletionSelectionPoolsReady(app);
} catch(...) {
    return false;
}
MmsResult QueryDeletionSelection(MMDApp& app,plugins::SharedHistory& history,DeletionSelection& out) noexcept {
    return plugins::Boundary([&]() -> MmsResult {
        const auto* bound = plugins::BoundNativePoseHistory(&app);
        if ((bound ? bound : plugins::NativeHistory(&app)) != &history)
            return MMS_E_NOT_READY;
        if(const auto result=history.CheckNativeEdit())return result;
        if(!DeletionInteractionReady(app))return MMS_E_NOT_READY;
        const auto found=states.find(&app);
        const State* state=found==states.end()?nullptr:&found->second;
        DeletionSelection selection;
        selection.negative=state && std::any_of(state->keys.begin(),state->keys.end(),
            [&](const Key& key){return key.selected && InActiveTimeline(app,key) && Current(app,key);});
        // maximum is a valid selected frame as well as the search sentinel.
        NativeSelectionFirst(&app,&selection.positive);
        out=selection;
        return MMS_OK;
    });
}
std::uint64_t LegacyHistoryCursor(const MMDApp& app) noexcept {
    const auto found = states.find(&app);
    return found == states.end() ? 0 : found->second.legacyCursor;
}
bool CanTraverseLegacyHistory(MMDApp& app, bool redo) noexcept {
    const auto found = states.find(&app);
    if (found == states.end()) return false;
    const auto& from = redo ? found->second.redo : found->second.undo;
    if (from.empty() || (app.CurrentFrame() >= 0 && !from.back().drag)) return false;
    const auto* model = app.CameraMode() ? nullptr : app.SelectedModel();
    return model == from.back().model && (!model || legacy_undo::Matches(*mdl::Mdl(model), from.back().nativeCursor));
}
void DiscardLegacyRedo(const MMDApp& app) noexcept {
    const auto found = states.find(&app);
    if (found != states.end()) found->second.redo.clear();
}
MmsResult QueryMoveGestureSelection(MMDApp& app,plugins::SharedHistory& history,DeletionSelection& out,
    std::shared_ptr<const MoveGesture>& proof) noexcept {
    proof.reset();return plugins::Boundary([&]()->MmsResult {
        const auto found=states.find(&app);
        if(found==states.end()||!found->second.boundDragOwned||!found->second.boundDrag||
            TimelineMoveHistory(app)!=&history)return MMS_E_NOT_READY;
        if(auto r=history.CheckNativeEdit())return r;
        const auto drag=found->second.boundDrag;
        if(!drag->IsCurrent()||!DeletionSelectionPoolsReady(app))return MMS_E_STALE;
        DeletionSelection selection;
        selection.negative=std::any_of(found->second.keys.begin(),found->second.keys.end(),
            [&](const Key& key){return key.selected&&InActiveTimeline(app,key)&&Current(app,key);});
        NativeSelectionFirst(&app,&selection.positive);
        out=selection;proof=drag;return MMS_OK;
    });
}
MmsResult PlanSelectedDeletion(MMDApp& app,std::shared_ptr<plugins::HistoryChange>& out) noexcept {
    out.reset();std::shared_ptr<SelectedDeletion> change;
    const auto result=PlanSignedSelectedDeletion(app,change);
    if(!result)out=std::move(change);return result;
}
static MmsResult PlanSignedSelectedMoveImpl(MMDApp& app,int offset,std::shared_ptr<SelectedDeletion>& out,bool includeUnchanged,const MoveGesture* gesture) noexcept {
    out.reset();
    return plugins::Boundary([&]()->MmsResult {
        const auto found=states.find(&app);
        if(found==states.end()) {
            if(includeUnchanged)out=std::make_shared<NegativeChange>(app,true);return MMS_OK;
        }
        const auto& state=found->second;
        if(gesture) {
            if(state.boundDrag.get()!=gesture||!state.boundDragOwned||!gesture->IsCurrent())return MMS_E_STALE;
        } else if(!state.dragging.empty()||state.boundDragOwned)return MMS_E_NOT_READY;
        const auto* history=TimelineMoveHistory(app);
        const auto limit=(std::min<std::uint64_t>)(history?history->MaxBytes():256ull*1024*1024,64ull*1024*1024);
        if(detail::RetainedKeyBytes(state.keys)>limit/3)return MMS_E_MEMORY;
        std::map<DragTrack,std::map<int,int>> maps;
        for(const auto& key:state.keys)if(offset&&key.selected&&InActiveTimeline(app,key)&&Current(app,key)) {
            const auto frame=std::int64_t(key.frame)+offset;
            if(key.frame>=0||frame<frame_limits::minimum||frame>=0)return MMS_E_ARGUMENT;
            if(!maps[TrackOf(key)].emplace(key.frame,int(frame)).second)return MMS_E_ARGUMENT;
        }
        if(maps.empty()&&!includeUnchanged){out.reset();return MMS_OK;}
        // Validate the union, including sparse author lanes that may contain
        // points without a native negative record. These are fixed boundaries.
        struct TrackSources { std::set<int> frames; std::set<const void*> authors; };
        std::map<DragTrack, TrackSources> sources;
        if (!maps.empty()) for (const auto& key : state.keys) {
            const auto row = maps.find(TrackOf(key));
            if (row == maps.end()) continue;
            auto& source = sources[row->first];
            if (!source.frames.insert(key.frame).second || key.frame >= 0 || key.frame < frame_limits::minimum)
                return MMS_E_ARGUMENT;
            row->second.emplace(key.frame, key.frame);
            if (key.author && key.author->Semantics() == authoring::Mode::Authored &&
                source.authors.insert(key.author.get()).second)
                for (const auto& lane : key.author->Author()->Data().lanes)
                    for (const auto& point : lane.track.keys) row->second.emplace(point.frame, point.frame);
        }
        for (const auto& entry : maps) {
            std::int64_t previous=std::int64_t(frame_limits::minimum)-1;
            for(const auto& pair:entry.second) {
                if(pair.second<=previous||pair.second>frame_limits::maximum)return MMS_E_ARGUMENT;
                previous=pair.second;
            }
        }
        auto target=state.keys;
        for(auto& key:target) {
            const auto map=maps.find(TrackOf(key));if(map==maps.end())continue;
            const auto at=map->second.find(key.frame);if(at==map->second.end())return MMS_E_ARGUMENT;
            key.frame=at->second;key.author=authoring::Retime(key.author,map->second);
        }
        const bool moved=!maps.empty();
        auto change=std::make_shared<NegativeChange>(app,state,std::move(target),nullptr,true,moved,true);
        if(moved)change->CaptureMoveOwners();
        out=std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanSignedSelectedMove(MMDApp& app,int offset,std::shared_ptr<SelectedDeletion>& out,bool includeUnchanged) noexcept {
    return PlanSignedSelectedMoveImpl(app,offset,out,includeUnchanged,nullptr);
}
MmsResult PlanEnvironmentGestureMove(MMDApp& app, int offset, const MoveGesture& gesture, std::uint64_t byteLimit,
    std::shared_ptr<plugins::GlobalKeyDeletion>& positive, std::shared_ptr<SelectedDeletion>& negative) noexcept {
    positive.reset();
    negative.reset();
    const auto* move = gesture.EnvironmentMove();
    if (!move || !gesture.IsCurrent() || !app.CameraMode()) return MMS_E_STALE;
    if (offset < move->minOffset || offset > move->maxOffset ||
        std::binary_search(move->zeroOffsets.begin(), move->zeroOffsets.end(), offset)) return MMS_E_ARGUMENT;
    if (!offset) return MMS_OK;
    return plugins::Boundary([&]() -> MmsResult {
        const auto found = states.find(&app);
        if (found == states.end()) return MMS_E_STALE;
        const auto& state = found->second;
        if (detail::RetainedKeyBytes(state.keys) > byteLimit / 4) return MMS_E_MEMORY;
        constexpr auto cameraRowCost = 4 * (sizeof(Key) + sizeof(plugins::SignedCameraTimelineKey));
        if (move->cameraRows.size() > byteLimit / cameraRowCost) return MMS_E_MEMORY;
        auto remaining = byteLimit - move->cameraRows.size() * cameraRowCost;
        constexpr auto accessoryRowCost = 4 * (sizeof(Key) + sizeof(plugins::SignedAccessoryTimelineKey));
        for (const auto& track : move->accessories) {
            if (track.second.size() > remaining / accessoryRowCost) return MMS_E_MEMORY;
            remaining -= track.second.size() * accessoryRowCost;
        }
        auto remainingRows = remaining / (4 * (sizeof(Key) + sizeof(plugins::SignedEnvironmentTimelineKey)));
        for (const auto& rows : move->rows) {
            if (rows.size() > remainingRows) return MMS_E_MEMORY;
            remainingRows -= rows.size();
        }

        const auto activeCamera = [&](const Key& key) {
            return move->cameraTrack && !key.model && key.identity == &app && key.target == int(Global::Camera);
        };
        const auto participates = [&](const Key& key) {
            const int track = SignedEnvironmentIndex(app, key);
            const int slot = SignedAccessorySlot(app, key);
            return activeCamera(key) || (track >= 0 && move->tracks[track]) ||
                (slot >= 0 && move->accessories.count(unsigned(slot)));
        };
        auto target = state.keys;
        target.erase(std::remove_if(target.begin(), target.end(), [&](Key& key) {
            if (!participates(key) || !key.selected) return false;
            const int frame = key.frame + offset;
            if (frame > 0) return true;
            key.frame = frame;
            return false;
        }), target.end());
        std::vector<plugins::SignedCameraTimelineKey> positiveCamera;
        positiveCamera.reserve(move->cameraRows.size());
        for (auto key : move->cameraRows) {
            const int source = key.frame;
            if (key.selected) key.frame += offset;
            if (key.frame > 0) {
                positiveCamera.push_back(key);
            } else if (source > 0) {
                Key row{nullptr, &app, int(Global::Camera), key.frame, false, true};
                std::copy(key.values.begin(), key.values.end(), row.values.begin());
                authoring::NativeData native{};
                native.cameraControlsPresent = true;
                native.cameraControls = key.controls;
                row.author = authoring::Make(authoring::Family::Camera, authoring::Mode::Native, native);
                target.push_back(std::move(row));
            }
        }
        plugins::EnvironmentTimelineRows positiveRows;
        for (std::size_t track = 0; track < move->rows.size(); ++track) {
            const int kind = int(Global::Light) + int(track);
            auto& rows = positiveRows[track];
            rows.reserve(move->rows[track].size());
            for (auto key : move->rows[track]) {
                const int source = key.frame;
                if (key.selected) key.frame += offset;
                if (key.frame > 0) {
                    rows.push_back(key);
                } else if (source > 0) {
                    Key row{nullptr, &app, kind, key.frame, false, true};
                    std::copy(key.values.begin(), key.values.end(), row.values.begin());
                    row.author = authoring::Make(GlobalFamily(kind), authoring::Mode::Native, {});
                    target.push_back(std::move(row));
                }
            }
        }

        plugins::AccessoryTimelineRows positiveAccessories;
        for (const auto& [slot, sourceRows] : move->accessories) {
            auto& rows = positiveAccessories[slot];
            rows.reserve(sourceRows.size());
            for (auto key : sourceRows) {
                const int source = key.frame;
                if (key.selected) key.frame += offset;
                if (key.frame > 0) {
                    rows.push_back(key);
                } else if (source > 0) {
                    Key row{nullptr, app.AccessorySlot(slot), 1000 + int(slot), key.frame, false, true};
                    std::copy(key.values.begin(), key.values.end(), row.values.begin());
                    row.author = authoring::Make(authoring::Family::Accessory, authoring::Mode::Native, {});
                    target.push_back(std::move(row));
                }
            }
        }

        // Verify reconstructed native intervals before publication, including
        // the near-end fraction used by gravity's original integer noise.
        std::vector<const Key*> ordered;
        for (const auto& key : target) {
            if (participates(key)) ordered.push_back(&key);
        }
        std::sort(ordered.begin(), ordered.end(), [](const Key* a, const Key* b) {
            return std::tie(a->target, a->frame) < std::tie(b->target, b->frame);
        });
        for (std::size_t i = 1; i < ordered.size(); ++i) {
            const auto* left = ordered[i - 1];
            const auto* right = ordered[i];
            if (left->target != right->target || !right->author ||
                right->author->Semantics() != authoring::Mode::Native) continue;
            const std::array endpoints{left, right};
            const double time = std::nextafter(double(right->frame), double(left->frame));
            sampling::Result sample;
            if (!sampling::Track(endpoints, GlobalFamily(right->target), time, Key{}, sample, [](const Key&) { return true; }))
                return MMS_E_ARGUMENT;
        }

        std::shared_ptr<plugins::GlobalKeyDeletion> preparedPositive;
        if (auto status = plugins::PlanPositiveEnvironmentTimelineMove(app, positiveRows, move->tracks, byteLimit,
            preparedPositive, move->cameraTrack ? &positiveCamera : nullptr, positiveAccessories)) return status;
        const bool changed = !SameKeys(state.keys, target);
        if (!preparedPositive && !changed) return MMS_OK;
        auto preparedNegative = std::make_shared<NegativeChange>(app, state, std::move(target), nullptr, true, changed);
        preparedNegative->UseEnvironmentTimelineMove();
        for (const auto& track : move->accessories)
            preparedNegative->UseAccessoryRange(track.first, frame_limits::minimum, -1);
        if (move->cameraTrack) preparedNegative->UseCameraRange(frame_limits::minimum, -1);
        positive = std::move(preparedPositive);
        negative = std::move(preparedNegative);
        return MMS_OK;
    });
}

MmsResult PlanSignedSelectedGestureMove(MMDApp& app,int offset,const MoveGesture& gesture,
    std::shared_ptr<SelectedDeletion>& out,bool includeUnchanged) noexcept {
    out.reset();if(!gesture.IsCurrent())return MMS_E_STALE;
    return PlanSignedSelectedMoveImpl(app,offset,out,includeUnchanged,&gesture);
}
MmsResult PlanSignedSelectedDeletion(MMDApp& app,std::shared_ptr<SelectedDeletion>& out,bool includeUnchanged) noexcept {
    out.reset();
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        if(found==states.end()) {if(includeUnchanged)out=std::make_shared<NegativeChange>(app);return MMS_OK;}
        const auto& state=found->second;
        if(!state.dragging.empty())return MMS_E_NOT_READY;
        auto keys=state.keys;
        keys.erase(std::remove_if(keys.begin(),keys.end(),[&](const Key& k){return k.selected && InActiveTimeline(app,k) && Current(app,k);}),keys.end());
        const bool changed=keys.size()!=state.keys.size();
        if(changed||includeUnchanged)out=std::make_shared<NegativeChange>(app,state,std::move(keys),nullptr,true,changed);
        return MMS_OK;
    });
}
namespace {
MmsResult ReplaceNegativeBoneRange(unsigned char* model, int first, int last,
    const std::vector<plugins::BoneMotionRangeTrack>& tracks, std::vector<Key>& next) {
        const auto& record=*mdl::Mdl(model);
        using Address=std::pair<int,int>;
        std::map<Address,Key> replacements;
        std::set<int> bones;
        for(const auto& track:tracks) {
            if (!record.boneTable || track.bone >= record.boneCount) return MMS_E_ARGUMENT;
            bones.insert(int(track.bone));
            for(uint32_t i=0;i<track.count;++i) {
                const auto& key=track.keys[i];
                Key row{model,record.boneTable,int(track.bone),key.frame};
                std::copy_n(key.position,3,row.values.begin());std::copy_n(key.rotation,4,row.values.begin()+3);
                std::copy_n(key.scale,9,row.values.begin()+7);
                if(!Valid(row.values,false))return MMS_E_ARGUMENT;
                authoring::NativeData native{};
                native.boneControlsPresent=native.scaleControlsPresent=(key.flags&MMS_MOTION_KEY_NATIVE_CONTROLS)!=0;
                native.physicsPresent=(key.flags&MMS_MOTION_KEY_PHYSICS_KNOWN)!=0;
                native.physicsDisabled=(key.flags&MMS_MOTION_KEY_PHYSICS_DISABLED)!=0;
                std::copy_n(key.interpolation,16,native.boneControls.begin());
                std::copy_n(key.scaleInterpolation,4,native.scaleControls.begin());
                row.author=authoring::Make(authoring::Family::Bone,
                    native.boneControlsPresent?authoring::Mode::Native:authoring::Mode::LegacyLinear,native);
                replacements.emplace(Address{row.target,row.frame},std::move(row));
            }
        }
        std::set<int> authored, changed;
        next.erase(std::remove_if(next.begin(),next.end(),[&](Key& key) {
            if(key.model!=model||key.identity!=record.boneTable||key.morph||!bones.count(key.target))return false;
            if(key.author&&key.author->Author())authored.insert(key.target);
            if(key.frame<first||key.frame>last)return false;
            const auto row=replacements.find({key.target,key.frame});
            if(row==replacements.end()){changed.insert(key.target);return true;}
            auto& incoming=row->second;
            const authoring::NativeData legacy{};
            const auto& oldNative=key.author?key.author->Native():legacy;
            const auto& newNative=incoming.author?incoming.author->Native():legacy;
            if(key.values!=incoming.values||!authoring::detail::SameNative(oldNative,newNative)) {
                changed.insert(key.target);
                key.values=incoming.values;key.author=std::move(incoming.author);
            }
            replacements.erase(row);
            return false;
        }),next.end());
        // A native range has no representation of a free incoming handle.
        // Preserve identity writes and refuse lossy changes to that track.
        for(int target:changed)if(authored.count(target))return MMS_E_UNSUPPORTED;
        for(auto& row:replacements) {
            if(authored.count(row.first.first))return MMS_E_UNSUPPORTED;
            next.push_back(std::move(row.second));
        }
        return MMS_OK;
}
}

MmsResult PlanBoneMotionRange(MMDApp& app,unsigned slot,int first,int last,
    const std::vector<plugins::BoneMotionRangeTrack>& tracks,bool needZeroTargets,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        static const std::vector<Key> empty;
        const auto& source=found==states.end()?empty:found->second.keys;
        if(found!=states.end()&&(!found->second.dragging.empty()||found->second.boundDrag))return MMS_E_BUSY;
        if(tracks.empty()) {
            if(needZeroTargets) {
                if(found==states.end())out=std::make_shared<NegativeChange>(app);
                else out=std::make_shared<NegativeChange>(app,found->second,source,nullptr,true,false);
            }
            return MMS_OK;
        }
        if(slot>=kModelSlotCount||!app.ModelSlot(slot))return MMS_E_NOT_READY;
        auto next=source;
        if (auto status = ReplaceNegativeBoneRange(app.ModelSlot(slot), first, last, tracks, next)) return status;
        const bool changed=!SameKeys(source,next);
        if(!changed&&!needZeroTargets)return MMS_OK;
        auto plan=found==states.end()?(changed?std::make_shared<NegativeChange>(app,std::move(next)):
            std::make_shared<NegativeChange>(app)):
            std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true,changed);
        if(changed)plan->RetainTargetModel(slot);
        out=std::move(plan);
        return MMS_OK;
    });
}

MmsResult PlanBoneMotionBatch(MMDApp& app, const std::vector<plugins::ModelBoneMotionRange>& ranges,
    bool needZeroTargets, std::uint64_t byteLimit, std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    return plugins::Boundary([&]() -> MmsResult {
        const auto found = states.find(&app);
        if (found != states.end() && (!found->second.dragging.empty() || found->second.boundDrag)) return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source = found == states.end() ? empty : found->second.keys;
        std::uint64_t incoming = 0;
        for (const auto& range : ranges) for (const auto& track : range.tracks) incoming += track.count;
        const auto existing = detail::RetainedKeyBytes(source);
        if (existing > byteLimit / 3 || incoming > (byteLimit - existing * 3) / (3 * (sizeof(Key) + 256)))
            return MMS_E_MEMORY;
        auto next = source;
        for (const auto& range : ranges) {
            if (range.slot >= kModelSlotCount || !app.ModelSlot(range.slot)) return MMS_E_STALE;
            if (auto status = ReplaceNegativeBoneRange(app.ModelSlot(range.slot), range.first, range.last, range.tracks, next))
                return status;
        }
        const bool changed = !SameKeys(source, next);
        if (!changed && !needZeroTargets) return MMS_OK;
        auto change = found == states.end() ? (changed ? std::make_shared<NegativeChange>(app, std::move(next)) :
            std::make_shared<NegativeChange>(app)) : std::make_shared<NegativeChange>(app, found->second,
                std::move(next), nullptr, false, changed);
        change->UseExplicitBoneRanges();
        if (changed) for (const auto& range : ranges) change->RetainTargetModel(range.slot);
        out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanCameraMotionRange(MMDApp& app,int first,int last,
    const std::vector<plugins::CameraMotionRangeKey>& keys,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(first>=0&&!needZeroTarget)return MMS_OK;
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        if(found!=states.end()&&(!found->second.dragging.empty()||found->second.boundDragOwned))return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source=found==states.end()?empty:found->second.keys;
        if(detail::RetainedKeyBytes(source)>byteLimit/3||keys.size()>byteLimit/(3*(sizeof(Key)+256)))
            return MMS_E_MEMORY;
        std::map<int,Key> replacements;
        for(const auto& key:keys) {
            if(key.frame>=0)break;
            Key row{nullptr,&app,2,key.frame};
            std::copy(key.values.begin(),key.values.end(),row.values.begin());
            if(key.frame<first||key.frame>last||!GlobalValid(row.values,2))return MMS_E_ARGUMENT;
            if(key.nativeControls) {
                authoring::NativeData native{};
                native.cameraControlsPresent=true;
                native.cameraControls=key.controls;
                row.author=authoring::Make(authoring::Family::Camera,authoring::Mode::Native,native);
            }
            if(!replacements.emplace(key.frame,std::move(row)).second)return MMS_E_ARGUMENT;
        }
        auto next=source;
        bool authored=false;
        next.erase(std::remove_if(next.begin(),next.end(),[&](Key& key) {
            if(key.model||key.identity!=&app||key.target!=2)return false;
            if(key.author&&key.author->Semantics()==authoring::Mode::Authored)authored=true;
            if(key.frame<first||key.frame>last)return false;
            const auto replacement=replacements.find(key.frame);
            if(replacement==replacements.end())return true;
            const auto& value=replacement->second;
            auto values=value.values;
            if(key.values[9]==-1&&values[9]==-1)values[10]=key.values[10];
            if (key.values!=values || !authoring::Same(key.author,value.author)) {
                key.values=values;
                key.author=value.author;
            }
            replacements.erase(replacement);
            return false;
        }),next.end());
        for(auto& item:replacements)next.push_back(std::move(item.second));
        const bool changed=!SameKeys(source,next);
        if(changed&&authored)return MMS_E_UNSUPPORTED;
        if(!changed&&!needZeroTarget)return MMS_OK;
        auto plan=found==states.end()?(changed?std::make_shared<NegativeChange>(app,std::move(next)):
            std::make_shared<NegativeChange>(app)):
            std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true,changed);
        plan->UseCameraRange(first,last);
        out=std::move(plan);
        return MMS_OK;
    });
}
MmsResult PlanCameraPoseRegistration(MMDApp& app, const std::array<double,11>& values, std::uint32_t fields,
    std::uint64_t byteLimit, std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    const auto frame = app.CurrentFrame();
    if (frame >= 0 || frame < frame_limits::minimum || !fields || (fields >> values.size())) return MMS_E_ARGUMENT;
    constexpr auto camera = int(Global::Camera);
    return plugins::Boundary([&]() -> MmsResult {
        const auto found = states.find(&app);
        if (found != states.end() && (!found->second.dragging.empty() || found->second.boundDragOwned)) return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source = found == states.end() ? empty : found->second.keys;
        if (detail::RetainedKeyBytes(source) > byteLimit / 3) return MMS_E_MEMORY;
        const auto before = GlobalPose(&app, camera);
        const auto update = [&](Values& target) {
            for (size_t i = 0; i < values.size(); ++i) if (fields & (1u << i)) target[i] = values[i];
        };
        auto after = before;
        update(after);
        const auto valid = [=](const Values& pose) {
            const auto distance = float(pose[6]);
            return GlobalValid(pose, camera) && pose[7] >= 1 && pose[7] <= 179 &&
                (!pose[8] || (distance && std::isfinite(-2.f / distance)));
        };
        if (!valid(after)) return MMS_E_ARGUMENT;
        size_t slot = source.size();
        const Key* successor = nullptr;
        for (size_t i = 0; i < source.size(); ++i) {
            const auto& row = source[i];
            if (row.model || row.identity != &app || row.target != camera) continue;
            if (row.frame == frame) slot = i;
            if (row.frame > frame && (!successor || row.frame < successor->frame)) successor = &row;
        }
        // A free curve owns its incoming interval and both endpoints. Legacy
        // pose fields cannot reconcile that curve when edited inside it.
        const auto authored = [](const Key& row) { return row.author && row.author->Semantics() == authoring::Mode::Authored; };
        if ((slot < source.size() && authored(source[slot])) || (successor && authored(*successor))) return MMS_E_UNSUPPORTED;
        auto target = source;
        if (slot == source.size()) target.push_back(Key{nullptr, &app, camera, frame, false, false, after});
        else update(target[slot].values);
        if (!valid(target[slot].values)) return MMS_E_ARGUMENT;
        const bool changed = !SameKeys(source, target);
        if (!changed && before == after) return MMS_OK;
        auto plan = found == states.end() ? std::make_shared<NegativeChange>(app, std::move(target)) :
            std::make_shared<NegativeChange>(app, found->second, std::move(target), nullptr, true, changed);
        plan->UseCameraRegistration(frame, before, after);
        if (plan->RetainedBytes() > byteLimit) return MMS_E_MEMORY;
        out = std::move(plan);
        return MMS_OK;
    });
}
MmsResult PlanEnvironmentMotionRange(MMDApp& app,curve_host::Kind kind,int first,int last,
    const std::vector<plugins::EnvironmentMotionRangeKey>& keys,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(first>=0&&!needZeroTarget)return MMS_OK;
    const int target=EnvironmentTarget(kind);
    if(!target)return MMS_E_ARGUMENT;
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        if(found!=states.end()&&(!found->second.dragging.empty()||found->second.boundDragOwned))return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source=found==states.end()?empty:found->second.keys;
        if(detail::RetainedKeyBytes(source)>byteLimit/3||keys.size()>byteLimit/(3*(sizeof(Key)+256)))
            return MMS_E_MEMORY;
        std::map<int,Key> replacements;
        for(const auto& input:keys){
            if(input.frame>=0)break;
            Key row{nullptr,&app,target,input.frame};
            std::copy(input.values.begin(),input.values.end(),row.values.begin());
            if(input.frame<first||input.frame>last||!GlobalValid(row.values,target))return MMS_E_ARGUMENT;
            if(!replacements.emplace(row.frame,std::move(row)).second)return MMS_E_ARGUMENT;
        }
        const auto matches=[&](const Key& key){
            return !key.model&&key.identity==&app&&key.target==target&&key.frame<0;
        };
        const auto authored=[](const Key& key){return key.author&&key.author->Semantics()==authoring::Mode::Authored;};
        bool authorsRemoved=false;
        auto next=source;
        next.erase(std::remove_if(next.begin(),next.end(),[&](Key& key){
            if(!matches(key)||key.frame<first||key.frame>last)return false;
            const auto replacement=replacements.find(key.frame);
            if(replacement==replacements.end()){
                authorsRemoved|=authored(key);
                return true;
            }
            if(key.values!=replacement->second.values){
                authorsRemoved|=authored(key);
                key.values=replacement->second.values;
            }
            replacements.erase(replacement);
            return false;
        }),next.end());
        if(authorsRemoved)return MMS_E_UNSUPPORTED;
        for(auto& row:replacements)next.push_back(std::move(row.second));
        const bool changed=!SameKeys(source,next);
        if(!changed&&!needZeroTarget)return MMS_OK;
        if(changed&&std::any_of(source.begin(),source.end(),[&](const Key& key){return matches(key)&&authored(key);})){
            // The authored endpoint owns the interval entering it. Preserve
            // that interval's extent even when an adjacent native key changes.
            const auto orderedFrames=[&](const std::vector<Key>& rows){
                std::vector<int> frames;
                for(const auto& key:rows)if(matches(key))frames.push_back(key.frame);
                std::sort(frames.begin(),frames.end());
                return frames;
            };
            const auto before=orderedFrames(source),after=orderedFrames(next);
            const auto predecessor=[](const std::vector<int>& frames,int frame){
                const auto at=std::lower_bound(frames.begin(),frames.end(),frame);
                return at==frames.begin()?frame:*std::prev(at);
            };
            for(const auto& key:source)
                if(matches(key)&&authored(key)&&predecessor(before,key.frame)!=predecessor(after,key.frame))
                    return MMS_E_UNSUPPORTED;
        }
        auto plan=found==states.end()?(changed?std::make_shared<NegativeChange>(app,std::move(next)):
            std::make_shared<NegativeChange>(app)):
            std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true,changed);
        plan->UseGlobalRange();
        out=std::move(plan);
        return MMS_OK;
    });
}
MmsResult PlanAccessoryMotionRange(MMDApp& app,unsigned slot,int first,int last,
    const std::vector<plugins::AccessoryMotionRangeKey>& keys,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(slot>=255||first<frame_limits::minimum||last>=0||(first<0&&last<first))return MMS_E_ARGUMENT;
    const auto* identity=app.AccessorySlot(slot);
    if(!identity)return MMS_E_NOT_FOUND;
    if(first>=0&&!needZeroTarget)return MMS_OK;
    const int target=1000+int(slot);
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        if(found!=states.end()&&(!found->second.dragging.empty()||found->second.boundDragOwned))return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source=found==states.end()?empty:found->second.keys;
        const auto allowance=byteLimit/3;
        const auto sourceBytes=detail::RetainedKeyBytes(source);
        if(sourceBytes>allowance||keys.size()>(allowance-sourceBytes)/(sizeof(Key)+256))return MMS_E_MEMORY;
        std::map<int,Key> replacements;
        for(const auto& input:keys) {
            if(input.frame>=0)break;
            Key row{nullptr,identity,target,input.frame};
            std::copy(input.values.begin(),input.values.end(),row.values.begin());
            if(row.frame<first||row.frame>last||!GlobalValid(row.values,target)||
                !replacements.emplace(row.frame,std::move(row)).second)return MMS_E_ARGUMENT;
        }
        const auto matches=[&](const Key& key) {
            return !key.model&&!key.morph&&key.identity==identity&&key.target==target&&key.frame<0;
        };
        const auto hasAuthor=[](const Key& key) {
            return key.author&&key.author->Semantics()==authoring::Mode::Authored;
        };
        bool editsAuthor=false;
        auto next=source;
        next.erase(std::remove_if(next.begin(),next.end(),[&](Key& key) {
            if(!matches(key)||key.frame<first||key.frame>last)return false;
            const auto replacement=replacements.find(key.frame);
            if(replacement==replacements.end()) {
                editsAuthor|=hasAuthor(key);
                return true;
            }
            auto values=replacement->second.values;
            if(key.values[10]==-1&&values[10]==-1)values[11]=key.values[11];
            if(key.values!=values) {
                editsAuthor|=hasAuthor(key);
                key.values=values;
            }
            replacements.erase(replacement);
            return false;
        }),next.end());
        if(editsAuthor)return MMS_E_UNSUPPORTED;
        for(auto& row:replacements)next.push_back(std::move(row.second));
        const bool changed=!SameKeys(source,next);
        if(!changed&&!needZeroTarget)return MMS_OK;
        if(changed&&std::any_of(source.begin(),source.end(),[&](const Key& key){return matches(key)&&hasAuthor(key);})) {
            const auto ordered=[&](const std::vector<Key>& rows) {
                std::vector<const Key*> track;
                for(const auto& row:rows)if(matches(row))track.push_back(&row);
                std::sort(track.begin(),track.end(),[](const Key* a,const Key* b){return a->frame<b->frame;});
                return track;
            };
            const auto before=ordered(source),after=ordered(next);
            const auto predecessor=[](const std::vector<const Key*>& rows,int frame) -> const Key* {
                const auto at=std::lower_bound(rows.begin(),rows.end(),frame,
                    [](const Key* row,int frame){return row->frame<frame;});
                return at==rows.begin()?nullptr:*std::prev(at);
            };
            // The authored interval owns its entering boundary as well as the
            // destination. Leave the adjacent authored segment intact.
            for(const auto* key:before)if(hasAuthor(*key)) {
                const auto* old=predecessor(before,key->frame);
                const auto* updated=predecessor(after,key->frame);
                if(bool(old)!=bool(updated)||(old&&!SameAuthoredKey(*old,*updated)))return MMS_E_UNSUPPORTED;
            }
        }
        auto plan=found==states.end()?(changed?std::make_shared<NegativeChange>(app,std::move(next)):
            std::make_shared<NegativeChange>(app)):
            std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true,changed);
        plan->UseAccessoryRange(slot,first,last);
        if(plan->RetainedBytes()>byteLimit)return MMS_E_MEMORY;
        out=std::move(plan);
        return MMS_OK;
    });
}
namespace {
using RemovedModelParents = std::array<bool,kModelSlotCount>;

bool IsRemovedModelParent(const RemovedModelParents& removed,double slot) noexcept {
    return Integer(slot,0,removed.size()-1) && removed[static_cast<unsigned>(slot)];
}

int ParentModelLane(const Key& key,const MMDApp& app) noexcept {
    if(key.model)return key.target<=-1000000?0:-1;
    if(key.target==2&&key.identity==&app)return 9;
    if(key.target>=1000&&key.target<1255&&key.identity)return 10;
    return -1;
}

authoring::Ptr DetachAuthoredParents(const authoring::Ptr& author,const RemovedModelParents& removed,
    unsigned modelLane) {
    if(!author||!author->Author())return author;
    const auto family=modelLane==9?authoring::Family::Camera:authoring::Family::Accessory;
    if(author->FamilyKind()!=family)throw std::invalid_argument("negative author parent family");
    const auto& source=author->Author()->Data();
    if(source.valueOverrides)return author;
    const auto& models=source.lanes[modelLane].track.keys;
    const auto& bones=source.lanes[modelLane+1].track.keys;
    const auto detached=[&](double model) {
        return IsRemovedModelParent(removed,sampling::detail::GlobalBound(family,modelLane,model));
    };
    if(std::none_of(models.begin(),models.end(),[&](const auto& key){return detached(key.value);}))return author;

    auto updated=source;
    for(auto& key:updated.lanes[modelLane].track.keys)if(detached(key.value))key.value=-1;
    std::vector<animation_curve::Key> mapped;
    if(models.size()>mapped.max_size()-bones.size())throw std::length_error("negative author parent points");
    mapped.reserve(models.size()+bones.size());
    size_t mi=0,bi=0;
    double model=models.front().value,bone=bones.front().value;
    bool boneChanged=false;
    // A model switch alone can detach the previous bone, or restore the
    // original bone on a surviving model. Always sample both original lanes.
    while(mi<models.size()||bi<bones.size()) {
        const int frame=mi==models.size()?bones[bi].frame:bi==bones.size()?models[mi].frame:
            (std::min)(models[mi].frame,bones[bi].frame);
        if(mi<models.size()&&models[mi].frame==frame)model=models[mi++].value;
        const bool existing=bi<bones.size()&&bones[bi].frame==frame;
        animation_curve::Key key{};
        if(existing){key=bones[bi++];bone=key.value;}
        const double value=detached(model)?0:bone;
        boneChanged|=value!=bone;
        if(!existing&&!mapped.empty()&&mapped.back().value==value)continue;
        key.frame=frame;key.value=value;
        if(!existing) {
            key.interpolation=animation_curve::Interpolation::Step;
            key.tangent=animation_curve::Tangent::Free;
            if(bi&&bi<bones.size()){
                key.inWeight=bones[bi].inWeight;
                key.outWeight=bones[bi-1].outWeight;
            }
        }
        // Additional step boundaries can turn an unused endpoint handle into
        // an interval handle. Only its newly invalid weight needs adjustment.
        if(!mapped.empty()&&mapped.back().outWeight+key.inWeight>.9999)
            mapped.back().outWeight=key.inWeight=1./3;
        mapped.push_back(key);
    }
    if(boneChanged)updated.lanes[modelLane+1].track.keys=std::move(mapped);
    return authoring::Make(family,authoring::Mode::Authored,author->Native(),authoring::Freeze(updated));
}

class ModelParentRemoval final : public plugins::HistoryChange,
    public std::enable_shared_from_this<ModelParentRemoval> {
public:
    enum class Rows { Live, Undo, Redo };
    struct Location {
        Rows rows;
        size_t snapshot=0;

        auto Order() const noexcept {return std::tie(rows,snapshot);}
        std::vector<Key>* Find(State& state) const noexcept {
            if(rows==Rows::Live)return &state.keys;
            auto& history=rows==Rows::Undo?state.undo:state.redo;
            return snapshot<history.size()?&history[snapshot].keys:nullptr;
        }
    };
    struct Row {
        const unsigned char* model;
        const void* identity;
        int target,frame;

        bool Before(const Row& other) const noexcept {
            if(model!=other.model)return std::less<const unsigned char*>{}(model,other.model);
            if(identity!=other.identity)return std::less<const void*>{}(identity,other.identity);
            return std::tie(target,frame)<std::tie(other.target,other.frame);
        }
        bool Matches(const Key& key) const noexcept {
            return model==key.model&&identity==key.identity&&target==key.target&&frame==key.frame&&!key.morph;
        }
    };
    struct SelectorOwner {
        unsigned slot;
        const unsigned char* model;
        MmsId id;
        const void* bones;
        const void* order;
        std::uint32_t count;

        bool IsCurrent(const MMDApp& app) const noexcept {
            if(app.ModelSlot(slot)!=model||!plugins::SceneObjectPresent(model,id))return false;
            const auto& record=*mdl::Mdl(model);
            return record.boneTable==bones&&record.boneOrderTable==order&&record.boneOrderCount==count;
        }
    };
    struct Binding {
        double model,bone;
        authoring::Ptr author;
        authoring::Ptr zeroIncoming;
        bool Matches(const Key& key) const noexcept {
            const unsigned lane=key.model?0u:key.target==2?9u:10u;
            return key.values[lane]==model&&key.values[lane+1]==bone&&
                authoring::Same(key.author,author)&&authoring::Same(key.zeroIncoming,zeroIncoming);
        }
        void Publish(Key& key) const noexcept {
            const unsigned lane=key.model?0u:key.target==2?9u:10u;
            key.values[lane]=model;key.values[lane+1]=bone;key.author=author;key.zeroIncoming=zeroIncoming;
        }
    };
    struct Patch {
        Location location;
        Row row;
        Binding before,after;
    };
    MMDApp& app;
    const std::uint64_t scene;
    const std::shared_ptr<const char> lifetime;
    const bool scrubPrivateHistory;
    const std::uint64_t capturedGeneration,capturedLegacySerial;
    const size_t capturedUndoCount,capturedRedoCount;
    std::vector<Patch> patches;
    std::vector<SelectorOwner> selectorOwners;

    ModelParentRemoval(MMDApp& app,const State& state,bool scrubPrivateHistory)
        : app(app),scene(app.SceneGeneration()),lifetime(state.lifetime),scrubPrivateHistory(scrubPrivateHistory),
          capturedGeneration(state.keysGeneration),capturedLegacySerial(state.legacySerial),
          capturedUndoCount(state.undo.size()),capturedRedoCount(state.redo.size()) {}

    State* Live() const noexcept {
        if(app.SceneGeneration()!=scene)return nullptr;
        const auto found=states.find(&app);
        return found!=states.end()&&found->second.lifetime==lifetime?&found->second:nullptr;
    }
    bool OwnersCurrent() const noexcept {
        return std::all_of(selectorOwners.begin(),selectorOwners.end(),
            [&](const auto& owner){return owner.IsCurrent(app);});
    }

    struct Candidate final : plugins::PreparedHistoryChange {
        struct Match {
            std::vector<Key>* source=nullptr;
            size_t index=0;
        };
        std::shared_ptr<const ModelParentRemoval> owner;
        std::vector<Match> matches;
        std::uint64_t generation=0,legacySerial=0;
        size_t undoCount=0,redoCount=0;
        bool forward,consumed=false;
        Candidate(std::shared_ptr<const ModelParentRemoval> owner,bool forward)
            : owner(std::move(owner)),forward(forward) {}
        bool IsCurrent() const noexcept override {
            auto* state=owner->Live();
            if(consumed||!state||state->keysGeneration!=generation||!state->dragging.empty()||
                state->boundDragOwned||!owner->OwnersCurrent())return false;
            if(owner->scrubPrivateHistory&&(state->legacySerial!=legacySerial||
                state->undo.size()!=undoCount||state->redo.size()!=redoCount))return false;
            for(size_t i=0;i<matches.size();++i) {
                const auto& match=matches[i];
                const auto& patch=owner->patches[i];
                if(!match.source||patch.location.Find(*state)!=match.source||match.index>=match.source->size())return false;
                const auto& key=(*match.source)[match.index];
                if(!patch.row.Matches(key)||!(forward?patch.before:patch.after).Matches(key))return false;
            }
            return true;
        }
        void Publish() noexcept override {
            if(!IsCurrent())std::terminate();
            auto& state=*owner->Live();
            for(size_t i=0;i<matches.size();++i){
                const auto& match=matches[i];
                const auto& patch=owner->patches[i];
                (forward?patch.after:patch.before).Publish((*match.source)[match.index]);
            }
            ++state.keysGeneration;
            consumed=true;
        }
    };

    MmsResult Prepare(bool forward,std::unique_ptr<plugins::PreparedHistoryChange>& out) override {
        out.reset();
        return plugins::Boundary([&]() -> MmsResult {
            if(!forward&&scrubPrivateHistory)return MMS_E_UNSUPPORTED;
            auto* state=Live();
            if(!state||!OwnersCurrent())return MMS_E_STALE;
            if(scrubPrivateHistory&&(state->keysGeneration!=capturedGeneration||
                state->legacySerial!=capturedLegacySerial||state->undo.size()!=capturedUndoCount||
                state->redo.size()!=capturedRedoCount))return MMS_E_STALE;
            if(!state->dragging.empty()||state->boundDragOwned)return MMS_E_BUSY;
            if(state->keysGeneration==UINT64_MAX)return MMS_E_NOT_READY;
            constexpr std::uint64_t workspaceLimit=64ull*1024*1024;
            constexpr auto maxMatches=(workspaceLimit-sizeof(Candidate))/sizeof(Candidate::Match);
            if(patches.size()>maxMatches)return MMS_E_MEMORY;
            auto next=std::make_unique<Candidate>(shared_from_this(),forward);
            next->generation=state->keysGeneration;
            next->legacySerial=state->legacySerial;
            next->undoCount=state->undo.size();
            next->redoCount=state->redo.size();
            next->matches.resize(patches.size());
            if(next->matches.capacity()>maxMatches)return MMS_E_MEMORY;
            for(auto first=patches.begin();first!=patches.end();) {
                const auto location=first->location;
                auto* source=location.Find(*state);
                if(!source)return MMS_E_STALE;
                auto last=first+1;
                while(last!=patches.end()&&last->location.Order()==location.Order())++last;
                for(size_t i=0;i<source->size();++i){
                    const auto& key=(*source)[i];
                    if(key.frame>=0||key.morph||ParentModelLane(key,app)<0)continue;
                    const Row row{key.model,key.identity,key.target,key.frame};
                    const auto patch=std::lower_bound(first,last,row,
                        [](const Patch& value,const Row& row){return value.row.Before(row);});
                    if(patch==last||!patch->row.Matches(key))continue;
                    auto& match=next->matches[patch-patches.begin()];
                    if(match.source)return MMS_E_STALE;
                    match={source,i};
                }
                first=last;
            }
            if(!next->IsCurrent())return MMS_E_STALE;
            out=std::move(next);return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        auto bytes=detail::AddBytes(sizeof(*this)+authoring::detail::sharedOverhead,patches.capacity()*sizeof(Patch));
        bytes=detail::AddBytes(bytes,selectorOwners.capacity()*sizeof(SelectorOwner));
        for(const auto& patch:patches){
            bytes=detail::AddBytes(bytes,authoring::RetainedBytes(patch.before.author));
            if(patch.before.author!=patch.after.author)
                bytes=detail::AddBytes(bytes,authoring::RetainedBytes(patch.after.author));
            if(patch.before.zeroIncoming!=patch.after.zeroIncoming) {
                bytes=detail::AddBytes(bytes,authoring::RetainedBytes(patch.before.zeroIncoming));
                bytes=detail::AddBytes(bytes,authoring::RetainedBytes(patch.after.zeroIncoming));
            }
        }
        return bytes;
    }
    bool RequiresPhysicsReset() const noexcept override {return !selectorOwners.empty();}
};
}

std::shared_ptr<plugins::HistoryChange> CaptureModelParentRemoval(MMDApp& app,
    const std::vector<unsigned>& removedModelSlots,bool scrubPrivateHistory) {
    if(removedModelSlots.empty())return {};
    RemovedModelParents removed{};
    for(const auto slot:removedModelSlots){
        if(slot>=removed.size()||removed[slot])throw std::invalid_argument("removed model parent slot");
        removed[slot]=true;
    }
    const auto found=states.find(&app);
    if(found==states.end())return {};
    std::map<const unsigned char*,unsigned> survivingSlots;
    for(unsigned slot=0;slot<removed.size();++slot)
        if(!removed[slot]&&app.ModelSlot(slot))survivingSlots.emplace(app.ModelSlot(slot),slot);
    std::array<bool,kModelSlotCount> guarded{};
    std::shared_ptr<ModelParentRemoval> result;
    const auto plan=[&]() -> ModelParentRemoval& {
        if(!result)result=std::make_shared<ModelParentRemoval>(app,found->second,scrubPrivateHistory);
        return *result;
    };
    std::map<authoring::Ptr,authoring::Ptr> rewrites;
    const auto collect=[&](ModelParentRemoval::Location location,const std::vector<Key>& keys){
        for(const auto& key:keys){
            if(key.frame>=0||key.morph)continue;
            const auto lane=ParentModelLane(key,app);
            if(lane<0)continue;
            const ModelParentRemoval::Row row{key.model,key.identity,key.target,key.frame};
            if(!key.model){
                const bool detach=IsRemovedModelParent(removed,key.values[lane]);
                const auto rewrite=[&](const authoring::Ptr& author) {
                    if(!scrubPrivateHistory||!author||!author->Author())
                        return DetachAuthoredParents(author,removed,lane);
                    auto [entry,inserted]=rewrites.try_emplace(author);
                    if(inserted)entry->second=DetachAuthoredParents(author,removed,lane);
                    return entry->second;
                };
                auto updated=rewrite(key.author);
                auto tail=rewrite(key.zeroIncoming);
                if(!detach&&updated==key.author&&tail==key.zeroIncoming)continue;
                plan().patches.push_back({location,row,{key.values[lane],key.values[lane+1],key.author,key.zeroIncoming},
                    {detach?-1.:key.values[lane],detach?0.:key.values[lane+1],std::move(updated),std::move(tail)}});
                continue;
            }
            if(key.target>-1000000||!IsRemovedModelParent(removed,key.values[0]))continue;
            const auto owner=survivingSlots.find(key.model);
            if(owner==survivingSlots.end())continue;
            const auto& model=*mdl::Mdl(key.model);
            if(key.identity!=model.boneTable||std::int64_t(-1000000)-key.target>=model.boneOrderCount)continue;
            if(!model.boneOrderTable)throw std::invalid_argument("negative model parent table");
            auto& change=plan();
            const unsigned slot=owner->second;
            if(!guarded[slot]){
                change.selectorOwners.push_back({slot,key.model,plugins::SceneObjectIdentity(key.model).id,
                    model.boneTable,model.boneOrderTable,model.boneOrderCount});
                guarded[slot]=true;
            }
            change.patches.push_back({location,row,{key.values[0],key.values[1],key.author,key.zeroIncoming},
                {-1,0,key.author,key.zeroIncoming}});
        }
    };
    collect({ModelParentRemoval::Rows::Live},found->second.keys);
    if(scrubPrivateHistory){
        for(size_t i=0;i<found->second.undo.size();++i)
            collect({ModelParentRemoval::Rows::Undo,i},found->second.undo[i].keys);
        for(size_t i=0;i<found->second.redo.size();++i)
            collect({ModelParentRemoval::Rows::Redo,i},found->second.redo[i].keys);
    }
    if(result)std::sort(result->patches.begin(),result->patches.end(),
        [](const auto& a,const auto& b){
            if(a.location.Order()!=b.location.Order())return a.location.Order()<b.location.Order();
            return a.row.Before(b.row);
        });
    return result;
}

static bool RememberCameraParents(MMDApp& app,const Key& key,std::array<bool,kModelSlotCount>& parents) {
    const auto remember=[&](double model,double bone){
        if(model==-1)return true;
        if(!Integer(model,0,kModelSlotCount-1)||!Integer(bone,0,frame_limits::maximum))return false;
        const auto slot=unsigned(model);
        const auto* record=mdl::Mdl(app.ModelSlot(slot));
        if(!record||!record->boneTable||bone>=record->boneCount)return false;
        parents[slot]=true;
        return true;
    };
    if(!remember(key.values[9],key.values[10]))return false;
    if(!key.author||!key.author->Author()||key.author->Author()->Data().valueOverrides)return true;
    const auto& lanes=key.author->Author()->Data().lanes;
    const auto& models=lanes[9].track.keys;
    const auto& bones=lanes[10].track.keys;
    std::size_t mi=0,bi=0;
    double model=models.front().value,bone=bones.front().value;
    const auto pair=[&]{
        using sampling::detail::GlobalBound;
        return remember(GlobalBound(authoring::Family::Camera,9,model),GlobalBound(authoring::Family::Camera,10,bone));
    };
    if(!pair())return false;
    // Step lanes change independently; merge the union of their
    // frames and validate each reachable pair, including clamps.
    while(mi<models.size()||bi<bones.size()){
        const auto frame=mi==models.size()?bones[bi].frame:bi==bones.size()?models[mi].frame:
            (std::min)(models[mi].frame,bones[bi].frame);
        if(mi<models.size()&&models[mi].frame==frame)model=models[mi++].value;
        if(bi<bones.size()&&bones[bi].frame==frame)bone=bones[bi++].value;
        if(!pair())return false;
    }
    return true;
}

MmsResult PlanCameraAuthorEdit(MMDApp& app,const std::vector<plugins::NegativeCameraAuthorEdit>& edits,
    std::uint64_t byteLimit,std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(edits.empty())return MMS_OK;
    struct Patch { std::size_t slot; Key key; };
    return plugins::Boundary([&]() -> MmsResult {
        if(edits.size()>byteLimit/(sizeof(Patch)+sizeof(std::size_t)))return MMS_E_MEMORY;
        int previous=frame_limits::minimum-1;
        for(const auto& edit:edits){
            if(edit.frame<=previous||edit.frame>=0)return MMS_E_ARGUMENT;
            if(edit.curves&&edit.curves->Data().family!=authoring::Family::Camera)return MMS_E_ARGUMENT;
            previous=edit.frame;
        }
        const auto found=states.find(&app);
        if(found==states.end())return MMS_E_NOT_FOUND;
        if(!found->second.dragging.empty()||found->second.boundDragOwned)return MMS_E_BUSY;
        const auto& source=found->second.keys;
        std::vector<std::size_t> slots(edits.size(),source.size());
        for(std::size_t i=0;i<source.size();++i){
            const auto& key=source[i];
            if(key.model||key.identity!=&app||key.target!=2)continue;
            const auto edit=std::lower_bound(edits.begin(),edits.end(),key.frame,
                [](const plugins::NegativeCameraAuthorEdit& value,int frame){return value.frame<frame;});
            if(edit==edits.end()||edit->frame!=key.frame)continue;
            auto& slot=slots[edit-edits.begin()];
            if(slot!=source.size())return MMS_E_ARGUMENT;
            slot=i;
        }
        if(std::find(slots.begin(),slots.end(),source.size())!=slots.end())return MMS_E_NOT_FOUND;

        std::array<bool,kModelSlotCount> parents{};
        const auto rememberKey=[&](const Key& key){return RememberCameraParents(app,key,parents);};

        auto temporary=std::uint64_t(slots.capacity())*sizeof(slots[0]);
        std::vector<Patch> patches;
        patches.reserve(edits.size());
        temporary=detail::AddBytes(temporary,std::uint64_t(patches.capacity())*sizeof(Patch));
        const auto before=detail::RetainedKeyBytes(source);
        auto after=before;
        for(std::size_t i=0;i<edits.size();++i){
            const auto& edit=edits[i];
            const auto& old=source[slots[i]];
            auto key=old;
            const auto native=old.author?old.author->Native():authoring::NativeData{};
            if(edit.curves){
                std::copy(edit.values.begin(),edit.values.end(),key.values.begin());
                if(old.values[9]==-1&&key.values[9]==-1)key.values[10]=old.values[10];
                if(!GlobalValid(key.values,2))return MMS_E_ARGUMENT;
                const auto distance=float(key.values[6]);
                if(key.values[8]&&(!distance||!std::isfinite(-2.f/distance)))return MMS_E_ARGUMENT;
                key.author=authoring::Make(authoring::Family::Camera,authoring::Mode::Authored,native,edit.curves);
                sampling::Result endpoint;
                if(!sampling::Point(authoring::Family::Camera,key,endpoint))return MMS_E_ARGUMENT;
                for(unsigned lane=0;lane<8;++lane)if(float(key.values[lane])!=float(endpoint.values[lane]))return MMS_E_ARGUMENT;
                if(key.values[8]!=endpoint.values[8]||key.values[9]!=endpoint.values[9]||
                   (key.values[9]!=-1&&key.values[10]!=endpoint.values[10]))return MMS_E_ARGUMENT;
            }else if(old.author&&old.author->Semantics()==authoring::Mode::Authored){
                key.author=native.cameraControlsPresent?
                    authoring::Make(authoring::Family::Camera,authoring::Mode::Native,native):authoring::Ptr{};
            }
            if(detail::SameKeyData(old,key))continue;
            if(before>byteLimit)return MMS_E_MEMORY;
            after=detail::AddBytes(after-authoring::RetainedBytes(old.author),authoring::RetainedBytes(key.author));
            if(!rememberKey(old)||!rememberKey(key))return MMS_E_ARGUMENT;
            patches.push_back({slots[i],std::move(key)});
        }
        if(patches.empty())return MMS_OK;
        if(detail::AddBytes(detail::AddBytes(before,after),temporary)>byteLimit)return MMS_E_MEMORY;
        auto next=source;
        for(auto& patch:patches)next[patch.slot]=std::move(patch.key);
        auto plan=std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true);
        plan->UseParentedAuthorEdit(parents);
        if(plan->RetainedBytes()>byteLimit)return MMS_E_MEMORY;
        out=std::move(plan);
        return MMS_OK;
    });
}
namespace {
struct AccessoryAuthorParents {
    const MMDApp& app;
    std::array<bool,kModelSlotCount> slots{};

    bool Remember(double model,double bone) {
        if(model==-1)return true;
        if(!Integer(model,0,kModelSlotCount-1)||!Integer(bone,0,frame_limits::maximum))return false;
        const auto slot=static_cast<unsigned>(model);
        const auto* record=mdl::Mdl(app.ModelSlot(slot));
        if(!record||!record->boneTable||bone>=record->boneCount)return false;
        slots[slot]=true;
        return true;
    }

    bool Visit(const authoring::Ptr& author,bool requireLive=true) {
        if(!author||!author->Author())return true;
        if(author->FamilyKind()!=authoring::Family::Accessory)return false;
        const auto& lanes=author->Author()->Data().lanes;
        struct Visitor {AccessoryAuthorParents& parents;bool requireLive;bool valid=true;};
        Visitor visitor{*this,requireLive};
        return accessory_key_sampling::VisitAuthoredParents(lanes[10].track,lanes[11].track,&visitor,
            [](void* opaque,int model,int bone) {
                auto& visitor=*static_cast<Visitor*>(opaque);
                bool live=visitor.parents.Remember(model,bone);
                if(visitor.requireLive&&!live)visitor.valid=false;
            })&&visitor.valid;
    }

    void Retain(const authoring::Ptr& author) { Visit(author,false); }

    bool Remember(const Key& key) {
        return Remember(key.values[10],key.values[11])&&Visit(key.author);
    }
};

template<class Edit>
MmsResult PlanScalarAuthorEdit(MMDApp& app,int target,const void* identity,
    const std::vector<Edit>& edits,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(edits.empty())return MMS_OK;
    const auto family=GlobalFamily(target);
    const bool accessory=family==authoring::Family::Accessory;
    const auto lanes=authoring::detail::LaneCount(family);
    struct Patch {std::size_t index;Key key;};
    return plugins::Boundary([&]() -> MmsResult {
        if(edits.size()>byteLimit/(sizeof(Patch)+sizeof(std::size_t)))return MMS_E_MEMORY;
        int previous=frame_limits::minimum-1;
        for(const auto& edit:edits) {
            if(edit.frame<=previous||edit.frame>=0||edit.mode>2||bool(edit.curves)!=(edit.mode==2)||
                (edit.curves&&edit.curves->Data().family!=family))return MMS_E_ARGUMENT;
            previous=edit.frame;
        }
        const auto found=states.find(&app);
        if(found==states.end())return MMS_E_NOT_FOUND;
        if(!found->second.dragging.empty()||found->second.boundDragOwned)return MMS_E_BUSY;
        const auto& source=found->second.keys;
        const auto belongs=[&](const Key& key) {
            return !key.model&&key.identity==identity&&key.target==target&&key.frame<0;
        };
        const auto native=[](const Key& key) {
            return key.author&&key.author->Semantics()==authoring::Mode::Native;
        };
        std::vector<std::size_t> slots(edits.size(),source.size());
        std::size_t trackCount=0;
        for(std::size_t i=0;i<source.size();++i) {
            const auto& key=source[i];
            if(!belongs(key))continue;
            ++trackCount;
            const auto edit=std::lower_bound(edits.begin(),edits.end(),key.frame,
                [](const auto& row,int frame){return row.frame<frame;});
            if(edit==edits.end()||edit->frame!=key.frame)continue;
            auto& slot=slots[edit-edits.begin()];
            if(slot!=source.size())return MMS_E_ARGUMENT;
            slot=i;
        }
        if(std::find(slots.begin(),slots.end(),source.size())!=slots.end())return MMS_E_NOT_FOUND;
        std::vector<std::size_t> ordered;
        const auto sortTrack=[&] {
            ordered.reserve(trackCount);
            for(std::size_t i=0;i<source.size();++i)if(belongs(source[i]))ordered.push_back(i);
            std::sort(ordered.begin(),ordered.end(),[&](auto a,auto b){return source[a].frame<source[b].frame;});
        };
        if(accessory) {
            if(trackCount>byteLimit/sizeof(std::size_t))return MMS_E_MEMORY;
            sortTrack();
        }

        const auto before=detail::RetainedKeyBytes(source);
        auto after=before;
        AccessoryAuthorParents parents{app};
        std::vector<Patch> patches;
        patches.reserve(edits.size());
        for(std::size_t i=0;i<edits.size();++i) {
            const auto& edit=edits[i];
            const auto index=slots[i];
            const auto& old=source[index];
            auto key=old;
            switch(edit.mode) {
            case 0:key.author.reset();break;
            case 1:
                if(native(old))continue;
                key.author=authoring::Make(family,authoring::Mode::Native,{});
                break;
            case 2: {
                if(accessory) {
                    const auto destination=std::lower_bound(ordered.begin(),ordered.end(),edit.frame,
                        [&](std::size_t row,int frame){return source[row].frame<frame;});
                    const int first=destination==ordered.begin()?edit.frame:source[*std::prev(destination)].frame;
                    for(const auto& lane:edit.curves->Data().lanes)
                        if(lane.track.keys.front().frame!=first||lane.track.keys.back().frame!=edit.frame)
                            return MMS_E_ARGUMENT;
                }
                std::copy_n(edit.values.begin(),lanes,key.values.begin());
                if(accessory&&old.values[10]==-1&&key.values[10]==-1)key.values[11]=old.values[11];
                if(!GlobalValid(key.values,target))return MMS_E_ARGUMENT;
                key.author=authoring::Make(family,authoring::Mode::Authored,{},edit.curves);
                sampling::Result endpoint;
                // Attached rows compare the parent ordinal. Detached rows
                // preserve the existing unused bone field in the PMM.
                const auto comparedLanes=accessory&&key.values[10]==-1?lanes-1:lanes;
                if(!sampling::Point(family,key,endpoint)||
                    !std::equal(key.values.begin(),key.values.begin()+comparedLanes,endpoint.values.begin()))
                    return MMS_E_ARGUMENT;
                break;
            }
            }
            if(detail::SameKeyData(old,key))continue;
            if(accessory&&(!parents.Remember(old)||!parents.Remember(key)))return MMS_E_ARGUMENT;
            if(before>byteLimit)return MMS_E_MEMORY;
            after=detail::AddBytes(after-authoring::RetainedBytes(old.author),authoring::RetainedBytes(key.author));
            if(after>byteLimit)return MMS_E_MEMORY;
            patches.push_back({index,std::move(key)});
        }
        if(patches.empty())return MMS_OK;
        const auto retained=detail::AddBytes(before,after);
        auto transient=detail::AddBytes(slots.capacity()*sizeof(slots[0]),patches.capacity()*sizeof(Patch));
        transient=detail::AddBytes(transient,(accessory?ordered.capacity():trackCount)*sizeof(std::size_t));
        if(detail::AddBytes(retained,transient)>byteLimit)return MMS_E_MEMORY;
        auto next=source;
        for(auto& patch:patches)next[patch.index]=std::move(patch.key);

        // A native destination consumes both registered endpoint values.
        // Check edits that introduce or change such an interval, including
        // edits of the left endpoint when the right endpoint was untouched.
        if(!accessory)sortTrack();
        for(std::size_t i=1;i<ordered.size();++i) {
            const auto first=ordered[i-1],last=ordered[i];
            const auto& a=next[first];
            const auto& b=next[last];
            if(!native(b)||(native(source[last])&&a.values==source[first].values&&b.values==source[last].values))
                continue;
            sampling::Result sampled;
            const auto end=std::nextafter(double(b.frame),double(a.frame));
            if(!sampling::Interval(family,a,b,end,sampled)||!GlobalValid(sampled.values,target))
                return MMS_E_ARGUMENT;
        }
        auto plan=std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true);
        if(accessory)plan->UseAccessoryAuthorEdit(static_cast<unsigned>(target-1000),parents.slots);
        else plan->UseGlobalAuthorEdit();
        if(plan->RetainedBytes()>byteLimit)return MMS_E_MEMORY;
        out=std::move(plan);
        return MMS_OK;
    });
}
}
MmsResult PlanEnvironmentAuthorEdit(MMDApp& app,curve_host::Kind kind,
    const std::vector<plugins::NegativeEnvironmentAuthorEdit>& edits,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    const int target=EnvironmentTarget(kind);
    if(!target)return MMS_E_ARGUMENT;
    return PlanScalarAuthorEdit(app,target,&app,edits,byteLimit,out);
}
MmsResult PlanAccessoryAuthorEdit(MMDApp& app,unsigned slot,
    const std::vector<plugins::NegativeAccessoryAuthorEdit>& edits,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(slot>=kModelSlotCount)return MMS_E_ARGUMENT;
    const auto* accessory=app.AccessorySlot(slot);
    if(!accessory)return MMS_E_NOT_FOUND;
    return PlanScalarAuthorEdit(app,1000+static_cast<int>(slot),accessory,edits,byteLimit,out);
}
namespace {
MmsResult PlanScalarTailEdit(MMDApp& app,int target,const void* identity,int first,unsigned mode,
    std::shared_ptr<const authoring::Curves> curves,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(!target||mode>2||bool(curves)!=(mode==2)||(mode&&(first<frame_limits::minimum||first>=0)))
        return MMS_E_ARGUMENT;
    const auto family=GlobalFamily(target);
    const bool accessory=family==authoring::Family::Accessory;
    if(curves){
        if(curves->Data().family!=family)return MMS_E_ARGUMENT;
        for(const auto& lane:curves->Data().lanes)
            if(lane.track.keys.front().frame!=first||lane.track.keys.back().frame!=0)return MMS_E_ARGUMENT;
    }
    return plugins::Boundary([&]() -> MmsResult {
        const auto found=states.find(&app);
        if(found==states.end())return mode?MMS_E_NOT_FOUND:MMS_OK;
        if(!found->second.dragging.empty()||found->second.boundDragOwned)return MMS_E_BUSY;
        const auto& source=found->second.keys;
        const auto belongs=[&](const Key& row){
            return !row.model&&row.identity==identity&&row.target==target&&row.frame<0;
        };
        std::size_t last=source.size(),owners=0;
        std::uint64_t oldBytes=0;
        AccessoryAuthorParents parents{app};
        for(std::size_t i=0;i<source.size();++i){
            const auto& row=source[i];
            if(!belongs(row))continue;
            if(last==source.size()||source[last].frame<row.frame)last=i;
            if(row.zeroIncoming||row.zeroIncomingFrom){
                ++owners;
                if(accessory)parents.Retain(row.zeroIncoming);
                oldBytes=detail::AddBytes(oldBytes,authoring::RetainedBytes(row.zeroIncoming));
            }
        }
        if(!mode&&!owners)return MMS_OK;
        if(accessory&&last!=source.size()) {
            const auto& carrier=source[last];
            const auto zero=GlobalZero(&app,target);
            parents.Remember(carrier.values[10],carrier.values[11]);
            parents.Remember(zero[10],zero[11]);
        }
        authoring::Ptr author;
        if(mode){
            if(last==source.size())return MMS_E_NOT_FOUND;
            const auto& carrier=source[last];
            if(carrier.frame!=first)return MMS_E_STALE;
            author=authoring::Make(family,mode==1?authoring::Mode::Native:authoring::Mode::Authored,{},std::move(curves));
            if(owners==1&&authoring::Same(detail::ActiveZeroIncoming(carrier,family),author))return MMS_OK;
            if(accessory||mode==1){
                if(!GlobalPool(&app,target))return MMS_E_NOT_READY;
                Key zero;
                zero.values=GlobalZero(&app,target);
                zero.author=author;
                auto endpoint=carrier;
                endpoint.zeroIncoming=author;
                endpoint.zeroIncomingFrom=first;
                sampling::Result checked;
                if(!GlobalValid(zero.values,target)||
                    !sampling::Interval(family,endpoint,zero,std::nextafter(0.,double(first)),checked)||
                    !GlobalValid(checked.values,target))return MMS_E_ARGUMENT;
                if(accessory&&!parents.Visit(author))return MMS_E_ARGUMENT;
            }
        }
        const auto before=detail::RetainedKeyBytes(source);
        if(before>byteLimit)return MMS_E_MEMORY;
        const auto after=detail::AddBytes(before-oldBytes,authoring::RetainedBytes(author));
        if(detail::AddBytes(before,after)>byteLimit)return MMS_E_MEMORY;
        auto next=source;
        for(auto& row:next)if(belongs(row)){
            row.zeroIncoming.reset();
            row.zeroIncomingFrom=0;
        }
        if(author){
            next[last].zeroIncoming=std::move(author);
            next[last].zeroIncomingFrom=first;
        }
        auto plan=std::make_shared<NegativeChange>(app,found->second,std::move(next),nullptr,true);
        if(accessory)plan->UseAccessoryAuthorEdit(static_cast<unsigned>(target-1000),parents.slots);
        else plan->UseGlobalAuthorEdit();
        if(plan->RetainedBytes()>byteLimit)return MMS_E_MEMORY;
        out=std::move(plan);
        return MMS_OK;
    });
}
} // namespace
MmsResult PlanEnvironmentTailEdit(MMDApp& app,curve_host::Kind kind,int first,unsigned mode,
    std::shared_ptr<const authoring::Curves> curves,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    return PlanScalarTailEdit(app,EnvironmentTarget(kind),&app,first,mode,std::move(curves),byteLimit,out);
}
MmsResult PlanAccessoryTailEdit(MMDApp& app,unsigned slot,int first,unsigned mode,
    std::shared_ptr<const authoring::Curves> curves,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if(slot>=kModelSlotCount)return MMS_E_ARGUMENT;
    const auto* accessory=app.AccessorySlot(slot);
    if(!accessory)return MMS_E_NOT_FOUND;
    return PlanScalarTailEdit(app,1000+static_cast<int>(slot),accessory,first,mode,std::move(curves),byteLimit,out);
}
MmsResult PlanMorphMotionRange(MMDApp& app, unsigned slot, int first, int last,
    const std::vector<plugins::MorphMotionRangeTrack>& tracks, std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if (first >= 0) return MMS_OK;
    return plugins::Boundary([&]() -> MmsResult {
        auto* model = app.ModelSlot(slot);
        const auto& record = *mdl::Mdl(model);
        const auto found = states.find(&app);
        if (found != states.end() && (!found->second.dragging.empty() || found->second.boundDragOwned))
            return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source = found == states.end() ? empty : found->second.keys;
        if (detail::RetainedKeyBytes(source) > byteLimit / 3) return MMS_E_MEMORY;

        using Address = std::pair<int, int>;
        std::map<Address, float> replacements;
        std::set<int> targets;
        for (const auto& track : tracks) {
            targets.insert(int(track.morph));
            for (uint32_t i = 0; i < track.count && track.keys[i].frame < 0; ++i)
                replacements.emplace(Address{int(track.morph), track.keys[i].frame}, track.keys[i].weight);
        }
        auto next = source;
        std::set<int> authored, changed;
        next.erase(std::remove_if(next.begin(), next.end(), [&](Key& key) {
            if (!key.morph || key.model != model || key.identity != record.morphs || !targets.count(key.target))
                return false;
            if (key.author && key.author->Semantics() == authoring::Mode::Authored) authored.insert(key.target);
            if (key.frame < first || key.frame > last) return false;
            const auto replacement = replacements.find({key.target, key.frame});
            if (replacement == replacements.end()) {
                changed.insert(key.target);
                return true;
            }
            if (key.values[0] != replacement->second) {
                changed.insert(key.target);
                key.values[0] = replacement->second;
            }
            replacements.erase(replacement);
            return false;
        }), next.end());
        for (const auto& [address, weight] : replacements) {
            changed.insert(address.first);
            Values values{};
            values[0] = weight;
            next.push_back({model, record.morphs, address.first, address.second, true, false, values});
        }
        for (int morph : changed) if (authored.count(morph)) return MMS_E_UNSUPPORTED;
        if (changed.empty()) return MMS_OK;
        auto plan = found == states.end() ? std::make_shared<NegativeChange>(app, std::move(next)) :
            std::make_shared<NegativeChange>(app, found->second, std::move(next), nullptr, true);
        plan->RetainTargetModel(slot);
        out = std::move(plan);
        return MMS_OK;
    });
}

void SelectRegisteredMorph(MMDApp& app, int morph, int frame) noexcept {
    auto* model = app.SelectedModel();
    const auto state = states.find(&app);
    if (!model || state == states.end()) return;
    for (auto& key : state->second.keys) {
        if (key.model == model && key.identity == mdl::Mdl(model)->morphs &&
            key.morph && key.target == morph && key.frame == frame) {
            key.selected = true;
            return;
        }
    }
}

MmsResult PlanMorphRegistration(MMDApp& app, unsigned slot, unsigned first, unsigned end,
    int frame, std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    return plugins::Boundary([&]() -> MmsResult {
        if (slot >= kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
        auto* model = app.ModelSlot(slot);
        const auto& record = *mdl::Mdl(model);
        if (!record.morphs || first >= end || end > record.morphCount ||
            frame >= 0 || frame < frame_limits::minimum || frame != app.CurrentFrame()) return MMS_E_ARGUMENT;
        const auto found = states.find(&app);
        if (found != states.end() && (!found->second.dragging.empty() || found->second.boundDrag)) return MMS_E_BUSY;
        static const std::vector<Key> empty;
        const auto& source = found == states.end() ? empty : found->second.keys;
        auto next = source;
        std::map<unsigned, size_t> existing;
        for (size_t i = 0; i < next.size(); ++i) {
            const auto& key = next[i];
            if (key.model == model && key.identity == record.morphs && key.morph && key.frame == frame &&
                key.target >= int(first) && key.target < int(end) && !existing.emplace(unsigned(key.target), i).second)
                return MMS_E_ARGUMENT;
        }
        for (unsigned morph = first; morph < end; ++morph) {
            const auto value = record.morphs[morph].value;
            if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            const auto old = existing.find(morph);
            if (old == existing.end()) {
                Values values{};
                values[0] = value;
                next.push_back({model, record.morphs, int(morph), frame, true, true, values});
            } else {
                auto& key = next[old->second];
                key.selected = true;
                key.values[0] = value;
            }
        }
        if (SameKeys(source, next)) return MMS_OK;
        auto change = found == states.end() ? std::make_shared<NegativeChange>(app, std::move(next)) :
            std::make_shared<NegativeChange>(app, found->second, std::move(next), nullptr, true);
        change->RetainTargetModel(slot);
        out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanMorphImport(MMDApp& app, unsigned slot, const std::vector<plugins::RegisteredMorphKey>& records,
    std::shared_ptr<SelectedDeletion>& out) noexcept {
    out.reset();
    if (records.empty()) return MMS_OK;
    return plugins::Boundary([&]() -> MmsResult {
        if (slot >= kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
        auto* model = app.ModelSlot(slot);
        const auto& record = *mdl::Mdl(model);
        const auto found = states.find(&app);
        if (found != states.end() && (!found->second.dragging.empty() || found->second.boundDragOwned)) return MMS_E_BUSY;
        std::map<std::pair<unsigned, int>, float> rows;
        for (const auto& key : records) {
            if (!record.morphs || key.morph >= record.morphCount || !std::isfinite(key.weight) ||
                key.frame >= 0 || key.frame < frame_limits::minimum) return MMS_E_ARGUMENT;
            rows[{key.morph, key.frame}] = key.weight;
        }
        static const std::vector<Key> empty;
        const auto& source = found == states.end() ? empty : found->second.keys;
        auto next = source;
        for (auto& key : next) {
            if (key.model != model || key.identity != record.morphs || !key.morph) continue;
            const auto row = rows.find({unsigned(key.target), key.frame});
            if (row == rows.end()) continue;
            key.values[0] = row->second;
            key.author.reset();
            key.selected = true;
            rows.erase(row);
        }
        for (const auto& [address, value] : rows) {
            Values weights{};
            weights[0] = value;
            next.push_back({model, record.morphs, int(address.first), address.second, true, true, weights});
        }
        if (SameKeys(source, next)) return MMS_OK;
        auto change = found == states.end() ? std::make_shared<NegativeChange>(app, std::move(next)) :
            std::make_shared<NegativeChange>(app, found->second, std::move(next), nullptr, true);
        change->RetainTargetModel(slot);
        out = std::move(change);
        return MMS_OK;
    });
}
MorphReplaySource::MorphReplaySource(const MMDApp& app) noexcept : app_(app) {
    const auto found = states.find(&app_);
    if (found != states.end()) {
        lifetime_ = found->second.lifetime;
        generation_ = found->second.keysGeneration;
    }
}
bool MorphReplaySource::IsCurrent() const noexcept {
    const auto found = states.find(&app_);
    if (found == states.end()) return !lifetime_;
    const auto& state = found->second;
    return state.lifetime == lifetime_ && state.keysGeneration == generation_ &&
        state.dragging.empty() && !state.boundDragOwned;
}
bool MorphReplaySource::Sample(const unsigned char* model, unsigned morph, int frame, float zero, float& out) const noexcept {
    if (!IsCurrent() || !model || frame < frame_limits::minimum || frame >= 0 || !std::isfinite(zero)) return false;
    const auto& record = *mdl::Mdl(model);
    if (!record.morphs || morph >= record.morphCount) return false;
    const auto found = states.find(&app_);
    if (found == states.end()) { out = zero; return true; }
    Key root;
    root.values[0] = zero;
    sampling::Result registered;
    if (!sampling::Track(found->second.keys, sampling::Family::Morph, frame, root, registered, [&](const Key& key) {
        return key.model == model && key.identity == record.morphs && key.morph && key.target == int(morph);
    })) return false;
    const auto value = float(registered.values[0]);
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
}
BoneReplaySource::BoneReplaySource(const MMDApp& app) noexcept : app_(app) {
    const auto found = states.find(&app_);
    if (found != states.end()) {
        lifetime_ = found->second.lifetime;
        generation_ = found->second.keysGeneration;
    }
}
bool BoneReplaySource::IsCurrent() const noexcept {
    const auto found = states.find(&app_);
    if (found == states.end()) return !lifetime_;
    const auto& state = found->second;
    return state.lifetime == lifetime_ && state.keysGeneration == generation_ &&
        state.dragging.empty() && !state.boundDragOwned;
}
bool BoneReplaySource::Sample(const unsigned char* model, unsigned bone, int frame, BoneMotionSample& inOut,
    bool& hasRegisteredKeys) const noexcept {
    if (!IsCurrent() || !model || frame < frame_limits::minimum || frame >= 0) return false;
    const auto& record = *mdl::Mdl(model);
    if (!record.boneTable || bone >= record.boneCount) return false;

    Key root;
    std::copy(inOut.position.begin(), inOut.position.end(), root.values.begin());
    std::copy(inOut.rotation.begin(), inOut.rotation.end(), root.values.begin() + 3);
    std::copy(inOut.scale.v.begin(), inOut.scale.v.end(), root.values.begin() + 7);
    if (!Valid(root.values, false)) return false;

    const auto found = states.find(&app_);
    if (found == states.end()) {
        hasRegisteredKeys = false;
        return true;
    }
    bool hasKeys = false;
    sampling::Result registered;
    if (!sampling::Track(found->second.keys, sampling::Family::Bone, frame, root, registered, [&](const Key& key) {
        const bool matches = key.model == model && key.identity == record.boneTable && !key.morph &&
            key.target >= 0 && unsigned(key.target) == bone && key.frame < 0;
        hasKeys |= matches;
        return matches;
    }) || !Valid(registered.values, false)) return false;

    if (hasKeys) {
        std::copy_n(registered.values.begin(), 3, inOut.position.begin());
        std::copy_n(registered.values.begin() + 3, 4, inOut.rotation.begin());
        std::copy_n(registered.values.begin() + 7, 9, inOut.scale.v.begin());
    }
    hasRegisteredKeys = hasKeys;
    return true;
}
GlobalReplaySource::GlobalReplaySource(const MMDApp& app,int target,const void* identity) noexcept
    : app_(app),target_(target),identity_(identity) {
    const auto found=states.find(&app_);
    if(found!=states.end()){lifetime_=found->second.lifetime;generation_=found->second.keysGeneration;}
}
GlobalReplaySource::GlobalReplaySource(const MMDApp& app,Global track) noexcept
    : GlobalReplaySource(app,int(track),&app) {}
GlobalReplaySource::GlobalReplaySource(const MMDApp& app,unsigned slot) noexcept
    : GlobalReplaySource(app,slot<255?1000+int(slot):0,slot<255?app.AccessorySlot(slot):nullptr) {}
bool GlobalReplaySource::IsCurrent() const noexcept {
    if(!identity_||(target_>=1000&&app_.AccessorySlot(target_-1000)!=identity_))return false;
    const auto found=states.find(&app_);
    if(found==states.end())return !lifetime_;
    const auto& state=found->second;
    return state.lifetime==lifetime_&&state.keysGeneration==generation_&&state.dragging.empty()&&!state.boundDragOwned;
}
bool GlobalReplaySource::HasRegisteredKeys() const noexcept {
    const auto found=states.find(&app_);
    return found!=states.end()&&std::any_of(found->second.keys.begin(),found->second.keys.end(),[&](const Key& key){
        return !key.model&&key.identity==identity_&&key.target==target_&&key.frame<0;});
}
bool GlobalReplaySource::Sample(int frame,const std::array<double,12>& zero,std::array<double,12>& out) const noexcept {
    if(!IsCurrent()||frame<frame_limits::minimum||frame>=0)return false;
    const auto family=GlobalFamily(target_);
    Key root;
    std::copy(zero.begin(),zero.end(),root.values.begin());
    if(!GlobalValid(root.values,target_))return false;
    const auto found=states.find(&app_);
    if(found==states.end()){out=zero;return true;}
    sampling::Result sampled;
    if(!sampling::Track(found->second.keys,family,frame,root,sampled,[&](const Key& key){
        return !key.model&&key.identity==identity_&&key.target==target_&&key.frame<0;})||
        !GlobalValid(sampled.values,target_))return false;
    for(unsigned lane=0;lane<out.size();++lane) {
        const bool floating=family==sampling::Family::Camera||family==sampling::Family::Accessory?lane<8:
            family==sampling::Family::Light?lane<6:family==sampling::Family::Shadow?lane==1:lane<4;
        out[lane]=floating?float(sampled.values[lane]):sampled.values[lane];
    }
    return true;
}
#endif
bool RegisterGlobal(MMDApp* app,Global kind,int frame) {return RegisterGlobalImpl(app,kind,frame);}
void EvaluateGlobals(MMDApp* app,double frame) {EvaluateGlobalsImpl(app,frame);}
bool RegisterAccessory(MMDApp* app,int slot,int frame) try {
    if(!app || slot<0 || slot>=255 || !app->AccessorySlot(slot) || frame>=0 || frame<frame_limits::minimum)return false;
    auto values=GlobalPose(app,1000+slot);if(!GlobalValid(values,1000+slot))return false;
    auto& state=states[app];AbortDrag(state);State pending;pending.keys=state.keys;
    Key row{nullptr,app->AccessorySlot(slot),1000+slot,frame,false,true,values};
    PreserveZeroIncoming(state,row);
    Upsert(pending,row);
    return CommitRegistration(app,state,std::move(pending.keys));
} catch(...) {
    return false;
}
bool RegisterDisplay(unsigned char* model,int frame) try {
    auto* app=Owner(model);if(!app || frame>=0 || frame<frame_limits::minimum)return false;
    auto& state=states[app];AbortDrag(state);State pending;pending.keys=state.keys;auto& record=*mdl::Mdl(model);
    const auto add=[&](int target){Upsert(pending,{model,record.boneTable,target,frame,false,true,Pose(model,target,false)});};
    add(-1);for(unsigned i=0;i<record.ikChainCount;++i)add(-2-int(i));
    for(unsigned i=0;i<record.boneOrderCount;++i)add(-1000000-int(i));
    return CommitRegistration(app,state,std::move(pending.keys));
} catch(...) {
    return false;
}
bool RegisterBone(unsigned char* model,int bone,int frame) try {
    auto* app=Owner(model);if(!app || frame>=0 || frame<frame_limits::minimum)return false;
    auto& record=*mdl::Mdl(model);
    if(!record.boneTable || bone<0 || bone>=int(record.boneCount))return false;
    auto values=Pose(model,bone,false);if(!Valid(values,false))return false;
    auto& state=states[app];AbortDrag(state);State pending;pending.keys=state.keys;
    Upsert(pending,{model,record.boneTable,bone,frame,false,true,values},true);return CommitRegistration(app,state,std::move(pending.keys));
} catch(...) {
    return false;
}
bool RegisterSelectedBones(unsigned char* model,int frame) try {
    auto* app=Owner(model);if(!app || frame>=0 || frame<frame_limits::minimum)return false;
    auto& record=*mdl::Mdl(model);if(!record.boneTable || !record.boneSelection)return false;
    std::vector<Key> pending;
    for(int bone=0;bone<int(record.boneCount);++bone)if(record.boneSelection[bone]) {
        auto values=Pose(model,bone,false);if(!Valid(values,false))return false;
        pending.push_back({model,record.boneTable,bone,frame,false,true,values});
    }
    if(pending.empty())return true;
    auto& state=states[app];AbortDrag(state);State staged;staged.keys=state.keys;
    for(const auto& key:pending)Upsert(staged,key,true);
    if(!CommitRegistration(app,state,std::move(staged.keys),model))return false;
    for(const auto& key:pending)if(record.bonePhysicsState)record.bonePhysicsState[key.target]=0;
    return true;
} catch(...) {
    return false;
}
bool RegisterMorph(unsigned char* model,int morph,int frame,float value) try {
    auto* app=Owner(model);if(!app || frame>=0 || frame<frame_limits::minimum)return false;
    auto& record=*mdl::Mdl(model);
    if(!record.morphs || morph<0 || morph>=int(record.morphCount) || !std::isfinite(value))return false;
    Values values{};values[0]=value;
    auto& state=states[app];AbortDrag(state);State pending;pending.keys=state.keys;
    Upsert(pending,{model,record.morphs,morph,frame,true,true,values});return CommitRegistration(app,state,std::move(pending.keys));
} catch(...) {
    return false;
}
void EvaluateModel(unsigned char* model,double frame) {
    auto* app=Owner(model);if(!app || !std::isfinite(frame) || frame>=0)return;
    auto found=states.find(app);if(found==states.end())return;
    std::map<std::pair<bool,int>,std::vector<const Key*>> tracks;
    for(const auto& key:found->second.keys)if(key.model==model && Current(*app,key))tracks[{key.morph,key.target}].push_back(&key);
    for(auto& pair:tracks) {
        auto& keys=pair.second;
        const int target=pair.first.second;const bool morph=pair.first.first;
        const auto zeroValues=Pose(model,target,morph);
        if(target<0)Apply(model,target,morph,sampling::Step(keys,frame,zeroValues,[](const Key&){return true;}));
        else {
            Key zero;zero.values=zeroValues;sampling::Result sampled;
            if(sampling::Track(keys,morph?sampling::Family::Morph:sampling::Family::Bone,frame,zero,sampled,[](const Key&){return true;}))
                Apply(model,target,morph,sampled.values);
        }
    }
}
#if !MMD_ORIGINAL_PROFILE
namespace {
constexpr int kFirstIkTarget = -2;
constexpr int kFirstSelectorTarget = -1000000;
}

struct ModelSamplingState::Impl {
    std::vector<Key> keys;
    std::uint64_t bytes = 0;

    struct Adjacent { const Key* left; const Key* right; };

    Adjacent Locate(bool morph, int target, double frame) const noexcept {
        const auto matches = [&](auto item) {
            return item != keys.end() && item->morph == morph && item->target == target;
        };
        const auto after = std::upper_bound(keys.begin(), keys.end(), std::make_tuple(morph, target, frame),
            [](const auto& position, const Key& row) {
                return position < std::tie(row.morph, row.target, row.frame);
            });
        if (after != keys.begin() && matches(after - 1))
            return {&*(after - 1), matches(after) ? &*after : nullptr};
        // A track holds its first value before the earliest registration.
        return {matches(after) ? &*after : nullptr, nullptr};
    }

    bool SampleContinuous(bool morph, int target, double frame, Values& values) const noexcept {
        if (!sampling::detail::Frame(frame)) return false;
        if (frame >= 0) return true;
        const auto points = Locate(morph, target, frame);
        if (!points.left) return true;

        const auto family = morph ? sampling::Family::Morph : sampling::Family::Bone;
        Key zero;
        zero.values = values;
        sampling::Result result;
        const bool sampled = frame <= points.left->frame
            ? sampling::Point(family, *points.left, result)
            : sampling::Interval(family, *points.left, points.right ? *points.right : zero, frame, result);
        if (!sampled) return false;
        values = result.values;
        return true;
    }

    const Values* SampleStep(int target, double frame) const noexcept {
        if (!sampling::detail::Frame(frame) || frame >= 0) return nullptr;
        const auto points = Locate(false, target, std::floor(frame));
        return points.left ? &points.left->values : nullptr;
    }
};

ModelSamplingState::ModelSamplingState() = default;
ModelSamplingState::~ModelSamplingState() = default;

std::unique_ptr<ModelSamplingState> ModelSamplingState::Capture(const MMDApp& app,
    const unsigned char* model, std::uint64_t limit) {
    if (!model) throw std::invalid_argument("negative model capture");
    const auto found = states.find(&app);
    if (found == states.end()) return nullptr;
    const auto matches = [&](const Key& row) { return row.model == model && Current(app, row); };
    const auto charge = [&](std::uint64_t& bytes, std::uint64_t added) {
        if (bytes > limit || added > limit - bytes)
            throw std::length_error("negative model capture budget");
        bytes += added;
    };
    std::uint64_t bytes = sizeof(ModelSamplingState) + sizeof(Impl);
    std::size_t count = 0;
    for (const auto& row : found->second.keys) {
        if (!matches(row)) continue;
        if (row.frame >= 0 || row.frame < frame_limits::minimum)
            throw std::invalid_argument("negative model key frame");
        if (row.target >= 0) {
            const auto family = row.morph ? sampling::Family::Morph : sampling::Family::Bone;
            if (!Valid(row.values, row.morph) || (row.author && row.author->FamilyKind() != family))
                throw std::invalid_argument("negative model key values");
        } else if (row.morph || row.author || !std::isfinite(row.values[0]) ||
                   (row.target <= kFirstSelectorTarget && (!Integer(row.values[0], -2, kModelSlotCount - 1) ||
                       !Integer(row.values[1], -1, frame_limits::maximum)))) {
            throw std::invalid_argument("negative model display key");
        }
        charge(bytes, sizeof(Key));
        charge(bytes, authoring::RetainedBytes(row.author));
        ++count;
    }
    if (count == 0) return nullptr;

    auto result = std::unique_ptr<ModelSamplingState>(new ModelSamplingState);
    result->impl_ = std::make_unique<Impl>();
    auto& keys = result->impl_->keys;
    keys.reserve(count);
    charge(bytes, (keys.capacity() - count) * sizeof(Key));
    for (const auto& row : found->second.keys) {
        if (!matches(row)) continue;
        Key key;
        key.morph = row.morph;
        key.target = row.target;
        key.frame = row.frame;
        key.values = row.values;
        key.author = row.author;
        keys.push_back(std::move(key));
    }
    const auto position = [](const Key& row) { return std::tie(row.morph, row.target, row.frame); };
    std::sort(keys.begin(), keys.end(), [&](const Key& a, const Key& b) { return position(a) < position(b); });
    if (std::adjacent_find(keys.begin(), keys.end(),
            [&](const Key& a, const Key& b) { return position(a) == position(b); }) != keys.end())
        throw std::invalid_argument("duplicate negative model key");
    result->impl_->bytes = bytes;
    return result;
}

std::uint64_t ModelSamplingState::RetainedBytes() const noexcept { return impl_->bytes; }

bool ModelSamplingState::SampleBone(int index, double frame, BoneMotionSample& inOut) const noexcept {
    if (index < 0) return false;
    Values values{};
    std::copy(inOut.position.begin(), inOut.position.end(), values.begin());
    std::copy(inOut.rotation.begin(), inOut.rotation.end(), values.begin() + 3);
    std::copy(inOut.scale.v.begin(), inOut.scale.v.end(), values.begin() + 7);
    if (!impl_->SampleContinuous(false, index, frame, values)) return false;
    std::copy_n(values.begin(), 3, inOut.position.begin());
    std::copy_n(values.begin() + 3, 4, inOut.rotation.begin());
    std::copy_n(values.begin() + 7, 9, inOut.scale.v.begin());
    return true;
}

bool ModelSamplingState::SampleMorph(int index, double frame, float& inOut) const noexcept {
    if (index < 0) return false;
    Values values{};
    values[0] = inOut;
    if (!impl_->SampleContinuous(true, index, frame, values)) return false;
    inOut = static_cast<float>(values[0]);
    return true;
}

void ModelSamplingState::SampleIk(int index, double frame, std::uint8_t& inOut) const noexcept {
    if (index < 0 || index >= kFirstIkTarget - kFirstSelectorTarget) return;
    if (const auto* values = impl_->SampleStep(kFirstIkTarget - index, frame))
        inOut = (*values)[0] != 0;
}

void ModelSamplingState::SampleVisibility(double frame, std::uint8_t& inOut) const noexcept {
    if (const auto* values = impl_->SampleStep(-1, frame)) inOut = (*values)[0] != 0;
}

void ModelSamplingState::SampleSelector(int index, double frame, DisplaySelectorSample& inOut) const noexcept {
    const auto target = std::int64_t(kFirstSelectorTarget) - index;
    if (index < 0 || target < (std::numeric_limits<int>::min)()) return;
    if (const auto* values = impl_->SampleStep(static_cast<int>(target), frame)) {
        inOut.modelIndex = static_cast<std::int32_t>((*values)[0]);
        inOut.boneIndex = static_cast<std::int32_t>((*values)[1]);
    }
}

bool ModelSamplingState::ParentTargetsValid(void* context, bool (*validate)(void*, int, int)) const {
    if (!validate) return false;
    for (const auto& row : impl_->keys)
        if (row.target <= kFirstSelectorTarget && !validate(context, int(row.values[0]), int(row.values[1]))) return false;
    return true;
}
#endif

void Reset(MMDApp* app) {
#if !MMD_ORIGINAL_PROFILE
    if(app)app->RetireFrameCopies();
#endif
    states.erase(app);
}
void ClearClipboard(MMDApp* app) noexcept {
    const auto found=states.find(app);
    if(found!=states.end())std::vector<Key>().swap(found->second.clipboard);
}
void ForgetModel(unsigned char* model) {
    for(auto& pair:states) {
        AbortDrag(pair.second);
        const auto erase=[&](std::vector<Key>& keys){keys.erase(std::remove_if(keys.begin(),keys.end(),[&](const Key& key){return key.model==model;}),keys.end());};
        const auto size=pair.second.keys.size();
        erase(pair.second.keys);erase(pair.second.clipboard);
        if(pair.second.keys.size()!=size)++pair.second.keysGeneration;
        for(auto& entry:pair.second.undo)erase(entry.keys);
        for(auto& entry:pair.second.redo)erase(entry.keys);
    }
}
void RefreshControls(MMDApp* app) {
    if(!app || !app->MainWindow())return;auto found=states.find(app);if(found==states.end())return;
    const auto& state=found->second;
    const bool selected=std::any_of(state.keys.begin(),state.keys.end(),[&](const Key& key){return key.selected && Current(*app,key);});
    bool pasted=!state.clipboard.empty();
#if !MMD_ORIGINAL_PROFILE
    if(plugins::BoundNativePoseHistory(app)) {
        const auto mode=app->CameraMode()?frame_clipboard::CopyMode::Global:frame_clipboard::CopyMode::Model;
        std::shared_ptr<const plugins::FrameCopyBatch> batch;
        const auto status=plugins::ReadFrameCopyBatch(*app,mode,batch);
        if(status!=frame_clipboard::CopyBatchStatus::Unavailable) {
            pasted=batch && batch->negative && !batch->negative->keys.empty() &&
                (batch->hasNative || plugins::FrameCopyBatchCurrent(*app,*batch));
        }
    }
#endif
    const bool undo=!state.undo.empty(),redo=!state.redo.empty();
    const bool history=app->CurrentFrame()<0 || (undo && state.undo.back().drag) || (redo && state.redo.back().drag);
    const auto window=app->MainWindow();
    // EnableWindow sends synchronous messages: callbacks may replace State.
    if(selected){EnableWindow(GetDlgItem(window,420),TRUE);EnableWindow(GetDlgItem(window,423),TRUE);}
    if(pasted)EnableWindow(GetDlgItem(window,421),TRUE);
    if(history) {
#if !MMD_ORIGINAL_PROFILE
        if (auto* journal = plugins::NativeHistory(app); journal && !plugins::BoundNativePoseHistory(app)) {
            plugins::SetHistoryButtons(*app, *journal);
            return;
        }
#endif
        if(undo)EnableWindow(GetDlgItem(window,400),TRUE);
        if(redo)EnableWindow(GetDlgItem(window,401),TRUE);
    }
}
std::size_t Count(const MMDApp* app) {auto found=states.find(app);return found==states.end()?0:found->second.keys.size();}
void VisitRegisteredBoneKeys(const MMDApp& app, const unsigned char* model,
    void* context, void (*visit)(void*, const RegisteredBoneKey&)) {
    const auto found = states.find(&app);
    if (found == states.end() || !model) return;
    const auto& record = *mdl::Mdl(model);
    for (const auto& key : found->second.keys) {
        if (key.model != model || key.morph || key.target < 0 || key.frame >= 0 ||
            key.identity != record.boneTable || unsigned(key.target) >= record.boneCount) continue;
        RegisteredBoneKey row{};
        row.bone = key.target;
        row.frame = key.frame;
        row.selected = key.selected;
        row.values = key.values;
        if (key.author) {
            row.authorIdentity=key.author;
            row.authorBytes=authoring::RetainedBytes(key.author);
            const auto& native = key.author->Native();
            row.nativeControls = native.boneControlsPresent && native.scaleControlsPresent;
            row.physicsKnown = native.physicsPresent;
            row.physicsDisabled = native.physicsDisabled;
            row.interpolation = native.boneControls;
            row.scaleInterpolation = native.scaleControls;
        }
        visit(context, row);
    }
}
void VisitRegisteredMorphKeys(const MMDApp& app, const unsigned char* model,
    void* context, void (*visit)(void*, const RegisteredMorphKey&)) {
    const auto found = states.find(&app);
    if (found == states.end() || !model) return;
    const auto& record = *mdl::Mdl(model);
    for (const auto& key : found->second.keys) {
        if (key.model != model || !key.morph || key.target < 0 || key.frame >= 0 ||
            key.identity != record.morphs || unsigned(key.target) >= record.morphCount)
            continue;
        visit(context, {key.target, key.frame, float(key.values[0]), key.selected});
    }
}

void VisitRegisteredCameraKeys(const MMDApp& app, void* context,
    void (*visit)(void*, const RegisteredCameraKey&)) {
    const auto found = states.find(&app);
    if (found == states.end()) return;
    for (const auto& key : found->second.keys) {
        if (key.model || key.target != static_cast<int>(Global::Camera) || key.frame >= 0 || !Current(app, key)) continue;
        RegisteredCameraKey row{};
        row.frame = key.frame;
        row.selected = key.selected;
        std::copy_n(key.values.begin(), row.values.size(), row.values.begin());
        if (key.author) {
            row.curveOverride = key.author->Semantics() == authoring::Mode::Authored;
            if (row.curveOverride) row.curves = key.author->Author();
            const auto& native = key.author->Native();
            row.nativeControls = native.cameraControlsPresent;
            if (row.nativeControls) row.interpolation = native.cameraControls;
        }
        visit(context, row);
    }
}

#if !MMD_ORIGINAL_PROFILE
void VisitRegisteredEnvironmentKeys(const MMDApp& app, void* context, void (*visit)(void*, const detail::Key&)) {
    const auto found = states.find(&app);
    if (found == states.end()) return;
    for (const auto& key : found->second.keys) {
        if (key.model || key.target < int(Global::Light) || key.target > int(Global::Gravity) ||
            key.frame >= 0 || !Current(app, key)) continue;
        visit(context, key);
    }
}

void VisitRegisteredAccessoryKeys(const MMDApp& app, unsigned slot, void* context,
                                  void (*visit)(void*, const detail::Key&)) {
    if (slot >= 255) return;
    const auto found = states.find(&app);
    if (found == states.end()) return;
    const int target = 1000 + int(slot);
    for (const auto& key : found->second.keys) {
        if (!key.model && key.target == target && key.frame < 0 && Current(app, key)) visit(context, key);
    }
}
#endif

int Earliest(const MMDApp* app) {
    auto found=states.find(app);int first=0;
    if(found!=states.end())for(const auto& key:found->second.keys)if(Current(*app,key))first=std::min(first,key.frame);
    return first;
}
void Capture(const MMDApp& app,pmm_extension::Document& document) {
    auto& mutableApp=const_cast<MMDApp&>(app);
    std::vector<std::uint8_t> cursor;
    U32(cursor,std::uint32_t(mutableApp.CurrentFrame()));U32(cursor,std::uint32_t(app.state.timelineStartFrame));
    pmm_extension::Set(document,"org.mikudancestudio.timeline.signed_cursor.v1",std::move(cursor));
    if(app.state.hwnd) {
        std::vector<std::uint8_t> bounds;
        for(int id:{panel::kPlayStartFrameEdit,panel::kPlayStopFrameEdit}) {
            char text[64]{};GetDlgItemTextA(app.state.hwnd,id,text,sizeof(text));int value=0;
            if(!frame_limits::ParsePlaybackBound(text,value))throw std::runtime_error("Invalid signed playback range");
            U32(bounds,std::uint32_t(value));
        }
        pmm_extension::Set(document,"org.mikudancestudio.timeline.signed_play_range.v1",std::move(bounds));
    }
    const auto found=states.find(&app);std::vector<std::uint8_t> bytes;U32(bytes,1);U32(bytes,0);unsigned count=0;
    // Keep the v1 key rows readable by older programs. Selection is a separate
    // record: u32 version, u32 key count, u32 key-payload CRC32, then one 0/1 per row.
    std::vector<std::uint8_t> selection;U32(selection,1);U32(selection,0);U32(selection,0);
    std::vector<std::uint8_t> nativeBone;U32(nativeBone,1);U32(nativeBone,0);U32(nativeBone,0);
    std::vector<std::uint8_t> nativeCamera;U32(nativeCamera,1);U32(nativeCamera,0);U32(nativeCamera,0);
    uint32_t nativeCount=0,nativeCameraCount=0;
#if !MMD_ORIGINAL_PROFILE
    static_assert(kNativeBoneStride==value_codec::kNativeBytes && kNativeCameraStride==value_codec::kNativeBytes);
    static_assert(kPmmKeyStride==value_codec::kIdentityBytes+16*sizeof(double));
    value_codec::Encoder valueOverrides;
    std::vector<uint8_t> authoredCamera;
    U32(authoredCamera,1);U32(authoredCamera,0);U32(authoredCamera,0);
    std::vector<uint8_t> authoredEnvironment;
    U32(authoredEnvironment,1);U32(authoredEnvironment,0);U32(authoredEnvironment,0);
    std::vector<uint8_t> authoredAccessory;
    U32(authoredAccessory,1);U32(authoredAccessory,0);U32(authoredAccessory,0);
    std::vector<uint8_t> environmentTail;
    U32(environmentTail,1);U32(environmentTail,0);U32(environmentTail,0);
    std::vector<uint8_t> accessoryTail;
    U32(accessoryTail,1);U32(accessoryTail,0);U32(accessoryTail,0);
    uint32_t authoredCameraCount=0,authoredEnvironmentCount=0,authoredAccessoryCount=0,environmentTailCount=0,accessoryTailCount=0;
#endif
    if(found!=states.end())for(const auto& key:found->second.keys)if(Current(app,key)) {
        int slot=255;if(key.model){slot=0;while(slot<255 && app.ModelSlot(slot)!=key.model)++slot;}
        U32(bytes,unsigned(slot));U32(bytes,!key.model?2:key.target<0?3:key.morph?1:0);U32(bytes,unsigned(key.target));U32(bytes,std::uint32_t(key.frame));
        if(key.model && key.target>=0){const auto& record=*mdl::Mdl(key.model);
            const char* name=key.morph ? record.morphs[key.target].name : record.boneTable[key.target].name;
            bytes.insert(bytes.end(),name,name+20);}
        else bytes.insert(bytes.end(),20,0);
        for(double value:key.values){std::uint64_t bits;std::memcpy(&bits,&value,8);for(int j=0;j<8;++j)bytes.push_back(std::uint8_t(bits>>(8*j)));}
        const bool sparse=key.author&&key.author->Author()&&key.author->Author()->Data().valueOverrides;
        const bool native=key.author&&key.author->Semantics()==authoring::Mode::Native;
        const bool writeBone=key.model&&key.target>=0&&!key.morph&&
            (native||(sparse&&key.author->Native().boneControlsPresent));
        const bool writeCamera=!key.model&&key.target==2&&
            (native||(sparse&&key.author->Native().cameraControlsPresent));
        if(writeBone) {
            const auto& data=key.author->Native();
            U32(nativeBone,count);U32(nativeBone,(data.physicsPresent?1u:0u)|(data.physicsDisabled?2u:0u));
            nativeBone.insert(nativeBone.end(),data.boneControls.begin(),data.boneControls.end());
            nativeBone.insert(nativeBone.end(),data.scaleControls.begin(),data.scaleControls.end());
            ++nativeCount;
        }
        if(writeCamera) {
            const auto& controls=key.author->Native().cameraControls;
            U32(nativeCamera,count);
            nativeCamera.insert(nativeCamera.end(),controls.begin(),controls.end());
            ++nativeCameraCount;
        }
#if !MMD_ORIGINAL_PROFILE
        if(sparse) {
            const auto* companion=writeBone?nativeBone.data()+nativeBone.size()-kNativeBoneStride:
                writeCamera?nativeCamera.data()+nativeCamera.size()-kNativeCameraStride:nullptr;
            valueOverrides.Append(count,bytes.data()+bytes.size()-kPmmKeyStride,companion,*key.author);
        } else if(!key.model&&key.target==2&&key.author&&key.author->Semantics()==authoring::Mode::Authored) {
            AppendGlobalAuthor(authoredCamera,count,camera_author_codec::Encode(*key.author));
            ++authoredCameraCount;
        }
        if(!key.model&&EnvironmentTarget(uint32_t(key.target))&&key.author) {
            if(key.author->FamilyKind()!=GlobalFamily(key.target))
                throw std::invalid_argument("negative environment author does not match its track");
            AppendGlobalAuthor(authoredEnvironment,count,environment_author_codec::Encode(*key.author));
            ++authoredEnvironmentCount;
        }
        if(!key.model&&AccessoryTarget(uint32_t(key.target))&&key.author) {
            if(key.author->FamilyKind()!=authoring::Family::Accessory)
                throw std::invalid_argument("negative accessory author does not match its track");
            AppendGlobalAuthor(authoredAccessory,count,environment_author_codec::Encode(*key.author));
            ++authoredAccessoryCount;
        }
        if(!key.model&&EnvironmentTarget(uint32_t(key.target))) {
            if(const auto tail=detail::ActiveZeroIncoming(key,GlobalFamily(key.target))) {
                // The owner may be dormant if a later key was inserted. Its
                // original anchor still belongs in the saved project.
                AppendGlobalAuthor(environmentTail,count,environment_author_codec::Encode(*tail));
                ++environmentTailCount;
            }
        }
        if(!key.model&&AccessoryTarget(uint32_t(key.target))) {
            if(const auto tail=detail::ActiveZeroIncoming(key,authoring::Family::Accessory)) {
                AppendGlobalAuthor(accessoryTail,count,environment_author_codec::Encode(*tail));
                ++accessoryTailCount;
            }
        }
#endif
        selection.push_back(key.selected?1:0);++count;
    }
    if(!count){pmm_extension::Erase(document,kPmmKey);pmm_extension::Erase(document,kPmmSelectionKey);
#if !MMD_ORIGINAL_PROFILE
        pmm_extension::Erase(document,value_codec::kPmmKey);
        pmm_extension::Erase(document,kPmmAuthoredCamera);
        pmm_extension::Erase(document,kPmmAuthoredEnvironment);
        pmm_extension::Erase(document,kPmmAuthoredAccessory);
        pmm_extension::Erase(document,kPmmEnvironmentTail);
        pmm_extension::Erase(document,kPmmAccessoryTail);
#endif
        pmm_extension::Erase(document,kPmmNativeBone);pmm_extension::Erase(document,kPmmNativeCamera);return;}
    for(int i=0;i<4;++i)bytes[4+i]=selection[4+i]=std::uint8_t(count>>(8*i));
    const auto crc=PayloadCrc32(bytes);
    for(int i=0;i<4;++i)selection[8+i]=std::uint8_t(crc>>(8*i));
    if(nativeCount) {
        for(int i=0;i<4;++i){nativeBone[4+i]=std::uint8_t(nativeCount>>(8*i));nativeBone[8+i]=std::uint8_t(crc>>(8*i));}
        pmm_extension::Set(document,kPmmNativeBone,std::move(nativeBone));
    } else pmm_extension::Erase(document,kPmmNativeBone);
    if(nativeCameraCount) {
        for(int i=0;i<4;++i){nativeCamera[4+i]=std::uint8_t(nativeCameraCount>>(8*i));nativeCamera[8+i]=std::uint8_t(crc>>(8*i));}
        pmm_extension::Set(document,kPmmNativeCamera,std::move(nativeCamera));
    } else pmm_extension::Erase(document,kPmmNativeCamera);
#if !MMD_ORIGINAL_PROFILE
    auto valueBytes=std::move(valueOverrides).Finish(crc);
    if(valueBytes.empty())pmm_extension::Erase(document,value_codec::kPmmKey);
    else pmm_extension::Set(document,value_codec::kPmmKey,std::move(valueBytes));
    StoreGlobalAuthors(document,kPmmAuthoredCamera,std::move(authoredCamera),authoredCameraCount,crc);
    StoreGlobalAuthors(document,kPmmAuthoredEnvironment,std::move(authoredEnvironment),authoredEnvironmentCount,crc);
    StoreGlobalAuthors(document,kPmmAuthoredAccessory,std::move(authoredAccessory),authoredAccessoryCount,crc);
    StoreGlobalAuthors(document,kPmmEnvironmentTail,std::move(environmentTail),environmentTailCount,crc);
    StoreGlobalAuthors(document,kPmmAccessoryTail,std::move(accessoryTail),accessoryTailCount,crc);
#endif
    pmm_extension::Set(document,kPmmKey,std::move(bytes));
    pmm_extension::Set(document,kPmmSelectionKey,std::move(selection));
}
static void RestoreMetadata(MMDApp& app,const pmm_extension::Document& document) {
    if(const auto* cursor=pmm_extension::Find(document,"org.mikudancestudio.timeline.signed_cursor.v1");cursor && cursor->value.size()==8) {
        const auto frame=static_cast<std::int32_t>(Read32(cursor->value.data()));
        const auto scroll=static_cast<std::int32_t>(Read32(cursor->value.data()+4));
        if(frame>=frame_limits::minimum && frame<=frame_limits::maximum && scroll>=frame_limits::minimum && scroll<=frame_limits::maximum) {
            app.CurrentFrame()=frame;
            timeline_scroll::Set(app, scroll);
            // The standard PMM fields populated the edit before the extension
            // restored the signed cursor.
            if(const HWND window=app.MainWindow()) {
                char text[32]{};
                sprintf_s(text,"%d",frame);
                SetDlgItemTextA(window,panel::kCurrentFrameEdit,text);
            }
        }
    }
    if(const auto* bounds=pmm_extension::Find(document,"org.mikudancestudio.timeline.signed_play_range.v1");bounds && bounds->value.size()==8 && app.MainWindow()) {
        for(int i=0;i<2;++i) {
            const auto value=static_cast<std::int32_t>(Read32(bounds->value.data()+i*4));
            if(value<frame_limits::minimum || value>frame_limits::maximum)continue;
            char text[64]{};sprintf_s(text,"%d",value);
            SetDlgItemTextA(app.MainWindow(),i?panel::kPlayStopFrameEdit:panel::kPlayStartFrameEdit,text);
        }
    }
}
bool Load(MMDApp& app,const pmm_extension::Document& document,const std::vector<PmmModelAdaptation>& adaptations) {
#if MMD_ORIGINAL_PROFILE
    (void)adaptations;
#endif
    const auto* payload=pmm_extension::Find(document,kPmmKey);
#if !MMD_ORIGINAL_PROFILE
    const auto* valueRecord=pmm_extension::Find(document,value_codec::kPmmKey);
    if(valueRecord&&!payload)return false;
#endif
    if(!payload){Reset(&app);RestoreMetadata(app,document);return true;}
    const auto& bytes=payload->value;constexpr auto stride=kPmmKeyStride;
    if(bytes.size()<8 || Read32(bytes.data())!=1)return false;
    const auto count=Read32(bytes.data()+4);
    if(std::uint64_t(count)*stride!=bytes.size()-8)return false;
    const auto* selection=SelectionFlags(document,bytes,count);
    const uint8_t* native=nullptr;
    uint32_t nativeRemaining=0;
    if(const auto* record=pmm_extension::Find(document,kPmmNativeBone)) {
        const auto& values=record->value;
        if(values.size()<12||Read32(values.data())!=1)return false;
        // An older host may preserve this record while changing the base keys.
        // Such a record no longer identifies the rows to which it belonged.
        if(Read32(values.data()+8)==PayloadCrc32(bytes)) {
            nativeRemaining=Read32(values.data()+4);
            if(nativeRemaining>count||uint64_t(nativeRemaining)*kNativeBoneStride!=values.size()-12)return false;
            native=values.data()+12;
            for(uint32_t j=0;j<nativeRemaining;++j) {
                const auto* entry=native+size_t(j)*kNativeBoneStride;
                const auto index=Read32(entry),flags=Read32(entry+4);
                if(index>=count||(j&&index<=Read32(entry-kNativeBoneStride))||flags>3||flags==2||
                    Read32(bytes.data()+8+size_t(index)*stride+4)!=0||
                    std::any_of(entry+8,entry+kNativeBoneStride,[](uint8_t value){return value>127;}))return false;
            }
        }
    }
    const uint8_t* cameraNative=nullptr;
    uint32_t cameraRemaining=0;
    if(const auto* record=pmm_extension::Find(document,kPmmNativeCamera)) {
        const auto& values=record->value;
        if(values.size()<12||Read32(values.data())!=1)return false;
        if(Read32(values.data()+8)==PayloadCrc32(bytes)) {
            cameraRemaining=Read32(values.data()+4);
            if(cameraRemaining>count||uint64_t(cameraRemaining)*kNativeCameraStride!=values.size()-12)return false;
            cameraNative=values.data()+12;
            for(uint32_t j=0;j<cameraRemaining;++j) {
                const auto* entry=cameraNative+size_t(j)*kNativeCameraStride;
                const auto index=Read32(entry);
                if(index>=count||(j&&index<=Read32(entry-kNativeCameraStride)))return false;
                const auto* row=bytes.data()+8+size_t(index)*stride;
                if(Read32(row+4)!=2||Read32(row+8)!=2||
                    std::any_of(entry+4,entry+kNativeCameraStride,[](uint8_t value){return value>127;}))return false;
            }
        }
    }
#if !MMD_ORIGINAL_PROFILE
    value_codec::Decoder valueOverrides;
    if(valueRecord&&!valueOverrides.Begin(valueRecord->value,PayloadCrc32(bytes),count))return false;
    std::vector<GlobalAuthorEntry> cameraAuthors;
    if (const auto* record=pmm_extension::Find(document,kPmmAuthoredCamera)) {
        if (!DecodeCameraAuthors(record->value,bytes,count,cameraNative,cameraRemaining,cameraAuthors)) {
            if(valueRecord)return false;
            runtime_log::Write("Invalid or stale PMM negative camera curves; using registered keys");
        } else {
            RemapGlobalAuthorParents(app,adaptations,9,cameraAuthors);
        }
    }
    std::vector<GlobalAuthorEntry> environmentAuthors;
    if(const auto* record=pmm_extension::Find(document,kPmmAuthoredEnvironment)) {
        if(!DecodeScalarAuthors(record->value,bytes,count,ScalarAuthorRecord::Environment,environmentAuthors))
            runtime_log::Write("Invalid or stale PMM negative environment curves; using registered keys");
    }
    std::vector<GlobalAuthorEntry> accessoryAuthors;
    if(const auto* record=pmm_extension::Find(document,kPmmAuthoredAccessory)) {
        if(!DecodeScalarAuthors(record->value,bytes,count,ScalarAuthorRecord::Accessory,accessoryAuthors)) {
            runtime_log::Write("Invalid or stale PMM negative accessory curves; using registered keys");
        } else {
            RemapGlobalAuthorParents(app,adaptations,10,accessoryAuthors);
        }
    }
    std::vector<GlobalAuthorEntry> environmentTails;
    if(const auto* record=pmm_extension::Find(document,kPmmEnvironmentTail)) {
        if(!DecodeScalarAuthors(record->value,bytes,count,ScalarAuthorRecord::EnvironmentTail,environmentTails))
            runtime_log::Write("Invalid or stale PMM environment curves into frame zero; using registered keys");
    }
    std::vector<GlobalAuthorEntry> accessoryTails;
    if(const auto* record=pmm_extension::Find(document,kPmmAccessoryTail)) {
        if(!DecodeScalarAuthors(record->value,bytes,count,ScalarAuthorRecord::AccessoryTail,accessoryTails)) {
            runtime_log::Write("Invalid or stale PMM accessory curves into frame zero; using registered keys");
        } else {
            RemapGlobalAuthorParents(app,adaptations,10,accessoryTails);
        }
    }
    size_t nextAuthor=0,nextEnvironmentAuthor=0,nextAccessoryAuthor=0,nextEnvironmentTail=0,nextAccessoryTail=0;
#endif
    State pending;
    std::set<std::tuple<unsigned,unsigned,unsigned,int>> unique;
    for(unsigned i=0;i<count;++i) {
        const auto* row=bytes.data()+8+std::size_t(i)*stride;
        const auto slot=Read32(row),kind=Read32(row+4),target=Read32(row+8);
        const auto frame=static_cast<std::int32_t>(Read32(row+12));
        const bool selected=selection && selection[i]!=0;
        const uint8_t* nativeKey=nullptr;
        if(nativeRemaining&&Read32(native)==i){nativeKey=native;native+=kNativeBoneStride;--nativeRemaining;}
        const uint8_t* nativeCameraKey=nullptr;
        if(cameraRemaining&&Read32(cameraNative)==i){nativeCameraKey=cameraNative;cameraNative+=kNativeCameraStride;--cameraRemaining;}
        if(!unique.emplace(slot,kind,target,frame).second)return false;
        authoring::CurvesPtr valueCurves;
#if !MMD_ORIGINAL_PROFILE
        if(valueRecord&&!valueOverrides.Consume(i,row,nativeCameraKey?nativeCameraKey:nativeKey,valueCurves))return false;
        if(valueCurves&&nextAuthor<cameraAuthors.size()&&cameraAuthors[nextAuthor].row==i)return false;
#endif
        if(kind==2) {
            if(slot!=255 || !((target>=2 && target<=5)||(target>=1000 && target<1255)) || frame>=0 || frame<frame_limits::minimum)return false;
            Values values{};for(unsigned j=0;j<16;++j){std::uint64_t bits=0;for(int k=0;k<8;++k)bits|=std::uint64_t(row[36+j*8+k])<<(8*k);std::memcpy(&values[j],&bits,8);if(!std::isfinite(values[j]))return false;}
            if(!GlobalValid(values,int(target)))return false;
#if !MMD_ORIGINAL_PROFILE
            authoring::Ptr accessoryAuthor,accessoryTail;
            // Consume the entry even if this accessory did not load. Later
            // entries still bind their original file row indices.
            if(nextAccessoryAuthor<accessoryAuthors.size()&&accessoryAuthors[nextAccessoryAuthor].row==i)
                accessoryAuthor=std::move(accessoryAuthors[nextAccessoryAuthor++].data);
            if(nextAccessoryTail<accessoryTails.size()&&accessoryTails[nextAccessoryTail].row==i)
                accessoryTail=std::move(accessoryTails[nextAccessoryTail++].data);
#endif
            const void* identity=target>=1000 ? static_cast<const void*>(app.AccessorySlot(target-1000)) : &app;
            if(identity) {
                Key key{nullptr,identity,int(target),frame,false,selected,values};
                if(nativeCameraKey||valueCurves) {
                    authoring::NativeData data{};
                    if(nativeCameraKey) {
                        data.cameraControlsPresent=true;
                        std::copy_n(nativeCameraKey+4,24,data.cameraControls.begin());
                    }
                    const auto mode=valueCurves?authoring::Mode::Authored:authoring::Mode::Native;
                    key.author=authoring::Make(authoring::Family::Camera,mode,data,std::move(valueCurves));
                }
#if !MMD_ORIGINAL_PROFILE
                if(target==2) key.values[10]=curve_host::RemapPmmParentBone(app,adaptations,key.values[9],key.values[10]);
                if(nextAuthor<cameraAuthors.size()&&cameraAuthors[nextAuthor].row==i)
                    key.author=std::move(cameraAuthors[nextAuthor++].data);
                if(nextEnvironmentAuthor<environmentAuthors.size()&&environmentAuthors[nextEnvironmentAuthor].row==i)
                    key.author=std::move(environmentAuthors[nextEnvironmentAuthor++].data);
                if(AccessoryTarget(target)) {
                    key.values[11]=curve_host::RemapPmmParentBone(app,adaptations,key.values[10],key.values[11]);
                    key.author=std::move(accessoryAuthor);
                    if(accessoryTail) {
                        key.zeroIncoming=std::move(accessoryTail);
                        key.zeroIncomingFrom=frame;
                    }
                }
                if(nextEnvironmentTail<environmentTails.size()&&environmentTails[nextEnvironmentTail].row==i) {
                    key.zeroIncoming=std::move(environmentTails[nextEnvironmentTail++].data);
                    key.zeroIncomingFrom=frame;
                }
#endif
                Upsert(pending,key);
            }
            continue;
        }
        if(kind==3) {
            if(slot>=255 || frame>=0 || frame<frame_limits::minimum)return false;
            if(static_cast<std::int32_t>(target)>=0)return false;
            auto* model=app.ModelSlot(slot);if(!model)continue;
            Values values{};for(unsigned j=0;j<16;++j){std::uint64_t bits=0;for(int k=0;k<8;++k)bits|=std::uint64_t(row[36+j*8+k])<<(8*k);std::memcpy(&values[j],&bits,8);if(!std::isfinite(values[j]))return false;}
            Key key{model,mdl::Mdl(model)->boneTable,static_cast<std::int32_t>(target),frame,false,selected,values};
            if(key.target<=-1000000) {
                if(!Integer(values[0],-2,254) || !Integer(values[1],-1,frame_limits::maximum))return false;
#if !MMD_ORIGINAL_PROFILE
                if (values[0] >= 0)
                    key.values[1] = curve_host::RemapPmmParentBone(app, adaptations, values[0], values[1]);
#endif
            } else if(!Integer(values[0],0,1))return false;
            if(Current(app,key))Upsert(pending,key);continue;
        }
        if(slot>=255 || kind>1 || frame>=0 || frame<frame_limits::minimum)return false;
        auto* model=app.ModelSlot(slot);if(!model)continue;auto& record=*mdl::Mdl(model);
        if(target>=(kind ? record.morphCount : record.boneCount))continue;
        const char* name=kind ? record.morphs[target].name : record.boneTable[target].name;
        if(std::memcmp(name,row+16,20))continue;
        Values values{};for(unsigned j=0;j<16;++j){std::uint64_t bits=0;for(int k=0;k<8;++k)bits|=std::uint64_t(row[36+j*8+k])<<(8*k);std::memcpy(&values[j],&bits,8);}
        if(!Valid(values,kind!=0))return false;
        Key key{model,kind ? static_cast<const void*>(record.morphs) : record.boneTable,int(target),frame,kind!=0,selected,values};
        if(nativeKey||valueCurves) {
            authoring::NativeData data{};
            if(nativeKey) {
                const auto flags=Read32(nativeKey+4);
                data.boneControlsPresent=data.scaleControlsPresent=true;
                data.physicsPresent=(flags&1)!=0;data.physicsDisabled=(flags&2)!=0;
                std::copy_n(nativeKey+8,16,data.boneControls.begin());
                std::copy_n(nativeKey+24,4,data.scaleControls.begin());
            }
            const auto mode=valueCurves?authoring::Mode::Authored:authoring::Mode::Native;
            key.author=authoring::Make(authoring::Family::Bone,mode,data,std::move(valueCurves));
        }
        const auto before=pending.keys.size();Upsert(pending,key);if(pending.keys.size()==before)return false;
    }
#if !MMD_ORIGINAL_PROFILE
    if(!valueOverrides.Complete())return false;
#endif
    states[&app]=std::move(pending);
#if !MMD_ORIGINAL_PROFILE
    app.RetireFrameCopies();
#endif
    RestoreMetadata(app,document);return true;
}
void SelectRange(MMDApp* app,int first,int last) {
    auto found=states.find(app);if(found==states.end())return;
    const HWND combo=GetDlgItem(app->MainWindow(),panel::kRegisterScopeCombo);
    const auto row=combo ? SendMessageW(combo,CB_GETCURSEL,0,0) : CB_ERR;
    const auto item=row==CB_ERR ? FrameTrackItem(FrameScope::AllFrames,0)
        : static_cast<unsigned>(SendMessageW(combo,CB_GETITEMDATA,row,0));
    const auto scope=FrameItemScope(item);
    for(auto& key:found->second.keys) {
        key.selected=false;
        if(!Current(*app,key) || key.frame<first || key.frame>last)continue;
        if(app->CameraMode()) {key.selected=!key.model && (row==CB_ERR || GlobalRow(*app,key)==row);continue;}
        if(key.model!=app->SelectedModel())continue;
        const auto& record=*mdl::Mdl(key.model);
        if(scope==FrameScope::AllFrames)key.selected=true;
        else if(scope==FrameScope::AllBones)key.selected=!key.morph && key.target>=0;
        else if(scope==FrameScope::AllMorphs)key.selected=key.morph;
        else if(scope==FrameScope::Display)key.selected=key.target<0;
        else if(scope==FrameScope::Bone || scope==FrameScope::Morph)
            key.selected=key.morph==(scope==FrameScope::Morph) && key.target>=0 && unsigned(key.target)==FrameItemIndex(item);
        else if(scope==FrameScope::SelectedBones)key.selected=!key.morph && key.target>=0 && record.boneSelection[key.target];
        else if(scope==FrameScope::SelectedMorphs && key.morph) {
            for(unsigned i=0;i<mdl::FacialFrameCount(record);++i)if(record.displayFrames[i].selected && mdl::FrameTargetIndex(record.displayFrames[i])==key.target)key.selected=true;
        } else if(scope==FrameScope::NamedTrack && key.target>=0) {
            char name[256]{};GetWindowTextA(combo,name,sizeof(name));
            key.selected=std::strcmp(name,key.morph?record.morphs[key.target].name:record.boneTable[key.target].name)==0;
        }
    }
}
CopyResult CopySelected(MMDApp* app, bool refreshControls) noexcept try {
    if(!app)return CopyResult::Failed;
    const auto found=states.find(app);
    if(found==states.end())return CopyResult::Empty;
    auto& state=found->second;
    const bool selected=std::any_of(state.keys.begin(),state.keys.end(),[&](const Key& key){
        return key.selected && InActiveTimeline(*app,key) && Current(*app,key);
    });
    if(!selected){state.clipboard.clear();return CopyResult::Empty;}
    // Preserve the legacy adapter here. It is not a lossless signed source.
    auto clipboard=NativeClipboard(app);
    if(!clipboard.empty()) {
        const int first=NativeSelectionFirst(app);
        for(auto& key:clipboard)key.frame+=first;
    }
    for(auto key:state.keys)if(key.selected && InActiveTimeline(*app,key) && Current(*app,key)){
        // Copying a registration does not copy the track's edge into frame
        // zero. A genuine move keeps the old anchor in the carrier instead.
        key.zeroIncoming.reset();
        key.zeroIncomingFrom=0;
        clipboard.push_back(std::move(key));
    }
    int first=0;for(const auto& key:clipboard)first=std::min(first,key.frame);
    for(auto& key:clipboard)key.clipboardOffset=std::int64_t(key.frame)-first;
    state.clipboard.swap(clipboard);
    if(refreshControls)RefreshControls(app);
    return CopyResult::Copied;
} catch(const std::bad_alloc&) {
    ClearClipboard(app);
    return CopyResult::Memory;
} catch(...) {
    ClearClipboard(app);
    return CopyResult::Failed;
}
bool Command(MMDApp* app,unsigned id,bool useCopyReceipt) try {
    if(id==420)return CopySelected(app)!=CopyResult::Empty;
#if !MMD_ORIGINAL_PROFILE
    if(TryBoundNegativeCommand(app,id,useCopyReceipt))return true;
#else
    (void)useCopyReceipt;
#endif
    if(id==421 && app->CurrentFrame()<0) {
        auto& state=states[app];if(state.clipboard.empty()) {
            state.clipboard=NativeClipboard(app);
            for(auto& key:state.clipboard)key.clipboardOffset=key.frame;
        }
    }
    auto found=states.find(app);if(found==states.end())return false;auto& state=found->second;
    const bool selected=std::any_of(state.keys.begin(),state.keys.end(),[&](const Key& k){return k.selected && InActiveTimeline(*app,k) && Current(*app,k);});
    if(id==421 && !state.clipboard.empty()) {
        auto pasted=state.clipboard;
        for(auto& key:pasted)if(!PasteTarget(app,key))return true;
        if(pasted.empty())return true;
        for(const auto& key:pasted)if(std::int64_t(app->CurrentFrame())+key.clipboardOffset>frame_limits::maximum ||
            std::int64_t(app->CurrentFrame())+key.clipboardOffset<frame_limits::minimum)return true;
        AbortDrag(state);History(state);for(auto key:pasted){key.frame=int(std::int64_t(app->CurrentFrame())+key.clipboardOffset);
            if(key.frame<0)Upsert(state,key);
            else if(key.model) {
                Apply(key.model,key.target,key.morph,key.values);
                if(key.target<0)RegisterDisplayKeyCurrent(key.model,key.frame);
                else if(key.morph)RegisterMorphKeyCurrent(key.model,key.target,key.frame);
                else {
                    auto& record=*mdl::Mdl(key.model);
                    std::vector<unsigned char> selection(record.boneSelection,record.boneSelection+record.boneCount);
                    std::fill_n(record.boneSelection,record.boneCount,0);record.boneSelection[key.target]=1;
                    RegisterSelectedBoneKeys(key.model,key.frame,0);
                    std::copy(selection.begin(),selection.end(),record.boneSelection);
                }
            } else {
                ApplyGlobal(app,key.target,key.values);
                if(key.target==2)RegisterCameraState(app,key.frame);
                else if(key.target==3)RegisterLightState(app,key.frame);
                else if(key.target==4)RegisterSelfShadowState(app,key.frame);
                else if(key.target==5)RegisterGravityKeyCurrent(app,key.frame);
                else if(key.target>=1000)RegisterAccessoryKey(app,key.frame,key.target-1000);
            }
        }Changed(app);return true;
    }
    if(id==423 && selected) {
        AbortDrag(state);History(state);state.keys.erase(std::remove_if(state.keys.begin(),state.keys.end(),[&](const Key& k){return k.selected && InActiveTimeline(*app,k) && Current(*app,k);}),state.keys.end());
        ++state.keysGeneration;
        if(app->MainWindow())RefreshAfterFrameApply(app);Changed(app);return true;
    }
    if(id==400 || id==401) {
        AbortDrag(state);
        auto& from=id==400 ? state.undo : state.redo;auto& to=id==400 ? state.redo : state.undo;
        if(from.empty())return false;
        if(app->CurrentFrame()>=0 && !from.back().drag)return false;
        auto now=Snapshot(state);now.drag=from.back().drag;
        const auto& prior=from.back();
#if MMD_ORIGINAL_PROFILE
        const bool nativeCurrent=!now.model || now.nativeCursor==prior.nativeCursor;
#else
        const bool nativeCurrent=!now.model || legacy_undo::Matches(*mdl::Mdl(now.model),prior.nativeCursor);
#endif
        if(now.model!=prior.model || !nativeCurrent) {
            if(id==401)state.redo.clear();
            return false;
        }
        to.push_back(now);
        state.legacyCursor = from.back().legacyCursor;
        state.keys=std::move(from.back().keys);from.pop_back();
        ++state.keysGeneration;
        if(app->MainWindow())RefreshAfterFrameApply(app);Changed(app);return true;
    }
    return false;
} catch(...) {
    return id==400 || id==401 || id==420 || id==421 || id==423;
}
void Draw(MMDApp* app,void* dc,void* icons,int columns,int height) {
    auto found=states.find(app);if(found==states.end())return;
    const KeyRows rows(app);
    for(const auto& key:DragReadout(found->second)) {
        const auto column=DragReadoutFrame(found->second,key)-app->state.timelineStartFrame;
        if(column<0 || column>=columns || !InActiveTimeline(*app,key) || !Current(*app,key))continue;
        const int x=TimelineLabelRight(app)+4+MainPanelVerticalLayout::FramePitch()*int(column);
        ForEachRow(*app,key,rows,[&](int row){
            const int y=14*row+17;
            if(!VisibleRow(key,row) || y>=height)return;
            BitBlt(HDC(dc),x,y,11,11,HDC(icons),44,0,SRCAND);
            BitBlt(HDC(dc),x,y,11,11,HDC(icons),key.selected?22:0,0,SRCPAINT);
        });
    }
}
bool SelectCell(MMDApp* app,int frame,int row,bool additive) {
    auto found=states.find(app);if(found==states.end())return false;bool hit=false;
    const KeyRows rows(app);
    for(auto& key:found->second.keys)if(Current(*app,key) && (app->CameraMode()?!key.model:key.model==app->SelectedModel())) {
        if(key.frame==frame && AnyRow(*app,key,rows,[&](int keyRow){return keyRow==row;})) {
            key.selected=additive ? !key.selected : true;hit=true;
        }
        else if(!additive)key.selected=false;
    }
    return hit;
}
bool CellSelected(MMDApp* app,int frame,int row) {
    auto found=states.find(app);if(found==states.end())return false;
    const KeyRows rows(app);
    return std::any_of(DragReadout(found->second).begin(),DragReadout(found->second).end(),[&](const Key& key){
        return Current(*app,key) && (app->CameraMode()?!key.model:key.model==app->SelectedModel()) &&
            DragReadoutFrame(found->second,key)==frame && key.selected &&
            AnyRow(*app,key,rows,[&](int keyRow){return keyRow==row;});
    });
}
namespace {
void PrepareDragSelection(MMDApp* app,State& state) {
        for(std::size_t i=0;i<state.keys.size();++i) {
            const auto& key=state.keys[i];
            if(key.selected && Current(*app,key) && (app->CameraMode()?!key.model:key.model==app->SelectedModel()))
                state.dragging.emplace_back(i,key.frame);
        }
        // Only the nearest selected key on either side of a stationary key
        // can hit it first. A fully selected timeline has no such boundaries.
        std::map<DragTrack,std::vector<int>> moving;
        std::int64_t low=frame_limits::minimum,high=frame_limits::maximum;
        for(const auto& [index,frame]:state.dragging) {
            low=std::max(low,std::int64_t(frame_limits::minimum)-frame);
            high=std::min(high,std::int64_t(-1)-frame);
            if(state.dragging.size()!=state.keys.size())
                moving[TrackOf(state.keys[index])].push_back(frame);
        }
        if(!moving.empty()) {
            for(auto& row:moving)std::sort(row.second.begin(),row.second.end());
            auto selected=state.dragging.begin();
            for(std::size_t i=0;i<state.keys.size();++i) {
                if(selected!=state.dragging.end()&&selected->first==i){++selected;continue;}
                const auto& key=state.keys[i];
                const auto row=moving.find(TrackOf(key));
                if(row==moving.end())continue;
                const auto& frames=row->second;
                const auto [before,after]=std::equal_range(frames.begin(),frames.end(),key.frame);
                if(before!=frames.begin())high=std::min(high,std::int64_t(key.frame)-1-*(before-1));
                if(after!=frames.end())low=std::max(low,std::int64_t(key.frame)+1-*after);
            }
        }
        state.dragMin=low;state.dragMax=high;
        state.dragGeneration=state.keysGeneration;
}
}

#if !MMD_ORIGINAL_PROFILE
#include "negative_timeline_draft.inc"
#include "negative_rate.inc"
#include "negative_value.inc"
#endif
void BeginDrag(MMDApp* app) {
    if(!app)return;
    auto found=states.find(app);
#if !MMD_ORIGINAL_PROFILE
    if(found==states.end()&&TimelineMoveHistory(*app)) {
        try {found=states.try_emplace(app).first;}catch(...) {return;}
    }
#endif
    if(found==states.end())return;
    auto& state=found->second;
#if !MMD_ORIGINAL_PROFILE
    if(state.boundDrag && state.boundDrag->pluginGesture)return;
#endif
    AbortDrag(state);
    try {
        PrepareDragSelection(app,state);
#if !MMD_ORIGINAL_PROFILE
        BeginBoundDrag(*app, state);
#endif
    } catch (...) {
        AbortDrag(state);
#if !MMD_ORIGINAL_PROFILE
        // A failed press must keep ownership until release. Otherwise the UI
        // could continue through the native write path without a journal entry.
        if (TimelineMoveHistory(*app)) { state.boundDragOwned = true; return; }
#endif
        throw;
    }
}

void Drag(MMDApp* app,int offset) {
    auto found=states.find(app);if(found==states.end())return;
    auto& state=found->second;
#if !MMD_ORIGINAL_PROFILE
    if (state.boundDragOwned) {
        if (state.boundDrag && !state.boundDrag->pluginGesture) SampleBoundDrag(*app, state, offset);
        return;
    }
#endif
    if(state.dragging.empty())return;
    // The plan stores positions from the press-time key vector. If any command
    // inserted, removed or replaced keys since then, those positions are stale:
    // abort instead of touching an unrelated key.
    if(state.dragGeneration!=state.keysGeneration){AbortDrag(state);return;}
    // Preserve track order, spacing and frame-zero boundary. Always use the
    // press snapshot so reversing direction restores the original frames.
    const int effective=int(std::clamp(std::int64_t(offset),state.dragMin,state.dragMax));
    if(effective==state.dragOffset)return;
    if(state.keysGeneration==UINT64_MAX){AbortDrag(state);return;}
    // Validate the whole plan before writing anything, so a stale entry can
    // never leave a half-applied drag behind.
    for(const auto& item:state.dragging)if(item.first>=state.keys.size()){AbortDrag(state);return;}
    if(!state.dragHistory){History(state);state.undo.back().drag=true;state.dragHistory=true;}
    for(const auto& [index,frame]:state.dragging)state.keys[index].frame=frame+effective;
    state.dragGeneration=++state.keysGeneration;
    state.dragOffset=effective;app->SceneModified()=1;RefreshControls(app);
}
void EndDrag(MMDApp* app) {
    auto found=states.find(app);if(found==states.end())return;
#if !MMD_ORIGINAL_PROFILE
    if (found->second.boundDragOwned) {
        if (!found->second.boundDrag || !found->second.boundDrag->pluginGesture)
            FinishBoundDrag(*app, found->second);
        return;
    }
#endif
    AbortDrag(found->second);
}
void CancelDrag(MMDApp* app) noexcept {
    const auto found = states.find(app);
    if (found != states.end()) AbortDrag(found->second);
}
bool BoundDragActive(MMDApp* app) noexcept {
    const auto found = states.find(app);
    if(found != states.end() && found->second.boundDragOwned)return true;
#if !MMD_ORIGINAL_PROFILE
    // Even failure to allocate the very first private state must own the UI
    // route until release, so a positive-only drag cannot fall into old writes.
    if(app&&TimelineMoveHistory(*app)&&app->SelectionBoxDragging()&&app->TimelineSelectionChanged())return true;
#endif
    return false;
}
int NativeDragOffset(MMDApp* app) noexcept {
#if !MMD_ORIGINAL_PROFILE
    const auto found=states.find(app);
    if(found!=states.end()&&found->second.boundDragOwned&&found->second.boundDrag&&
        (found->second.boundDrag->transaction||found->second.boundDrag->deferred))
        return found->second.dragOffset;
#endif
    return 0;
}
void SelectBox(MMDApp* app,std::int64_t first,std::int64_t last,int top,int bottom,bool selected,bool additive) {
    auto found=states.find(app);if(found==states.end())return;
    const KeyRows rows(app);
    for(auto& key:found->second.keys)if(Current(*app,key) && (app->CameraMode()?!key.model:key.model==app->SelectedModel())) {
        const bool hit=key.frame>=first && key.frame<last && AnyRow(*app,key,rows,[&](int row){
            return VisibleRow(key,row) && row>=top && row<bottom;
        });
        if(hit)key.selected=selected;
        else if(!additive)key.selected=false;
    }
}
void SelectColumns(MMDApp* app) {
    auto found=states.find(app);if(found==states.end())return;
    const auto active=[&](const Key& key){return Current(*app,key) && (app->CameraMode()?!key.model:key.model==app->SelectedModel());};
    std::vector<int> frames;
    for(const auto& key:found->second.keys)if(active(key) && key.selected)frames.push_back(key.frame);
    for(auto& key:found->second.keys)if(active(key) && std::find(frames.begin(),frames.end(),key.frame)!=frames.end())key.selected=true;
}
#include "negative_copy_source.inc"
}
