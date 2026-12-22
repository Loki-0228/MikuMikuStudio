#pragma once
#include "pose_spans.hpp"
#include "ui_registry.hpp"
#include "mikumikustudio/frame_limits.hpp"

namespace mikumikustudio::plugins {

class TimelineSelectionCommands {
    using Key = MmsSelectionKeyV1;
    using View = MmsTimelineSelectionV1;
    UiClient* validating_ = nullptr;
    UiClient* owner_ = nullptr;
    uint64_t epoch_ = 0;
    std::unique_ptr<TimelineSelectionChange> pending_;
    enum class WriteKind : uint8_t { Selection, Members, Scroll, Seek, Mode } pendingKind_ = WriteKind::Selection;
    bool reading_ = false;
    struct Guard {
        TimelineSelectionCommands& service;
        Guard(TimelineSelectionCommands& s, UiClient& c) : service(s) {
            s.reading_ = true;
            s.validating_ = &c;
        }
        ~Guard() { service.validating_ = nullptr; service.reading_ = false; }
    };
    static bool ValidKey(const Key& k, uint32_t modelSlot) noexcept {
        if (k.frame < frame_limits::minimum || k.frame > frame_limits::maximum) return false;
        if (k.kind <= MMS_TIMELINE_GRAVITY)
            return modelSlot == UINT32_MAX && k.ownerSlot == UINT32_MAX && k.index == UINT32_MAX;
        if (k.kind == MMS_TIMELINE_ACCESSORY)
            return modelSlot == UINT32_MAX && k.ownerSlot < 255 && k.index == UINT32_MAX;
        if (modelSlot >= 255 || k.ownerSlot != modelSlot) return false;
        if (k.kind == MMS_TIMELINE_DISPLAY) return k.index == UINT32_MAX;
        return (k.kind == MMS_TIMELINE_BONE || k.kind == MMS_TIMELINE_MORPH) && k.index != UINT32_MAX;
    }
    bool Current(UiClient& c, uint64_t epoch) const noexcept {
        return validating_ == &c && c.inputActive && !c.stopping && epoch == c.registry->Refresh().ProjectEpoch();
    }
    static bool CanWrite(const UiClient& c, WriteKind kind) noexcept {
        if (!c.selectionCommandAllowed) return false;
        switch (kind) {
        case WriteKind::Selection: return c.selectionEditAllowed;
        case WriteKind::Members: return c.membersEditAllowed;
        case WriteKind::Scroll: return c.timelineScrollAllowed;
        case WriteKind::Seek: return c.timelineSeekAllowed;
        case WriteKind::Mode: return c.timelineModeAllowed;
        }
        return false;
    }
    static bool MemberShape(const MmsModelMemberV1& item, bool write) noexcept {
        if (item.kind == MMS_TIMELINE_DISPLAY) return item.index == UINT32_MAX && item.track == UINT32_MAX;
        if (item.index == UINT32_MAX) return false;
        if (item.kind == MMS_TIMELINE_BONE) return item.track == UINT32_MAX;
        return item.kind == MMS_TIMELINE_MORPH && (write || item.track != UINT32_MAX);
    }
    static MmsResult CheckRange(const MmsUiTimelineViewV1& grid,const MmsTimelineRangeV1& range) {
        if (range.firstRow>range.lastRow || range.firstFrame>range.lastFrame) return MMS_E_ARGUMENT;
        if (range.firstRow>=grid.rowCount || range.lastRow>=grid.rowCount || range.firstFrame<grid.firstFrame ||
            int64_t(range.lastFrame)-grid.firstFrame>=grid.columnCount) return MMS_E_NOT_FOUND;
        return MMS_OK;
    }
public:
    static bool ValidWriteKey(const Key& key, uint32_t modelSlot) noexcept {
        return !key.flags && ValidKey(key, modelSlot);
    }
    std::unique_ptr<TimelineSelectionProvider> provider;
    bool Reading() const noexcept { return reading_; }
    bool Pending() const noexcept { return bool(pending_); }
    void Retire(UiClient& c) noexcept {
        if (validating_ == &c) validating_ = nullptr;
        if (owner_ == &c) owner_ = nullptr;
    }
    MmsResult Capture(UiClient& c,const View* source,const MmsUiTimelineViewV1& grid,
                      std::unique_ptr<TimelineRangeSnapshot>& out) {
        if (!c.selectionReadAllowed && !c.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        if (!Valid(source) || source->h.size!=sizeof(View) || !source->selectionRevision ||
            !Valid(&grid) || !Valid(&grid.target) || !grid.geometryRevision ||
            !grid.rowsRevision || !grid.scrollRevision) return MMS_E_ARGUMENT;
        if (grid.part!=MMS_UI_TIMELINE_GRID) return MMS_E_UNSUPPORTED;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        const auto expected=*source;
        Guard guard(*this,c);
        const auto valid=[&] {
            return Current(c,expected.projectEpoch) && (c.selectionReadAllowed || c.selectionEditAllowed) &&
                   grid.modelSlot==expected.modelSlot && grid.target.projectEpoch==expected.projectEpoch &&
                   c.registry->Catalog().TimelineCurrent(c,grid);
        };
        if (!valid()) return MMS_E_STALE;
        if (auto r=provider->CaptureGrid(expected,grid,out)) return r;
        if (!out) return MMS_E_FAILED;
        return valid() && out->Current() ? MMS_OK : MMS_E_STALE;
    }
    MmsResult CapturePanel(UiClient& c,const View& expected,const MmsTimelinePanelTrackV1* tracks,
                           uint32_t count,const MmsTimelineRangeV1& bounds,
                           std::unique_ptr<TimelineRangeSnapshot>& out) {
        if (!c.selectionReadAllowed && !c.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        if (expected.h.size!=sizeof(View) || !expected.selectionRevision || !PoseSpan(tracks,count) ||
            bounds.firstFrame<frame_limits::minimum || bounds.lastFrame>frame_limits::maximum ||
            bounds.firstFrame>bounds.lastFrame || bounds.firstRow>bounds.lastRow) return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        Guard guard(*this,c);
        if (!Current(c,expected.projectEpoch)) return MMS_E_STALE;
        std::vector<MmsTimelinePanelTrackV1> map;
        if (count) map.assign(tracks,tracks+count);
        for (const auto& track:map) {
            if (!ValidKey({track.kind,track.ownerSlot,track.index,0,0},expected.modelSlot)) return MMS_E_ARGUMENT;
            if (track.row<bounds.firstRow || track.row>bounds.lastRow) return MMS_E_NOT_FOUND;
        }
        if (auto r=provider->CapturePanel(expected,std::move(map),bounds,out)) return r;
        if (!out) return MMS_E_FAILED;
        return Current(c,expected.projectEpoch) && (c.selectionReadAllowed || c.selectionEditAllowed) &&
               out->Current() ? MMS_OK : MMS_E_STALE;
    }
    template<class Live>
    MmsResult Range(UiClient& c,TimelineRangeSnapshot& snapshot,uint64_t epoch,uint32_t model,
                    const MmsTimelineRangeV1& range,Key* keys,uint32_t capacity,uint32_t* count,
                    MmsTimelineRangeV1* bounds,Live live) {
        if (!PoseSpan(count,1) || (capacity && !PoseSpan(keys,capacity)) ||
            PoseOverlap(keys,capacity,count,1) ||
            (bounds && (!PoseSpan(bounds,1) || PoseOverlap(bounds,1,count,1) || PoseOverlap(bounds,1,keys,capacity))))
            return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        Guard guard(*this,c);
        if (!snapshot.Current()) return MMS_E_STALE;
        const std::vector<Key>* result=nullptr;
        if (auto r=snapshot.Match(range,result)) return r;
        if (!Current(c,epoch) || (!c.selectionReadAllowed && !c.selectionEditAllowed) ||
            !snapshot.Current() || !live() || !Current(c,epoch)) return MMS_E_STALE;
        if (!result || result->size()>UINT32_MAX) return MMS_E_FAILED;
        if (keys && capacity<result->size()) {
            *count=uint32_t(result->size());
            return MMS_E_MEMORY;
        }
        if (keys && !result->empty()) {
            for (const auto& k:*result)
                if (!ValidKey(k,model) || k.flags || k.frame<range.firstFrame || k.frame>range.lastFrame)
                    return MMS_E_FAILED;
            std::copy(result->begin(),result->end(),keys);
        }
        if (bounds) *bounds=range;
        *count=uint32_t(result->size());
        return MMS_OK;
    }
    MmsResult ReadRange(UiClient& c,const View* expected,const MmsUiTimelineViewV1* view,
                        const MmsTimelineRangeV1* range,Key* keys,uint32_t capacity,uint32_t* count) {
        if (!c.selectionReadAllowed && !c.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (!Valid(view) || !range || !count || (!keys && capacity)) return MMS_E_ARGUMENT;
        const auto grid=*view;
        const auto requested=*range;
        std::unique_ptr<TimelineRangeSnapshot> snapshot;
        if (auto r=Capture(c,expected,grid,snapshot)) return r;
        if (auto r=CheckRange(grid,requested)) return r;
        return Range(c,*snapshot,grid.target.projectEpoch,grid.modelSlot,requested,keys,capacity,count,nullptr,
                     [&]{return c.registry->Catalog().TimelineCurrent(c,grid);});
    }
    MmsResult ReadPanelRange(UiClient& c,const View* expected,const MmsTimelinePanelTrackV1* tracks,
                             uint32_t trackCount,const MmsTimelineRangeV1* bounds,
                             Key* keys,uint32_t capacity,uint32_t* count) {
        if (!c.selectionReadAllowed && !c.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (!Valid(expected) || !bounds || !count || (!keys && capacity)) return MMS_E_ARGUMENT;
        const auto source=*expected;
        const auto requested=*bounds;
        std::unique_ptr<TimelineRangeSnapshot> snapshot;
        if (auto r=CapturePanel(c,source,tracks,trackCount,requested,snapshot)) return r;
        return Range(c,*snapshot,source.projectEpoch,source.modelSlot,requested,keys,capacity,count,nullptr,
                     []{return true;});
    }
    template<class Live>
    MmsResult PublishRange(UiClient& c,TimelineRangeSnapshot& snapshot,uint64_t epoch,
                           const MmsTimelineRangeV1& range,uint32_t op,Live live) {
        if (reading_) return MMS_E_BUSY;
        Guard guard(*this,c);
        const auto valid=[&] {
            return !GetCapture() && Current(c,epoch) && c.selectionEditAllowed && snapshot.Current() && live();
        };
        if (!valid()) return MMS_E_STALE;
        std::unique_ptr<TimelineSelectionChange> change;
        if (auto r=snapshot.Prepare(range,op,change)) return r;
        if (!change) return MMS_E_FAILED;
        if (!valid()) return MMS_E_STALE;
        if (auto r=change->Publish()) return r;
        // Publication itself retires the previous selection revision. The
        // pending change can still roll back if its input surface was lost.
        if (GetCapture() || !Current(c,epoch) || !c.selectionEditAllowed || !live()) return MMS_E_STALE;
        change->Accept();
        change->Refresh();
        return MMS_OK;
    }
    MmsResult Read(UiClient& c, View* out, Key* keys, uint32_t capacity) {
        if (!c.selectionReadAllowed && !c.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        if (!Valid(out) || (!keys && capacity)) return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        Guard guard(*this,c);
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        View live{Header<View>(),epoch};
        const std::vector<Key>* result=nullptr;
        if (auto r = provider->Read(live,result)) return r;
        if (!Current(c,epoch) || live.projectEpoch != epoch ||
            (!c.selectionReadAllowed && !c.selectionEditAllowed)) return MMS_E_STALE;
        if (!result || !Valid(&live) || live.h.size != sizeof(live) || !live.selectionRevision ||
            (live.modelSlot >= 255 && live.modelSlot != UINT32_MAX) || live.keyCount != result->size()) return MMS_E_FAILED;
        if (keys && capacity < result->size()) {
            out->keyCount = live.keyCount;
            return MMS_E_MEMORY;
        }
        if (keys && !result->empty()) {
            for (const auto& k : *result)
                if (!ValidKey(k,live.modelSlot) || (k.flags && (k.flags != MMS_SELECTION_PARTIAL ||
                    k.kind != MMS_TIMELINE_DISPLAY || k.frame >= 0))) return MMS_E_FAILED;
            std::copy(result->begin(),result->end(),keys);
        }
        *out = live;
        return MMS_OK;
    }
    MmsResult Prepare(UiClient& c, const View* source, uint32_t op, const Key* keys, uint32_t count,
                      const MmsUiTimelineCellV1* anchor, std::unique_ptr<TimelineSelectionChange>& out) {
        if (!Valid(source) || source->h.size != sizeof(View) || !source->selectionRevision ||
            (source->modelSlot >= 255 && source->modelSlot != UINT32_MAX) ||
            op < MMS_SELECTION_REPLACE || op > MMS_SELECTION_CLEAR ||
            (op == MMS_SELECTION_CLEAR ? (keys || count) : (!keys || !count))) return MMS_E_ARGUMENT;
        if (reading_) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        const auto expected = *source;
        if (expected.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
        Guard guard(*this,c);
        std::vector<Key> copy;
        if (count) copy.assign(keys,keys+count);
        for (const auto& k : copy) if (!ValidWriteKey(k,expected.modelSlot)) return MMS_E_ARGUMENT;
        if (!std::is_sorted(copy.begin(),copy.end(),SelectionLess)) std::sort(copy.begin(),copy.end(),SelectionLess);
        for (size_t i = 1; i < copy.size(); ++i)
            if (SelectionIdentity(copy[i-1]) == SelectionIdentity(copy[i])) return MMS_E_ARGUMENT;
        if (auto r = provider->Prepare(expected,op,copy,anchor,out)) return r;
        if (!Current(c,expected.projectEpoch) || !c.selectionEditAllowed) return MMS_E_STALE;
        return out ? MMS_OK : MMS_E_FAILED;
    }
    template<class Sample>
    MmsResult ReadMarks(UiClient& c, Sample* out, uint8_t* marks, uint32_t capacity) {
        if (!c.membersReadAllowed && !c.membersEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        const auto h = reinterpret_cast<uintptr_t>(out), data = reinterpret_cast<uintptr_t>(marks);
        if (!out || h > UINTPTR_MAX - sizeof(*out) || (!marks && capacity) || capacity > UINTPTR_MAX - data ||
            (capacity && data < h + sizeof(*out) && h < data + capacity) ||
            !Valid(out) || out->h.size != sizeof(*out) || (!out->object.id.lo && !out->object.id.hi) ||
            !out->object.generation || (out->modelSlot != UINT32_MAX && out->modelSlot >= 255))
            return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        Guard guard(*this,c);
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        const auto object = out->object;
        const auto slot = out->modelSlot;
        Sample sample{Header<Sample>(),object,epoch,0,slot};
        const uint8_t* source = nullptr;
        if constexpr (std::is_same_v<Sample,MmsBoneEditsV1>) {
            if (auto r = provider->ReadBoneEdits(sample,source)) return r;
        } else if (auto r = provider->ReadMarks(sample,source)) return r;
        if (!Current(c,epoch) || sample.projectEpoch != epoch ||
            (!c.membersReadAllowed && !c.membersEditAllowed)) return MMS_E_STALE;
        if (sample.object.id.lo != object.id.lo || sample.object.id.hi != object.id.hi ||
            sample.object.generation != object.generation || (slot != UINT32_MAX && sample.modelSlot != slot))
            return MMS_E_STALE;
        if (!Valid(&sample) || sample.h.size != sizeof(sample) || sample.modelSlot >= 255) return MMS_E_FAILED;
        if constexpr (std::is_same_v<Sample,MmsBoneEditsV1>) {
            if (sample.available > 1 || bool(sample.available) != bool(source) ||
                (sample.available && !sample.boneCount)) return MMS_E_FAILED;
        } else {
            if (sample.activeBone < -1 || (sample.activeBone >= 0 && uint32_t(sample.activeBone) >= sample.boneCount) ||
                sample.focusedBone < -1 || (sample.focusedBone >= 0 && uint32_t(sample.focusedBone) >= sample.boneCount) ||
                (sample.activeBone >= 0 && sample.focusedBone != sample.activeBone) ||
                sample.displayMark > UINT8_MAX || (sample.boneCount && !source)) return MMS_E_FAILED;
        }
        if (marks && source && capacity < sample.boneCount) {
            out->boneCount = sample.boneCount;
            return MMS_E_MEMORY;
        }
        if (marks && source && sample.boneCount) std::copy_n(source,sample.boneCount,marks);
        *out = sample;
        return MMS_OK;
    }
    MmsResult ReadMembers(UiClient& c, MmsModelSelectionV1* out, MmsModelMemberV1* members, uint32_t capacity) {
        if (!c.membersReadAllowed && !c.membersEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        const auto h = reinterpret_cast<uintptr_t>(out), data = reinterpret_cast<uintptr_t>(members);
        if (!out || h > UINTPTR_MAX - sizeof(*out) || (!members && capacity) ||
            capacity > (UINTPTR_MAX - data) / sizeof(*members) ||
            (capacity && data < h + sizeof(*out) && h < data + size_t(capacity) * sizeof(*members)) ||
            !Valid(out) || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        Guard guard(*this,c);
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        MmsModelSelectionV1 live{Header<MmsModelSelectionV1>(),{},epoch};
        const std::vector<MmsModelMemberV1>* result = nullptr;
        if (auto r = provider->ReadMembers(live,result)) return r;
        if (!Current(c,epoch) || live.projectEpoch != epoch ||
            (!c.membersReadAllowed && !c.membersEditAllowed)) return MMS_E_STALE;
        const bool hasId = live.object.id.lo || live.object.id.hi;
        if (!result || !Valid(&live) || live.h.size != sizeof(live) || !live.selectionRevision ||
            live.memberCount != result->size() || (live.modelSlot == UINT32_MAX ?
            (hasId || live.object.generation || live.rowsRevision || live.memberCount) :
            (live.modelSlot >= 255 || !hasId || !live.object.generation))) return MMS_E_FAILED;
        if (members && capacity < live.memberCount) {
            out->memberCount = live.memberCount;
            return MMS_E_MEMORY;
        }
        if (members && live.memberCount) {
            for (const auto& item : *result) if (!MemberShape(item,false)) return MMS_E_FAILED;
            std::copy(result->begin(),result->end(),members);
        }
        *out = live;
        return MMS_OK;
    }
    static bool RowObject(const MmsObjectRef& id) noexcept {
        return id.generation && (id.id.lo || id.id.hi);
    }
    static bool EmptyRowObject(const MmsObjectRef& id) noexcept {
        return !id.generation && !id.id.lo && !id.id.hi;
    }
    static bool RowShape(const MmsTimelineRowV1& row, bool anchor) noexcept {
        if (row.reserved) return false;
        if (row.kind == MMS_TIMELINE_ACCESSORY) return RowObject(row.object);
        return (row.kind <= MMS_TIMELINE_GRAVITY || (anchor && row.kind == UINT32_MAX)) &&
               EmptyRowObject(row.object);
    }
    static bool RowHeader(const MmsRowSelectionV1& view) noexcept {
        return Valid(&view) && view.h.size == sizeof(view) && view.selectionRevision &&
               (view.modelSlot == UINT32_MAX || view.modelSlot < 255) &&
               !(view.globalRowMask & ~MMS_TIMELINE_GLOBAL_ROW_MASK) && view.accessoryCount <= 255 &&
               view.selectedCount <= view.accessoryCount && RowShape(view.anchor,true) &&
               (EmptyRowObject(view.activeAccessory) || RowObject(view.activeAccessory));
    }
    MmsResult ReadRows(UiClient& c, MmsRowSelectionV1* out, MmsObjectRef* selected, uint32_t capacity) {
        if (!c.membersReadAllowed && !c.membersEditAllowed) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.stopping) return MMS_E_NOT_READY;
        const auto h = reinterpret_cast<uintptr_t>(out), data = reinterpret_cast<uintptr_t>(selected);
        if (!out || h > UINTPTR_MAX - sizeof(*out) || (!selected && capacity) ||
            capacity > (UINTPTR_MAX - data) / sizeof(*selected) ||
            (capacity && data < h + sizeof(*out) && h < data + size_t(capacity) * sizeof(*selected)) ||
            !Valid(out) || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
        if (reading_ || c.registry->Input().Completing()) return MMS_E_BUSY;
        if (!provider) return MMS_E_UNSUPPORTED;
        Guard guard(*this,c);
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        MmsRowSelectionV1 live{Header<MmsRowSelectionV1>(),epoch};
        const std::vector<MmsObjectRef>* result = nullptr;
        if (auto r = provider->ReadRows(live,result)) return r;
        if (!Current(c,epoch) || live.projectEpoch != epoch ||
            (!c.membersReadAllowed && !c.membersEditAllowed)) return MMS_E_STALE;
        if (!result || !RowHeader(live) || live.selectedCount != result->size()) return MMS_E_FAILED;
        if (selected && capacity < live.selectedCount) {
            out->selectedCount = live.selectedCount;
            return MMS_E_MEMORY;
        }
        if (selected && live.selectedCount) {
            for (const auto& object : *result) if (!RowObject(object)) return MMS_E_FAILED;
            std::copy(result->begin(),result->end(),selected);
        }
        *out = live;
        return MMS_OK;
    }
    template<class PrepareChange>
    MmsResult StageChange(UiClient& c, WriteKind kind, const std::function<bool()>& gate, PrepareChange prepare) {
        if (!CanWrite(c,kind)) return MMS_E_UNSUPPORTED;
        if (!c.inputActive || c.registry->CommandOwner() != &c) return MMS_E_NOT_READY;
        if (pending_) return MMS_E_CONFLICT;
        auto& input = c.registry->Input();
        if (input.Busy() || input.Completing() || input.Active() || GetCapture() || !gate || !gate()) return MMS_E_BUSY;
        std::unique_ptr<TimelineSelectionChange> change;
        if (auto r = prepare(change)) return r;
        if (c.registry->CommandOwner() != &c || GetCapture() || !gate()) return MMS_E_BUSY;
        if (!CanWrite(c,kind)) return MMS_E_STALE;
        owner_ = &c;
        pendingKind_ = kind;
        epoch_ = c.registry->Refresh().ProjectEpoch();
        pending_ = std::move(change);
        return MMS_OK;
    }
    MmsResult Stage(UiClient& c, const View* source, uint32_t op, const Key* keys, uint32_t count,
                    const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Selection,gate,[&](auto& change) {
            return Prepare(c,source,op,keys,count,nullptr,change);
        });
    }
    MmsResult StageMembers(UiClient& c, const MmsModelSelectionV1* source, uint32_t op,
                           const MmsModelMemberV1* members, uint32_t count, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Members,gate,[&](auto& change) -> MmsResult {
            if (!Valid(source) || source->h.size != sizeof(*source) || !source->selectionRevision ||
                op < MMS_SELECTION_REPLACE || op > MMS_SELECTION_SET_MORPH_PANEL ||
                ((op == MMS_SELECTION_ACTIVATE_MORPH || op == MMS_SELECTION_SET_MORPH_PANEL) && count != 1) ||
                (op == MMS_SELECTION_CLEAR ? (members || count) : (!members || !count)) ||
                count > (UINTPTR_MAX - reinterpret_cast<uintptr_t>(members)) / sizeof(*members))
                return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto expected = *source;
            if (expected.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            const bool hasId = expected.object.id.lo || expected.object.id.hi;
            if (expected.modelSlot == UINT32_MAX ?
                (hasId || expected.object.generation || expected.rowsRevision || expected.memberCount) :
                (expected.modelSlot >= 255 || !expected.object.generation || !hasId)) return MMS_E_ARGUMENT;
            Guard guard(*this,c);
            std::vector<MmsModelMemberV1> copy;
            if (count) copy.assign(members,members+count);
            if ((op == MMS_SELECTION_ACTIVATE_MORPH || op == MMS_SELECTION_SET_MORPH_PANEL) &&
                (copy.front().kind != MMS_TIMELINE_MORPH ||
                 (op == MMS_SELECTION_SET_MORPH_PANEL && copy.front().track != UINT32_MAX)))
                return MMS_E_ARGUMENT;
            const auto less = [](const auto& a, const auto& b) {
                return std::tie(a.kind,a.index,a.track) < std::tie(b.kind,b.index,b.track);
            };
            if (!std::is_sorted(copy.begin(),copy.end(),less)) std::sort(copy.begin(),copy.end(),less);
            for (size_t i=0; i<copy.size(); ++i) {
                const auto& item = copy[i];
                if (!MemberShape(item,true)) return MMS_E_ARGUMENT;
                if (i && item.kind == copy[i-1].kind && item.index == copy[i-1].index &&
                    (item.track == copy[i-1].track || item.track == UINT32_MAX)) return MMS_E_ARGUMENT;
            }
            if (auto r = provider->PrepareMembers(expected,op,copy,change)) return r;
            if (!Current(c,expected.projectEpoch)) return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageGroups(UiClient& c, const MmsModelSelectionV1* source,
                          const MmsModelGroupStateV1* groups, uint32_t count, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Members,gate,[&](auto& change) -> MmsResult {
            if (!source || reinterpret_cast<uintptr_t>(source) > UINTPTR_MAX - sizeof(*source) ||
                !Valid(source) || source->h.size != sizeof(*source) || !source->selectionRevision ||
                !groups || !count || count > (UINTPTR_MAX - reinterpret_cast<uintptr_t>(groups)) / sizeof(*groups))
                return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto expected = *source;
            if (expected.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            if (expected.modelSlot == UINT32_MAX ?
                (!EmptyRowObject(expected.object) || expected.rowsRevision || expected.memberCount) :
                (expected.modelSlot >= 255 || !RowObject(expected.object))) return MMS_E_ARGUMENT;
            Guard guard(*this,c);
            std::vector<MmsModelGroupStateV1> copy(groups,groups+count);
            for (const auto& item : copy)
                if (item.group < 2 || item.expanded > 1) return MMS_E_ARGUMENT;
            if (count > 1) {
                std::sort(copy.begin(),copy.end(),[](const auto& a,const auto& b) { return a.group < b.group; });
                for (size_t i = 1; i < count; ++i)
                    if (copy[i-1].group == copy[i].group) return MMS_E_ARGUMENT;
            }
            if (auto r = provider->PrepareGroups(expected,copy.data(),uint32_t(copy.size()),change)) return r;
            if (!Current(c,expected.projectEpoch)) return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageRows(UiClient& c, const MmsRowSelectionV1* source, uint32_t op,
                        const MmsTimelineRowV1* rows, uint32_t count, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Members,gate,[&](auto& change) -> MmsResult {
            const bool single = op == MMS_SELECTION_TOGGLE_ROW || op == MMS_SELECTION_EXTEND_ROWS ||
                                op == MMS_SELECTION_ADD_ROW_RANGE;
            if (!source || reinterpret_cast<uintptr_t>(source) > UINTPTR_MAX - sizeof(*source) ||
                !RowHeader(*source) || (single ? count != 1 : (op < MMS_SELECTION_REPLACE || op > MMS_SELECTION_CLEAR)) ||
                (op == MMS_SELECTION_CLEAR ? (rows || count) : (!rows || !count)) || count > 259 ||
                count > (UINTPTR_MAX - reinterpret_cast<uintptr_t>(rows)) / sizeof(*rows)) return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto expected = *source;
            if (expected.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            Guard guard(*this,c);
            std::vector<MmsTimelineRowV1> copy;
            if (count) copy.assign(rows,rows+count);
            for (const auto& row : copy) if (!RowShape(row,false)) return MMS_E_ARGUMENT;
            if (count > 1) {
                const auto key = [](const auto& row) { return std::tie(row.kind,row.object.id.lo,row.object.id.hi); };
                std::sort(copy.begin(),copy.end(),[&](const auto& a,const auto& b) { return key(a) < key(b); });
                for (size_t i = 1; i < count; ++i) if (key(copy[i-1]) == key(copy[i])) return MMS_E_ARGUMENT;
            }
            if (auto r = provider->PrepareRows(expected,op,copy,change)) return r;
            if (!Current(c,expected.projectEpoch)) return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageScroll(UiClient& c, const MmsUiTimelineViewV1* expected,
                          const MmsUiTimelineScrollV1* request, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Scroll,gate,[&](auto& change) -> MmsResult {
            if (!expected || reinterpret_cast<uintptr_t>(expected) > UINTPTR_MAX - sizeof(*expected) ||
                !Valid(expected) || expected->h.size != sizeof(*expected) ||
                !Valid(&expected->target) || !expected->geometryRevision ||
                !expected->scrollRevision || !expected->rowsRevision ||
                !request || reinterpret_cast<uintptr_t>(request) > UINTPTR_MAX - sizeof(*request) ||
                !Valid(request) || request->h.size != sizeof(*request) ||
                !request->mask || (request->mask & ~(MMS_UI_TIMELINE_SCROLL_FRAME | MMS_UI_TIMELINE_SCROLL_ROW)) ||
                request->reserved)
                return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto view = *expected;
            const auto req = *request;
            if (view.part < MMS_UI_TIMELINE_RULER || view.part > MMS_UI_TIMELINE_TRACKS)
                return MMS_E_ARGUMENT;
            if ((view.part == MMS_UI_TIMELINE_RULER && (req.mask & MMS_UI_TIMELINE_SCROLL_ROW)) ||
                (view.part == MMS_UI_TIMELINE_TRACKS && (req.mask & MMS_UI_TIMELINE_SCROLL_FRAME)))
                return MMS_E_UNSUPPORTED;
            if (view.target.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            Guard guard(*this,c);
            if (!c.registry->Catalog().TimelineCurrent(c,view)) return MMS_E_STALE;
            if (auto r = provider->PrepareScroll(view,req,change)) return r;
            if (!Current(c,view.target.projectEpoch) || !c.registry->Catalog().TimelineCurrent(c,view))
                return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageSeek(UiClient& c, const MmsUiTimelineViewV1* expected,
                        int32_t targetFrame, uint32_t flags, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Seek,gate,[&](auto& change) -> MmsResult {
            if (!expected || reinterpret_cast<uintptr_t>(expected) > UINTPTR_MAX - sizeof(*expected) ||
                !Valid(expected) || expected->h.size != sizeof(*expected) ||
                !Valid(&expected->target) || !expected->geometryRevision ||
                !expected->scrollRevision || !expected->rowsRevision ||
                (flags & ~MMS_UI_TIMELINE_SEEK_REVEAL))
                return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto view = *expected;
            if (view.part < MMS_UI_TIMELINE_RULER || view.part > MMS_UI_TIMELINE_TRACKS)
                return MMS_E_ARGUMENT;
            if (view.target.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            Guard guard(*this,c);
            if (!c.registry->Catalog().TimelineCurrent(c,view)) return MMS_E_STALE;
            if (auto r = provider->PrepareSeek(view,targetFrame,flags,change)) return r;
            if (!Current(c,view.target.projectEpoch) || !c.registry->Catalog().TimelineCurrent(c,view))
                return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageEditMode(UiClient& c, const MmsUiTimelineViewV1* expected,
                            int32_t editMode, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Mode,gate,[&](auto& change) -> MmsResult {
            if (!expected || reinterpret_cast<uintptr_t>(expected) > UINTPTR_MAX - sizeof(*expected) ||
                !Valid(expected) || expected->h.size != sizeof(*expected) ||
                !Valid(&expected->target) || !expected->geometryRevision ||
                !expected->scrollRevision || !expected->rowsRevision)
                return MMS_E_ARGUMENT;
            if (editMode < MMS_EDIT_MODE_SELECT || editMode > MMS_EDIT_MODE_SCALE ||
                editMode == MMS_EDIT_MODE_TOOL_DRAG)
                return MMS_E_ARGUMENT;
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto view = *expected;
            if (view.part < MMS_UI_TIMELINE_RULER || view.part > MMS_UI_TIMELINE_TRACKS)
                return MMS_E_ARGUMENT;
            if (view.target.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            Guard guard(*this,c);
            if (!c.registry->Catalog().TimelineCurrent(c,view)) return MMS_E_STALE;
            if (auto r = provider->PrepareEditMode(view,editMode,change)) return r;
            if (!Current(c,view.target.projectEpoch) || !c.registry->Catalog().TimelineCurrent(c,view))
                return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult StageSelectModel(UiClient& c, const MmsUiTimelineViewV1* expected,
                               const MmsObjectRef* model, const std::function<bool()>& gate) {
        return StageChange(c,WriteKind::Mode,gate,[&](auto& change) -> MmsResult {
            if (!expected || reinterpret_cast<uintptr_t>(expected) > UINTPTR_MAX - sizeof(*expected) ||
                !Valid(expected) || expected->h.size != sizeof(*expected) ||
                !Valid(&expected->target) || !expected->geometryRevision ||
                !expected->scrollRevision || !expected->rowsRevision)
                return MMS_E_ARGUMENT;
            MmsObjectRef target{};
            const MmsObjectRef* targetPtr = nullptr;
            if (model) {
                if (reinterpret_cast<uintptr_t>(model) > UINTPTR_MAX - sizeof(*model))
                    return MMS_E_ARGUMENT;
                target = *model;
                const bool hasId = target.id.lo || target.id.hi;
                const bool hasGen = target.generation != 0;
                if (hasId != hasGen) return MMS_E_ARGUMENT;
                if (hasId) targetPtr = &target;
            }
            if (reading_) return MMS_E_BUSY;
            if (!provider) return MMS_E_UNSUPPORTED;
            const auto view = *expected;
            if (view.part < MMS_UI_TIMELINE_RULER || view.part > MMS_UI_TIMELINE_TRACKS)
                return MMS_E_ARGUMENT;
            if (view.target.projectEpoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
            Guard guard(*this,c);
            if (!c.registry->Catalog().TimelineCurrent(c,view)) return MMS_E_STALE;
            if (auto r = provider->PrepareSelectModel(view,targetPtr,change)) return r;
            if (!Current(c,view.target.projectEpoch) || !c.registry->Catalog().TimelineCurrent(c,view))
                return MMS_E_STALE;
            return change ? MMS_OK : MMS_E_FAILED;
        });
    }
    MmsResult Finish(UiClient& c, MmsResult result, bool& completing, const std::function<bool()>& gate) noexcept {
        auto change = std::move(pending_);
        const auto owner = owner_;
        owner_ = nullptr;
        if (result) return result;
        if (owner != &c || !change || completing || reading_ || c.registry->InCallback()) return MMS_E_STALE;
        Guard guard(*this,c);
        completing = true;
        struct Done { bool& flag; ~Done() { flag = false; } } done{completing};
        return Boundary([&]() -> MmsResult {
            if (GetCapture() || c.registry->Input().Active() || !gate || !gate()) return MMS_E_BUSY;
            if (!Current(c,epoch_) || !CanWrite(c,pendingKind_)) return MMS_E_STALE;
            if (auto r = change->Publish()) return r;
            if (!Current(c,epoch_) || !CanWrite(c,pendingKind_)) return MMS_E_STALE;
            change->Accept();
            change->Refresh();
            return MMS_OK;
        });
    }
};
}
