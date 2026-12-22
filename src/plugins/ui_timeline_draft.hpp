#pragma once
#include <mms/ui_timeline_edit.h>
#include <functional>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
MmsResult ReadCommittedTimelineKey(MMDApp&, const MmsUiTimelineCellV1&, uint32_t& flags);
struct UiTimelineDraft {
    virtual ~UiTimelineDraft() = default;
    virtual bool Current() const noexcept = 0;
    virtual bool SourceCurrent() const noexcept { return Current(); }
    virtual MmsResult Update(int32_t targetFrame, int32_t& effectiveFrame) = 0;
    virtual void Paint() const noexcept = 0;
    virtual MmsResult Commit() = 0;
};
using TimelineKeyReader = std::function<MmsResult(const MmsUiTimelineCellV1&, uint32_t&)>;
using UiTimelineDraftFactory = std::function<MmsResult(const MmsUiTimelineCellV1&,
    std::unique_ptr<UiTimelineDraft>&)>;
}
namespace negative_frames {
MmsResult QueryNegativeTimelineKey(MMDApp&, const MmsUiTimelineCellV1&, bool& selected) noexcept;
MmsResult CreateTimelineDraft(MMDApp&, const MmsUiTimelineCellV1&,
    std::unique_ptr<plugins::UiTimelineDraft>&);
}
}
