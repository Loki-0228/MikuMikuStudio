#include "native_morph_commands.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "native_pose_scope.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ui_control_readout.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace mikumikustudio::plugins {
namespace {
int MorphSliderPosition(float value) noexcept {
    const double scaled=(std::clamp)(double(value)*100.0,double((std::numeric_limits<int>::min)()),
        double((std::numeric_limits<int>::max)()));
    const int nearest=static_cast<int>(std::round(scaled));
    // Recover a representable authored tick on rejection/undo as well as
    // during live refresh. Keep legacy truncation for non-percent weights.
    return static_cast<float>(double(nearest)/100.0)==value?nearest:static_cast<int>(scaled);
}
bool Ready(MMDApp& app, HWND slider = nullptr) noexcept {
    bool ownSlider=false;
    for(int lane=0;slider && app.MainWindow() && lane<4;++lane)
        ownSlider=ownSlider || slider==GetDlgItem(app.MainWindow(),505+lane*5);
    const auto capture=GetCapture();
    return !app.CameraMode() && !app.PlaybackActive() && !app.FrameStepPlayback() &&
        !app.state.recordPlaybackStartPending && !app.SceneMutationInProgress() &&
        !bake::UiLocked() && !SceneSaveBlocksEdits() && (!capture || (ownSlider && capture==slider)) &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !app.GravitySettingDialog() && !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() &&
        !app.state.accessoryEditDialogOpen && !NativeModelOutlineDialogBlocks(app);
}
// Non-owning scalar history follows the same chronological object lifetime
// rules as accessory scalars. Controlled import/delete nodes retain resources.
struct MorphValueChange final : HistoryChange, std::enable_shared_from_this<MorphValueChange> {
    MMDApp& app;
    const unsigned slot, index;
    unsigned char* const model;
    const MmsId id;
    mdl::MorphRecord* const table;
    const unsigned count;
    const std::uint64_t pool;
    const mdl::MorphPanel panel;
    const std::uint8_t type;
    std::array<char,20> name{};
    const float before, after;
    std::uint64_t generation=1;
    bool applied=false, published=false;
    MorphValueChange(MMDApp& a,unsigned s,unsigned i,float value) : app(a),slot(s),index(i),model(a.ModelSlot(s)),
        id(SceneObjectIdentity(model).id),table(mdl::Mdl(model)->morphs),count(mdl::Mdl(model)->morphCount),
        pool(mdl::MorphKeyPoolIdentity(mdl::Mdl(model)->morphKeys)),panel(table[i].panel),type(table[i].type),before(table[i].value),after(value) {
        std::memcpy(name.data(),table[i].name,name.size());
    }
    bool Current() const noexcept {
        if(app.ModelSlot(slot)!=model || !SceneObjectPresent(model,id))return false;
        const auto& live=*mdl::Mdl(model);
        return live.morphs==table && live.morphCount==count && pool && mdl::MorphKeyPoolIdentity(live.morphKeys)==pool &&
            table[index].panel==panel && table[index].type==type && !std::memcmp(table[index].name,name.data(),name.size());
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<MorphValueChange> source;
        const bool forward;
        const std::uint64_t generation,objectGeneration;
        const int frame;
        const float expected;
        bool consumed=false;
        Candidate(std::shared_ptr<MorphValueChange> value,bool direction) : source(std::move(value)),forward(direction),
            generation(source->generation),objectGeneration(SceneObjectIdentity(source->model).generation),
            frame(source->app.CurrentFrame()),expected(source->table[source->index].value) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->generation==generation && forward!=source->applied && source->Current() &&
                SceneObjectIdentity(source->model).generation==objectGeneration && source->app.CurrentFrame()==frame && source->table[source->index].value==expected;
        }
        void Publish() noexcept override {
            if(!IsCurrent())std::terminate();
            source->table[source->index].value=forward?source->after:source->before;
            source->published=true;source->applied=forward;++source->generation;consumed=true;
        }
    };
    MmsResult Prepare(bool forward,std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();return Boundary([&]() -> MmsResult {
            if(!Current() || forward==applied || (!published && table[index].value!=before))return MMS_E_STALE;
            if(generation==UINT64_MAX)return MMS_E_NOT_READY;
            if(!std::isfinite(table[index].value))return MMS_E_ARGUMENT;
            out=std::make_unique<Candidate>(shared_from_this(),forward);return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {return sizeof(*this)+4*sizeof(void*);}
};
}
namespace {
MmsResult ApplyMorphValue(MMDApp& app,unsigned slot,unsigned morph,float value,bool& changed,HWND slider=nullptr) noexcept {
    changed=false;return Boundary([&]() -> MmsResult {
        auto* bound=BoundNativePoseHistory(&app);
        auto* history=bound ? bound : NativeHistory(&app);
        if(!history || !Ready(app,slider))return MMS_E_NOT_READY;
        if(slot>=kModelSlotCount || !std::isfinite(value))return MMS_E_ARGUMENT;
        if(const auto result=history->CheckNativeEdit())return result;
        auto* raw=app.ModelSlot(slot);if(!raw)return MMS_E_NOT_READY;
        const auto& model=*mdl::Mdl(raw);
        if(!model.morphs || morph>=model.morphCount)return MMS_E_ARGUMENT;
        if(!mdl::MorphKeyPoolIdentity(model.morphKeys))return MMS_E_NOT_READY;
        if(!std::isfinite(model.morphs[morph].value))return MMS_E_ARGUMENT;
        if(model.morphs[morph].value==value)return MMS_OK;
        std::shared_ptr<HistoryChange> change=std::make_shared<MorphValueChange>(app,slot,morph,value);
        if(!bound) {
            if(const auto result=GuardOrdinaryTimelineChange(app,*history,int(slot),change,slider))return result;
        }
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        if(const auto result=history->PrepareNative(kMorphWeightHistoryLabel,std::move(change),transaction,SharedHistory::NativeIntent::Adjustment))return result;
        if(const auto result=history->CommitNative(std::move(transaction)))return result;
        if(!bound && history->Mode()==SharedHistory::RecordingMode::AllOperations)DiscardOrdinaryTimelineRedo(app,int(slot));
        changed=true;
        Boundary([&]() -> MmsResult {PublishBoundPoseEdit(app,*history,false);RefreshBoundMorphReadout(app);return MMS_OK;});
        return MMS_OK;
    });
}
}
MmsResult ApplyBoundMorphValue(MMDApp& app,unsigned slot,unsigned morph,float value,bool& changed) noexcept {
    return ApplyMorphValue(app,slot,morph,value,changed);
}
namespace {
struct MorphSliderDrag {
    MMDApp* app=nullptr;
    HWND slider=nullptr;
    SharedHistory* history=nullptr;
    std::uint64_t sceneGeneration=0;
    int frame=0;
    unsigned slot=0;
    unsigned morph=0;
    int originTick=0;
    float origin=0.0f;
};
struct LastMorphRelease {
    HWND slider=nullptr;
    std::uint64_t sceneGeneration=0;
    int frame=0;
    int tick=0;
};
thread_local MorphSliderDrag g_morphDrag;
thread_local LastMorphRelease g_lastMorphRelease;
bool MatchesMorphDrag(MMDApp& app,HWND slider,SharedHistory* history,unsigned slot,unsigned morph) noexcept {
    return g_morphDrag.app==&app && g_morphDrag.slider==slider && g_morphDrag.history==history &&
        g_morphDrag.sceneGeneration==app.SceneGeneration() && g_morphDrag.frame==app.CurrentFrame() &&
        g_morphDrag.slot==slot && g_morphDrag.morph==morph;
}
}
bool TryCommitBoundMorphSlider(MMDApp* app,HWND slider,UINT scrollCode) noexcept {
    if(!app || (!BoundNativePoseHistory(app) && !NativeHistory(app)))return false;
    Boundary([&]() -> MmsResult {
        if(!slider || !app->MainWindow())return MMS_E_ARGUMENT;
        auto* bound=BoundNativePoseHistory(app);
        auto* history=bound ? bound : NativeHistory(app);
        if(!history)return MMS_E_NOT_READY;
        unsigned lane=0;
        while(lane<4 && slider!=GetDlgItem(app->MainWindow(),505+int(lane)*5))++lane;
        if(lane==4 || app->SelectedModelSlot()>=kModelSlotCount)return MMS_E_ARGUMENT;
        auto* raw=app->SelectedModel();if(!raw)return MMS_E_NOT_READY;
        auto& model=*mdl::Mdl(raw);const int index=model.selectedMorphs[lane];
        if(!model.morphs || index<0 || unsigned(index)>=model.morphCount)return MMS_E_ARGUMENT;
        const float before=model.morphs[index].value;
        if(!std::isfinite(before))return MMS_E_ARGUMENT;
        const auto tick=SendMessageW(slider,TBM_GETPOS,0,0);
        const double scaled=static_cast<double>(tick)/100.0;
        const unsigned slot=app->SelectedModelSlot();
        const unsigned morph=unsigned(index);
        if(scrollCode==TB_THUMBTRACK){
            g_lastMorphRelease={};
            const bool allowed=!(index==0 && model.physicsMode!=2) &&
                history->CheckNativeEdit()==MMS_OK && Ready(*app,slider) &&
                mdl::MorphKeyPoolIdentity(model.morphKeys) && std::isfinite(scaled);
            if(!allowed){
                if(MatchesMorphDrag(*app,slider,history,slot,morph)){
                    model.morphs[morph].value=g_morphDrag.origin;
                    g_morphDrag={};
                }
                const float current=model.morphs[morph].value;
                ui::SetTrackbarPositionIfChanged(slider,MorphSliderPosition(current));
                const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
                if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)){
                    char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",double(current));
                    ui::SetReadoutTextIfChangedA(edit,text);
                }
                return MMS_E_NOT_READY;
            }
            if(!MatchesMorphDrag(*app,slider,history,slot,morph)){
                g_morphDrag={app,slider,history,app->SceneGeneration(),app->CurrentFrame(),slot,morph,MorphSliderPosition(before),before};
            }
            model.morphs[morph].value=static_cast<float>(scaled);
            ui::SetTrackbarPositionIfChanged(slider,int(tick));
            const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
            if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)){
                char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",scaled);
                ui::SetReadoutTextIfChangedA(edit,text);
            }
            updates::RequestViewport(app,false);
            return MMS_OK;
        }
        if(scrollCode==TB_ENDTRACK && g_lastMorphRelease.slider==slider &&
           g_lastMorphRelease.sceneGeneration==app->SceneGeneration() &&
           g_lastMorphRelease.frame==app->CurrentFrame() &&
           g_lastMorphRelease.tick==int(tick)){
            g_lastMorphRelease={};
            return MMS_OK;
        }
        if(scrollCode!=TB_ENDTRACK)g_lastMorphRelease={};
        float commitValue=static_cast<float>(scaled);
        if(MatchesMorphDrag(*app,slider,history,slot,morph)){
            if(int(tick)==g_morphDrag.originTick)commitValue=g_morphDrag.origin;
            model.morphs[morph].value=g_morphDrag.origin;
            g_morphDrag={};
            if(scrollCode==TB_THUMBPOSITION)g_lastMorphRelease={slider,app->SceneGeneration(),app->CurrentFrame(),int(tick)};
        }
        bool changed=false;
        // Preserve the legacy index-zero gate, independently of editor safety.
        const auto result=(index==0 && model.physicsMode!=2)?MMS_E_NOT_READY:
            ApplyMorphValue(*app,slot,morph,commitValue,changed,slider);
        const float current=model.morphs[index].value;
        // The submitted tick is already range-clamped. Do not derive it from
        // narrowed .53f (which would produce 52). Rejections restore the author
        // value, even if the paired edit contains pending user text.
        const auto position=result==MMS_OK?int(tick):MorphSliderPosition(current);
        ui::SetTrackbarPositionIfChanged(slider,position);
        const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
        if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)) {
            char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",result==MMS_OK?scaled:double(current));
            ui::SetReadoutTextIfChangedA(edit,text);
        }
        return result;
    });
    return true;
}
void RefreshBoundMorphReadout(MMDApp& app) noexcept {
    if(!app.MainWindow() || app.CameraMode() || app.SelectedModelSlot()>=kModelSlotCount)return;
    const auto* model=mdl::Mdl(app.SelectedModel());if(!model || !model->morphs)return;
    for(unsigned lane=0;lane<4;++lane) {
        const int index=model->selectedMorphs[lane];const int editId=506+int(lane)*5;
        const auto edit=GetDlgItem(app.MainWindow(),editId);
        // Another command can refresh while the user is still typing here.
        if(!edit || SendMessageA(edit,EM_GETMODIFY,0,0) || index<0 || unsigned(index)>=model->morphCount)continue;
        const float value=model->morphs[index].value;if(!std::isfinite(value))continue;
        char text[64]{},previous[64]{};std::snprintf(text,sizeof(text),"%5.4f",double(value));GetWindowTextA(edit,previous,sizeof(previous));
        if(std::strcmp(text,previous))SetWindowTextA(edit,text);
        const auto position=MorphSliderPosition(value);
        const auto slider=GetDlgItem(app.MainWindow(),editId-1);
        const auto tick=SendMessageW(slider,TBM_GETPOS,0,0);
        // Preserve an already matching authored tick (e.g. 53 -> .53f).
        // Float multiplication can otherwise turn a later refresh into 52,
        // making the following ENDTRACK author an unintended second edit.
        if(static_cast<float>(double(tick)/100.0)!=value)
            ui::SetTrackbarPositionIfChanged(slider,position);
    }
}
}
#endif
