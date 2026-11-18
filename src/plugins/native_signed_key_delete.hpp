#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
// One native journal participant for the active timeline's signed selection.
// Source and direction targets remain detached until the journal commits it.
// The caller must use the app's bound history. A null result is a true no-op.
// Same transaction/budget/lifecycle contract for exact-offset movement. Both
// storage halves move together and final negative poses consume target zero
// baselines. Cross-zero storage conversion is not admitted by this planner.
MmsResult PlanSignedKeyMove(MMDApp&,SharedHistory&,int offset,
    std::shared_ptr<HistoryChange>&) noexcept;
// Only the active bound mouse session can admit its own capture. All normal
// commands retain their existing exclusion while a drag is active.
MmsResult PlanSignedGestureKeyMove(MMDApp&,SharedHistory&,int offset,
    std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanSignedKeyDeletion(MMDApp&,SharedHistory&,bool automaticInterpolation,
    bool selectedAtCurrentFrame,std::shared_ptr<HistoryChange>&) noexcept;
}
#endif
