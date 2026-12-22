#include "native_morph_commands.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "native_pose_scope.hpp"
#include "../window/parameter_readout.hpp"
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

namespace mikumikustudio::plugins {
namespace {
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
    float preview=0.0f;
    std::uint64_t pool=0;
    const mdl::MorphRecord* table=nullptr;
};
thread_local MorphSliderDrag g_morphDrag;
thread_local HWND g_lastMorphRelease=nullptr;
thread_local HWND g_cancelledMorphSlider=nullptr;

// Reacquire the original target from the live scene. A replacement pool or
// a newer evaluation must never receive the old gesture's value.
mdl::MorphRecord* OwnedPreview(MMDApp& app,SharedHistory* history) noexcept {
    const auto& drag=g_morphDrag;
    if(drag.app!=&app || drag.history!=history || drag.sceneGeneration!=app.SceneGeneration() ||
       drag.frame!=app.CurrentFrame() || drag.slot>=kModelSlotCount)return nullptr;
    const auto* model=mdl::Mdl(app.ModelSlot(drag.slot));
    if(!model || model->morphs!=drag.table || drag.morph>=model->morphCount ||
       model->morphs[drag.morph].value!=drag.preview ||
       mdl::MorphKeyPoolIdentity(model->morphKeys)!=drag.pool)return nullptr;
    return &model->morphs[drag.morph];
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
        if(lane==4)return MMS_E_ARGUMENT;
        // TB_ENDTRACK only closes the previous TB_THUMBPOSITION, even if
        // changing targets has refreshed the thumb between the messages.
        if(scrollCode==TB_ENDTRACK && g_lastMorphRelease==slider){
            g_lastMorphRelease=nullptr;
            return MMS_OK;
        }
        if(scrollCode!=TB_ENDTRACK)g_lastMorphRelease=nullptr;
        const bool dragging=g_morphDrag.app==app && g_morphDrag.slider==slider;
        auto* preview=dragging?OwnedPreview(*app,history):nullptr;
        if(g_cancelledMorphSlider==slider || (dragging && (!preview || app->CameraMode() ||
           app->SelectedModelSlot()!=g_morphDrag.slot ||
           mdl::Mdl(app->SelectedModel())->selectedMorphs[lane]!=int(g_morphDrag.morph)))){
            if(preview)preview->value=g_morphDrag.origin;
            if(dragging)g_morphDrag={};
            g_cancelledMorphSlider=scrollCode==TB_THUMBTRACK?slider:nullptr;
            if(scrollCode==TB_THUMBPOSITION)g_lastMorphRelease=slider;
            RefreshBoundMorphReadout(*app);
            if(preview)updates::RequestViewport(app,false);
            return MMS_E_STALE;
        }
        if(app->SelectedModelSlot()>=kModelSlotCount)return MMS_E_ARGUMENT;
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
            const auto pool=dragging?g_morphDrag.pool:mdl::MorphKeyPoolIdentity(model.morphKeys);
            const bool allowed=!(index==0 && model.physicsMode!=2) &&
                history->CheckNativeEdit()==MMS_OK && Ready(*app,slider) &&
                pool && std::isfinite(scaled);
            if(!allowed){
                if(dragging){
                    model.morphs[morph].value=g_morphDrag.origin;
                    g_morphDrag={};
                    g_cancelledMorphSlider=slider;
                    updates::RequestViewport(app,false);
                }
                const float current=model.morphs[morph].value;
                ui::SetTrackbarPositionIfChanged(slider,ui::HundredthTick(current));
                const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
                if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)){
                    char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",double(current));
                    ui::SetReadoutTextIfChangedA(edit,text);
                }
                return MMS_E_NOT_READY;
            }
            if(!dragging){
                g_morphDrag={app,slider,history,app->SceneGeneration(),app->CurrentFrame(),slot,morph,
                             ui::HundredthTick(before),before,before,pool,model.morphs};
            }
            model.morphs[morph].value=g_morphDrag.preview=static_cast<float>(scaled);
            const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
            if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)){
                char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",scaled);
                ui::SetReadoutTextIfChangedA(edit,text);
                ui::PaintPendingReadout(edit);
            }
            updates::RequestViewport(app,false);
            return MMS_OK;
        }
        float commitValue=static_cast<float>(scaled);
        if(dragging){
            if(int(tick)==g_morphDrag.originTick)commitValue=g_morphDrag.origin;
            model.morphs[morph].value=g_morphDrag.origin;
            g_morphDrag={};
            if(scrollCode==TB_THUMBPOSITION)g_lastMorphRelease=slider;
        }
        bool changed=false;
        // Preserve the legacy index-zero gate, independently of editor safety.
        const auto result=(index==0 && model.physicsMode!=2)?MMS_E_NOT_READY:
            ApplyMorphValue(*app,slot,morph,commitValue,changed,slider);
        const float current=model.morphs[index].value;
        // The submitted tick is already range-clamped. Do not derive it from
        // narrowed .53f (which would produce 52). Rejections restore the author
        // value, even if the paired edit contains pending user text.
        const auto position=result==MMS_OK?int(tick):ui::HundredthTick(current);
        ui::SetTrackbarPositionIfChanged(slider,position);
        const auto edit=GetDlgItem(app->MainWindow(),506+int(lane)*5);
        if(edit && !SendMessageW(edit,EM_GETMODIFY,0,0)) {
            // Returning to the starting tick restores the exact authored value.
            char text[64]{};std::snprintf(text,sizeof(text),"%5.4f",double(current));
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
        const auto position=ui::HundredthTick(value);
        const auto slider=GetDlgItem(app.MainWindow(),editId-1);
        const auto tick=SendMessageW(slider,TBM_GETPOS,0,0);
        if(tick!=position)
            ui::SetTrackbarPositionIfChanged(slider,position);
    }
}
}
#endif
