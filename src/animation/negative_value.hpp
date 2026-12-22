#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/animation_curve.hpp"
#include "negative_value_source.hpp"
#include <mms/plugin.h>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins { class HistoryChange; }
namespace negative_frames {
bool ValidCameraValue(const ValueSource&, const animation_curve::Key&, const animation_curve::Key&) noexcept;
// Only NOT_FOUND may continue into the non-negative track reader.
MmsResult ReadValue(MMDApp&, int bone, unsigned axis, bool positiveSelection,
                    ValueSource&, animation_curve::Track&) noexcept;
MmsResult PlanValue(MMDApp&, const ValueSource&, const animation_curve::Track&,
                    std::shared_ptr<plugins::HistoryChange>&) noexcept;
}
}
#endif
