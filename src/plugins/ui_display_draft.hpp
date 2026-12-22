#pragma once
#include <mms/ui_display_edit.h>
#include <functional>
#include <memory>

namespace mikumikustudio::plugins {
// Stage may only prepare an isolated sample in a read-only pointer callback.
// Accept runs after HANDLED. An UP accepted for commit never paints an interim frame.
struct UiDisplayDraft {
    virtual ~UiDisplayDraft() = default;
    virtual bool Current() const noexcept = 0;
    // Stage and Read validate Current() at their own boundary, including
    // calls made outside input dispatch. Refusal preserves the last sample.
    virtual MmsResult Stage(const MmsDisplayKeyModelEditV1&) = 0;
    virtual MmsResult Read(MmsDisplayKeyPreviewV1&, uint8_t*, uint32_t, MmsDisplayParentStateV1*, uint32_t) const = 0;
    virtual MmsResult Accept(bool final) = 0;
    // Detach the viewport before reentrant capture release. The final staged
    // candidate is still needed until the router decides whether to commit.
    virtual void WithdrawPreview() noexcept = 0;
    virtual MmsResult Commit() = 0;
};
using UiDisplayDraftFactory = std::function<MmsResult(const MmsDisplayKeyModelEditV1&, std::unique_ptr<UiDisplayDraft>&)>;
}
