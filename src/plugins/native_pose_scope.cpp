#include "native_pose_scope.hpp"
#include "native_viewport_history.hpp"
#include "mikumikustudio/negative_frames.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "scene_object_history.hpp"
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "mikumikustudio/background_save.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/native_edit_history.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_scene.hpp"

namespace mikumikustudio::plugins {
namespace {
thread_local NativePoseTestBinding* binding=nullptr;
thread_local std::uint64_t bindingGeneration=1;
void AdvanceBindingGeneration() noexcept {if(bindingGeneration!=UINT64_MAX)++bindingGeneration;}
MmsResult PoseResult(native_history::Result result) noexcept {
    return result==native_history::Result::Ready?MMS_OK:
        result==native_history::Result::Memory?MMS_E_MEMORY:MMS_E_STALE;
}
// The extra allowance covers the shared ownership control block, not an exact
// CRT allocation measurement. Resident model allocations belong to the caller.
constexpr std::uint64_t kSharedBlockAllowance=4*sizeof(void*);
struct PoseChange final:HistoryChange {
    MMDApp& app;
    unsigned slot;
    unsigned char* model;
    std::shared_ptr<RetainedSceneObject> lifetime;
    std::unique_ptr<native_history::OwnedPoseEdit> record;
    PoseChange(MMDApp& a,unsigned s):app(a),slot(s),model(a.ModelSlot(s)),lifetime(RetainSceneObject(a,MMS_OBJECT_MODEL,s)) {}
    bool Present() const noexcept {
        return lifetime->Present()&&app.ModelSlot(slot)==model&&SceneObjectPresent(model,lifetime->Id());
    }
    struct Candidate final:PreparedHistoryChange {
        MMDApp& app;
        unsigned slot;
        unsigned char* model;
        std::shared_ptr<RetainedSceneObject> lifetime;
        native_history::ModelEdit edit;
        explicit Candidate(const PoseChange& source):app(source.app),slot(source.slot),model(source.model),lifetime(source.lifetime) {}
        bool IsCurrent() const noexcept override {
            return lifetime->Present()&&app.ModelSlot(slot)==model&&SceneObjectPresent(model,lifetime->Id())&&edit.IsCurrent(app.CurrentFrame());
        }
        void Publish() noexcept override { edit.Publish(app.CurrentFrame()); }
    };
    MmsResult Prepare(bool forward,std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset();if(!record||!Present())return MMS_E_STALE;
        return Boundary([&]() -> MmsResult {
            auto next=std::make_unique<Candidate>(*this);
            const auto result=record->Prepare(model,app.CurrentFrame(),forward,next->edit);
            if(result!=native_history::Result::Ready)return PoseResult(result);
            out=std::move(next);return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        const auto payload=record?record->RetainedBytes():0;
        constexpr auto own=sizeof(PoseChange)+kSharedBlockAllowance;
        return payload>UINT64_MAX-own?UINT64_MAX:payload+own;
    }
};
}
struct NativePoseScope::Impl {
    SharedHistory& history;
    std::shared_ptr<PoseChange> change;
    std::shared_ptr<HistoryChange> journalChange;
    native_history::PoseEditCapture capture;
    std::unique_ptr<SharedHistory::AppliedTransaction> transaction;
    bool active=false;
    bool discardOrdinaryRedo=false;
    explicit Impl(SharedHistory& value):history(value) {}
    bool Cancel() noexcept {
        if(!active)return true;
        // Check membership before the pointer-based capture can dereference it.
        const bool restored=change->Present()&&capture.Rollback();
        if(!restored)history.Poison();
        active=false;transaction.reset();return restored;
    }
    ~Impl(){Cancel();}
};
NativePoseScope::NativePoseScope()=default;
NativePoseScope::~NativePoseScope()=default;
SharedHistory* BoneCommandHistory(MMDApp* app) noexcept {
    if (auto* bound = BoundNativePoseHistory(app)) return bound;
    return NativeHistory(app);
}
MmsResult NativePoseScope::BeginBoneCommand(MMDApp& app, SharedHistory& history, std::string_view boundLabel,
    SharedHistory::NativeIntent boundIntent) noexcept {
    if (app.sceneRecoveryPending || BoneCommandHistory(&app) != &history) return MMS_E_NOT_READY;
    const auto slot = app.SelectedModelSlot();
    if (BoundNativePoseHistory(&app)) return Begin(app, history, slot, boundLabel, boundIntent);
    ordinarySlot_ = int(slot);
    return Begin(app, history, slot, kBonePoseHistoryLabel, boundIntent, &budget_);
}
void NativePoseScope::PublishBoneCommand(MMDApp& app, SharedHistory& history, HistoryEffects ordinaryEffects) const noexcept {
    if (ordinarySlot_ >= 0) {
        PublishBoundHistoryEffects(app, history, ordinaryEffects);
    } else PublishBoundPoseEdit(app, history);
    ReportBoneCommandBudget(app);
}
void NativePoseScope::ReportBoneCommandBudget(MMDApp& app) const noexcept {
    if (budget_.limitBytes) {
        runtime_log::Trace("BONE_POSE without undo: history bytes required=%llu limit=%llu",
            budget_.requiredBytes, budget_.limitBytes);
        background_save::SetStatus(&app, background_save::Status::BonePoseUndoBudgetExceeded);
    }
}
MmsResult NativePoseScope::Begin(MMDApp& app,SharedHistory& history,unsigned slot,NativeHistoryAction label,
    SharedHistory::NativeIntent intent, SharedHistory::BudgetExceeded* ordinaryBudget) noexcept {
    if (ordinaryBudget) *ordinaryBudget = {};
    if(impl_)return MMS_E_BUSY;
    // Validate thread and the host gate before reading the model. There are no
    // callbacks or window messages between this probe and the final reserve.
    if(auto result=history.Enter())return result;
    history.Leave();
    if(slot>=kModelSlotCount||!app.ModelSlot(slot)||app.PlaybackActive()||app.FrameStepPlayback()||
        app.state.recordPlaybackStartPending||app.SceneMutationInProgress())return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        auto next=std::make_unique<Impl>(history);next->change=std::make_shared<PoseChange>(app,slot);
        next->journalChange = next->change;
        if (ordinaryBudget) {
            if (const auto status = GuardOrdinaryTimelineChange(app, history, int(slot), next->journalChange)) return status;
        }
        const auto captured=next->capture.Begin(next->change->model);
        if(captured!=native_history::Result::Ready)return PoseResult(captured);
        const auto payload=next->capture.MaximumRetainedBytes();
        const auto own = next->journalChange->RetainedBytes();
        if(payload>UINT64_MAX-own)return MMS_E_MEMORY;
        auto result = history.ReserveAppliedNative(label, payload + own, next->transaction, intent, ordinaryBudget);
        bool discarded = intent == SharedHistory::NativeIntent::ExplicitCommit ||
            (intent == SharedHistory::NativeIntent::Adjustment && history.Mode() == SharedHistory::RecordingMode::AllOperations);
        if (result == MMS_E_MEMORY && ordinaryBudget && ordinaryBudget->limitBytes) {
            result = history.ReserveAppliedNative(label, payload + own, next->transaction,
                SharedHistory::NativeIntent::UnrecordedEdit);
            discarded = true;
        }
        if (result) return result;
        next->discardOrdinaryRedo = discarded;
        next->active=true;impl_=std::move(next);return MMS_OK;
    });
}
MmsResult NativePoseScope::Commit(bool& changed) noexcept {
    changed=false;if(!impl_||!impl_->active)return MMS_E_NOT_READY;
    auto& scope=*impl_;
    MmsResult result=MMS_OK;
    if(!scope.change->Present())result=MMS_E_STALE;
    else {
        const auto captured=scope.capture.Finish(1,scope.change->record);
        if(captured==native_history::Result::Empty){scope.active=false;scope.transaction.reset();impl_.reset();return MMS_OK;}
        if(captured!=native_history::Result::Ready)result=PoseResult(captured);
        else result=scope.history.PrepareAppliedNative(*scope.transaction,scope.journalChange);
        if(result==MMS_OK)result=scope.history.CommitAppliedNative(*scope.transaction);
    }
    if(result!=MMS_OK){if(!scope.Cancel())result=MMS_E_FAILED;impl_.reset();return result;}
    scope.active=false;scope.transaction.reset();
    if (ordinarySlot_ >= 0 && scope.discardOrdinaryRedo) DiscardOrdinaryTimelineRedo(scope.change->app, ordinarySlot_);
    impl_.reset();changed=true;return MMS_OK;
}
bool NativePoseScope::Cancel() noexcept {
    if(!impl_)return true;
    const bool result=impl_->Cancel();impl_.reset();return result;
}
NativePoseTestBinding::NativePoseTestBinding(MMDApp& app,SharedHistory& history) noexcept
    :app_(&app),history_(&history),previous_(binding){
    // A gesture cannot continue against a different binding/journal. Cancel
    // while the old app and journal are still guaranteed to be alive.
    if(binding) { CancelViewportCameraGesture(*binding->app_); negative_frames::CancelDrag(binding->app_); }
    negative_frames::CancelDrag(&app);
    CancelViewportCameraGesture(app);binding=this;AdvanceBindingGeneration();
}
NativePoseTestBinding::~NativePoseTestBinding(){negative_frames::CancelDrag(app_);CancelViewportCameraGesture(*app_);binding=previous_;AdvanceBindingGeneration();}
SharedHistory* BoundNativePoseHistory(MMDApp* app) noexcept { return binding&&binding->app_==app?binding->history_:nullptr; }
std::uint64_t BoundNativePoseGeneration(MMDApp* app) noexcept {return BoundNativePoseHistory(app)?bindingGeneration:0;}
}
#endif
