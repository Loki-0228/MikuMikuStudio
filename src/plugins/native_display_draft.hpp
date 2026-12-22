#pragma once
#include "ui_display_draft.hpp"
#include "mikumikustudio/display_preview.hpp"

namespace mikumikustudio::plugins {
MmsResult CreateDisplayDraft(MMDApp&, const MmsDisplayKeyModelEditV1&, std::function<MmsResult()>,
                             std::unique_ptr<UiDisplayDraft>&);
}
