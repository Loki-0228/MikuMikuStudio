#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "shared_history.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
MmsResult PlanCameraFrameLine(MMDApp&, int frame, bool insert, std::shared_ptr<HistoryChange>&) noexcept;
MmsResult PlanLightFrameLine(MMDApp&, int frame, bool insert, std::shared_ptr<HistoryChange>&) noexcept;
// A live journal owns the command even when it fails or has no rows to edit.
bool TryTimelineFrameLineCommand(MMDApp*, unsigned command, int& affected) noexcept;
}
#endif
