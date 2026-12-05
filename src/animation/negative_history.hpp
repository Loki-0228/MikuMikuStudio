#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <array>
#include <memory>
#include <vector>
#include <mms/edit.h>
#include "../plugins/shared_history.hpp"
namespace mikumikustudio {
class MMDApp;
struct BoneMotionSample;
namespace plugins {class GlobalKeyDeletion;class PreparedGlobalKeyDeletion;class PreparedModelKeyDeletion;class RetainedSceneObject;}
namespace plugins {struct BoneMotionRangeTrack;struct ModelBoneMotionRange;struct RegisteredMorphKey;struct MorphDeletionTarget;}
namespace plugins {struct MorphMotionRangeTrack;}
namespace plugins {struct CameraMotionRangeKey;struct NegativeCameraAuthorEdit;}
namespace plugins {struct EnvironmentMotionRangeKey;struct NegativeEnvironmentAuthorEdit;struct SignedEnvironmentMove;}
namespace plugins {struct AccessoryMotionRangeKey;}
namespace plugins {struct NegativeAccessoryAuthorEdit;}
namespace curve_host {enum class Kind;}
namespace negative_frames {
enum class Global;
namespace authoring {class Curves;}
namespace detail { struct Key; }
class SelectedDeletion;
// UI-thread visitor for light, self-shadow and gravity rows. The borrowed
// record expires after the call; its author may be retained independently.
void VisitRegisteredEnvironmentKeys(const MMDApp&, void*, void (*)(void*, const detail::Key&));
// UI-thread visitor for the current tracked accessory in this slot. The row is borrowed.
void VisitRegisteredAccessoryKeys(const MMDApp&, unsigned slot, void*, void (*)(void*, const detail::Key&));
// Read-only proof owned by the actual bound mouse gesture. Command entry
// points cannot create one by merely requesting a capture/drag exemption.
class MoveGesture {
public:
    virtual ~MoveGesture() = default;
    virtual bool IsCurrent() const noexcept = 0;
    virtual std::uint64_t RetainedBytes() const noexcept = 0;
    virtual const plugins::SignedEnvironmentMove* EnvironmentMove() const noexcept { return nullptr; }
};
struct DeletionSelection {
    bool negative=false;
    bool positive=false;
};
// Does not acquire/check the journal gate; safe while the caller holds it.
// Checks UI/save/drag, signed frame, selected model slot and managed pools.
// Replay may pass only the real history publisher's own UI/scene lock; asking
// for replay alone does not grant that authorization or bypass other checks.
bool DeletionInteractionReady(MMDApp&, bool historyTraversal=false) noexcept;
// Read-only, allocation-free admission and explicit selection snapshot for the
// currently bound history/active timeline, including signed playhead bounds.
// UI/binding refusal returns MMS_E_NOT_READY; history errors are propagated.
// Every failure leaves out unchanged. Success may report both flags false;
// it does not prepare/reserve a deletion or enable current-frame fallback.
// The caller must still prepare and validate its plan.
MmsResult QueryDeletionSelection(MMDApp&,plugins::SharedHistory&,DeletionSelection&) noexcept;
MmsResult PlanEnvironmentGestureMove(MMDApp&, int offset, const MoveGesture&, std::uint64_t byteLimit,
    std::shared_ptr<plugins::GlobalKeyDeletion>&, std::shared_ptr<SelectedDeletion>&) noexcept;
std::uint64_t LegacyHistoryCursor(const MMDApp&) noexcept;
bool CanTraverseLegacyHistory(MMDApp&, bool redo) noexcept;
void DiscardLegacyRedo(const MMDApp&) noexcept;
MmsResult QueryMoveGestureSelection(MMDApp&,plugins::SharedHistory&,DeletionSelection&,
    std::shared_ptr<const MoveGesture>&) noexcept;
struct DeletionTargets {
    const plugins::PreparedGlobalKeyDeletion* globals=nullptr;
    const plugins::PreparedModelKeyDeletion* model=nullptr;
    unsigned modelSlot=0;
    const std::vector<plugins::MorphDeletionTarget>* morphZeros=nullptr;
    bool preserveMorphDrafts=false;
    struct ModelTarget {
        unsigned slot;
        const plugins::PreparedModelKeyDeletion* candidate;
    };
    const std::vector<ModelTarget>* models=nullptr;
};
using SelectedOwnerVisitor = void (*)(void*,const std::shared_ptr<plugins::RetainedSceneObject>&);
class PreparedSelectedChange : public plugins::PreparedHistoryChange {
public:
    // Includes parents discovered from the current pose during preparation.
    // Visiting only exposes existing leases; it does not acquire or allocate.
    virtual void VisitRetainedOwners(void*,SelectedOwnerVisitor) const = 0;
};
class SelectedDeletion : public plugins::HistoryChange {
public:
    // Existing move leases only; no allocation or object discovery while visiting.
    virtual void VisitRetainedOwners(void*,void (*)(void*,const std::shared_ptr<plugins::RetainedSceneObject>&)) const {}
    // Target candidates are borrowed only during preparation. The coordinator
    // must retain and validate BOTH sides before publishing native keys first,
    // then this negative key/pose candidate. This does not admit a UI command.
    // The caller charges positive preparation separately; remainingBytes is
    // reduced only on success by this participant's transient preparation.
    virtual MmsResult PrepareSigned(bool forward,bool initial,const DeletionTargets&,
        std::uint64_t& remainingBytes,std::unique_ptr<PreparedSelectedChange>&) noexcept=0;
    // Existing callers that do not coordinate owner budgets retain the generic
    // history interface. Signed coordinators use the typed candidate above.
    MmsResult PrepareSigned(bool forward,bool initial,const DeletionTargets& targets,
        std::uint64_t& remainingBytes,std::unique_ptr<plugins::PreparedHistoryChange>& out) noexcept {
        out.reset();std::unique_ptr<PreparedSelectedChange> candidate;
        const auto result=PrepareSigned(forward,initial,targets,remainingBytes,candidate);
        if(!result)out=std::move(candidate);return result;
    }
};
// includeUnchanged supports positive-only changes and zero dependencies even
// when no negative storage exists. Planning/preparing never creates live state.
MmsResult PlanSignedSelectedDeletion(MMDApp&,std::shared_ptr<SelectedDeletion>&,
    bool includeUnchanged=false) noexcept;
MmsResult PlanBoneMotionRange(MMDApp&,unsigned modelSlot,int first,int last,
    const std::vector<plugins::BoneMotionRangeTrack>&,bool needZeroTargets,
    std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanBoneMotionBatch(MMDApp&, const std::vector<plugins::ModelBoneMotionRange>&,
    bool needZeroTargets, std::uint64_t byteLimit, std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanCameraMotionRange(MMDApp&,int first,int last,
    const std::vector<plugins::CameraMotionRangeKey>&,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanCameraPoseRegistration(MMDApp&, const std::array<double,11>& values, std::uint32_t fields,
    std::uint64_t byteLimit, std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanEnvironmentMotionRange(MMDApp&,curve_host::Kind,int first,int last,
    const std::vector<plugins::EnvironmentMotionRangeKey>&,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanAccessoryMotionRange(MMDApp&,unsigned slot,int first,int last,
    const std::vector<plugins::AccessoryMotionRangeKey>&,bool needZeroTarget,std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanCameraAuthorEdit(MMDApp&,const std::vector<plugins::NegativeCameraAuthorEdit>&,
    std::uint64_t byteLimit,std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanEnvironmentAuthorEdit(MMDApp&,curve_host::Kind,const std::vector<plugins::NegativeEnvironmentAuthorEdit>&,
    std::uint64_t byteLimit,std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanAccessoryAuthorEdit(MMDApp&,unsigned slot,const std::vector<plugins::NegativeAccessoryAuthorEdit>&,
    std::uint64_t byteLimit,std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanAccessoryTailEdit(MMDApp&,unsigned slot,int first,unsigned mode,
    std::shared_ptr<const authoring::Curves>,std::uint64_t,std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanEnvironmentTailEdit(MMDApp&,curve_host::Kind,int first,unsigned mode,
    std::shared_ptr<const authoring::Curves>,std::uint64_t byteLimit,std::shared_ptr<SelectedDeletion>&) noexcept;
// Detached participant for model membership history. Both directions prepare
// without reading the removed models; the outer transaction owns presence.
// Camera and accessory attachments and surviving model selectors publish together. Destructive
// legacy deletion also detaches bindings retained by its private timeline.
std::shared_ptr<plugins::HistoryChange> CaptureModelParentRemoval(MMDApp&,
    const std::vector<unsigned>& removedModelSlots,bool scrubPrivateHistory=false);
MmsResult PlanMorphRegistration(MMDApp&, unsigned modelSlot, unsigned first, unsigned end,
    int frame, std::shared_ptr<SelectedDeletion>&) noexcept;
void SelectRegisteredMorph(MMDApp&, int morph, int frame) noexcept;
MmsResult PlanMorphImport(MMDApp&, unsigned modelSlot, const std::vector<plugins::RegisteredMorphKey>&,
    std::shared_ptr<SelectedDeletion>&) noexcept;
MmsResult PlanMorphMotionRange(MMDApp&, unsigned modelSlot, int first, int last,
    const std::vector<plugins::MorphMotionRangeTrack>&, std::uint64_t byteLimit,
    std::shared_ptr<SelectedDeletion>&) noexcept;
// A native morph edit can change the zero-frame baseline used by negative
// tracks. Sample the registered negative data with either baseline and keep
// its author generation until the surrounding history publication commits.
class MorphReplaySource {
    const MMDApp& app_;
    std::shared_ptr<const char> lifetime_;
    std::uint64_t generation_ = 0;
public:
    explicit MorphReplaySource(const MMDApp&) noexcept;
    bool IsCurrent() const noexcept;
    bool Sample(const unsigned char* model, unsigned morph, int frame, float zero, float& out) const noexcept;
};
// Samples one registered bone track against a detached zero-frame pose.
// An empty track keeps the supplied pose. Failed samples leave both outputs intact.
class BoneReplaySource {
    const MMDApp& app_;
    std::shared_ptr<const char> lifetime_;
    std::uint64_t generation_ = 0;
public:
    explicit BoneReplaySource(const MMDApp&) noexcept;
    bool IsCurrent() const noexcept;
    bool Sample(const unsigned char* model, unsigned bone, int frame, BoneMotionSample& inOut,
        bool& hasRegisteredKeys) const noexcept;
};
// Detached global evaluation with an explicit zero baseline. Changing a
// positive curve never publishes or seeks negative timeline data.
class GlobalReplaySource {
    const MMDApp& app_;
    int target_;
    const void* identity_;
    std::shared_ptr<const char> lifetime_;
    std::uint64_t generation_ = 0;
    GlobalReplaySource(const MMDApp&,int target,const void* identity) noexcept;
public:
    GlobalReplaySource(const MMDApp&, Global) noexcept;
    GlobalReplaySource(const MMDApp&, unsigned accessorySlot) noexcept;
    bool IsCurrent() const noexcept;
    bool HasRegisteredKeys() const noexcept;
    bool Sample(int frame,const std::array<double,12>& zero,std::array<double,12>& out) const noexcept;
};
// Exact-offset movement while keys remain in negative storage. Keeps unselected
// keys and authored-only points stationary; rejects crossings/collisions. The
// signed coordinator owns positive keys and direction-specific zero baselines.
MmsResult PlanSignedSelectedMove(MMDApp&,int offset,std::shared_ptr<SelectedDeletion>&,
    bool includeUnchanged=false) noexcept;
MmsResult PlanSignedSelectedGestureMove(MMDApp&,int offset,const MoveGesture&,
    std::shared_ptr<SelectedDeletion>&,bool includeUnchanged=false) noexcept;
// Internal detached deletion for selected keys in the active timeline. A null
// success is empty. Signed command coordination uses PlanSignedSelectedDeletion
// to reconcile shared selection and target zero-frame baselines instead.
// This never deletes positive keys or changes current selection/pose itself.
MmsResult PlanSelectedDeletion(MMDApp&,std::shared_ptr<plugins::HistoryChange>&) noexcept;
}
}
#endif
