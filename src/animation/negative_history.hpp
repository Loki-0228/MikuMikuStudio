#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <memory>
#include <mms/edit.h>
#include "../plugins/shared_history.hpp"
namespace mikumikustudio {
class MMDApp;
namespace plugins {class PreparedGlobalKeyDeletion;class PreparedModelKeyDeletion;class RetainedSceneObject;}
namespace negative_frames {
// Read-only proof owned by the actual bound mouse gesture. Command entry
// points cannot create one by merely requesting a capture/drag exemption.
class MoveGesture {
public:
    virtual ~MoveGesture() = default;
    virtual bool IsCurrent() const noexcept = 0;
    virtual std::uint64_t RetainedBytes() const noexcept = 0;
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
MmsResult QueryMoveGestureSelection(MMDApp&,plugins::SharedHistory&,DeletionSelection&,
    std::shared_ptr<const MoveGesture>&) noexcept;
struct DeletionTargets {
    const plugins::PreparedGlobalKeyDeletion* globals=nullptr;
    const plugins::PreparedModelKeyDeletion* model=nullptr;
    unsigned modelSlot=0;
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
