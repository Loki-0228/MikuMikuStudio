#pragma once
#include <mms/selection.h>
#include <mms/ui_timeline.h>
#include <array>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
inline auto SelectionIdentity(const MmsSelectionKeyV1& k) noexcept {
    return std::tie(k.kind,k.ownerSlot,k.index,k.frame);
}
inline bool SelectionLess(const MmsSelectionKeyV1& a,const MmsSelectionKeyV1& b) noexcept {
    return SelectionIdentity(a)<SelectionIdentity(b);
}
// Prepared from copied identities. Publish rechecks the source after
// callback exit. Unless accepted, destruction rolls back a live preview.
struct TimelineSelectionChange {
    virtual ~TimelineSelectionChange() = default;
    virtual MmsResult Publish() = 0;
    virtual void Accept() noexcept = 0;
    virtual void Refresh() noexcept = 0;
};
struct TimelineRangeSnapshot {
    virtual ~TimelineRangeSnapshot() = default;
    virtual bool Current() const noexcept = 0;
    // Private, immutable membership at press time. The result belongs to
    // this snapshot until the next query. No host pointer crosses the ABI.
    virtual MmsResult Match(const MmsTimelineRangeV1&,const std::vector<MmsSelectionKeyV1>*& keys) = 0;
    virtual MmsResult Prepare(const MmsTimelineRangeV1&,uint32_t operation,
                              std::unique_ptr<TimelineSelectionChange>& change) = 0;
};
// Private comparison state shared by subscriptions, independent of the
// latest explicit read. Never retain key pointers or editor allocations.
struct TimelineSelectionBaseline {
    uint64_t epoch=0, generation=0, revision=0;
    uint32_t model=UINT32_MAX;
    std::vector<MmsSelectionKeyV1> keys;
    using Owner = std::tuple<uint32_t,uint64_t,uint64_t,uint64_t>;
    std::vector<Owner> owners;
};
struct ModelSelectionBaseline {
    uint64_t epoch = 0, generation = 0, revision = 0;
    MmsObjectRef object{};
    int activeBone = -1;
    std::array<int32_t,4> panels{};
    std::vector<MmsModelMemberV1> members;
};
struct RowSelectionBaseline {
    MmsRowSelectionV1 view{};
    uint64_t generation = 0;
    std::vector<MmsObjectRef> selected;
};
struct TimelineSelectionProvider {
    virtual ~TimelineSelectionProvider() = default;
    // The router inspects this private cache before returning to the caller.
    // No plugin sees the address, and count-only reads need no key copy.
    virtual MmsResult Read(MmsTimelineSelectionV1& view, const std::vector<MmsSelectionKeyV1>*& keys) = 0;
    virtual MmsResult Observe(MmsTimelineSelectionV1&, TimelineSelectionBaseline&, bool&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult ReadMembers(MmsModelSelectionV1&, const std::vector<MmsModelMemberV1>*&) {
        return MMS_E_UNSUPPORTED;
    }
    // Internal borrow ends before the router returns. Never dispatch a
    // callback between acquiring the typed model and copying these bytes.
    virtual MmsResult ReadMarks(MmsModelMarksV1&, const uint8_t*&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult ReadBoneEdits(MmsBoneEditsV1&, const uint8_t*&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult ObserveMembers(MmsModelSelectionV1&, ModelSelectionBaseline&, bool&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult ReadRows(MmsRowSelectionV1&, const std::vector<MmsObjectRef>*&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult ObserveRows(MmsRowSelectionV1&, RowSelectionBaseline&, bool&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareRows(const MmsRowSelectionV1&, uint32_t, const std::vector<MmsTimelineRowV1>&,
                                  std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareGroups(const MmsModelSelectionV1&, const MmsModelGroupStateV1*, uint32_t,
                                    std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareScroll(const MmsUiTimelineViewV1&, const MmsUiTimelineScrollV1&,
                                    std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareSeek(const MmsUiTimelineViewV1&, int32_t, uint32_t,
                                  std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareEditMode(const MmsUiTimelineViewV1&, int32_t,
                                      std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareSelectModel(const MmsUiTimelineViewV1&, const MmsObjectRef*,
                                         std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult PrepareMembers(const MmsModelSelectionV1&, uint32_t,
        const std::vector<MmsModelMemberV1>&, std::unique_ptr<TimelineSelectionChange>&) {
        return MMS_E_UNSUPPORTED;
    }
    virtual MmsResult CaptureGrid(const MmsTimelineSelectionV1&,const MmsUiTimelineViewV1&,
                                  std::unique_ptr<TimelineRangeSnapshot>&) { return MMS_E_UNSUPPORTED; }
    virtual MmsResult CapturePanel(const MmsTimelineSelectionV1&,std::vector<MmsTimelinePanelTrackV1>,
                                   const MmsTimelineRangeV1&,std::unique_ptr<TimelineRangeSnapshot>&) {
        return MMS_E_UNSUPPORTED;
    }
    // Keys are sorted by SelectionIdentity, without duplicates.
    virtual MmsResult Prepare(const MmsTimelineSelectionV1& source, uint32_t operation,
        const std::vector<MmsSelectionKeyV1>& keys, const MmsUiTimelineCellV1* anchor,
        std::unique_ptr<TimelineSelectionChange>& change) = 0;
};
std::unique_ptr<TimelineSelectionProvider> CreateTimelineSelectionProvider(
    MMDApp&, std::function<MmsResult()> access);
}
}
