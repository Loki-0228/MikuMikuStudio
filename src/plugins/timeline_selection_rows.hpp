#pragma once

#include "common.hpp"
#include "../window/timeline_rows.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include <mms/selection.h>
#include <mms/ui_timeline.h>
#include <array>
#include <unordered_map>

namespace mikumikustudio::plugins::timeline_selection {

// A track may occur in several expanded and collapsed groups at once.
// Resolve the published rows once for both signs of the timeline. Retain
// only indices so that no model or panel pointer outlives the scan.
class SelectionRows {
    struct Tracks {
        struct Link { uint32_t row; size_t next; };
        std::vector<size_t> heads;
        std::vector<Link> links;

        void Reset(uint32_t count) {
            heads.assign(count,SIZE_MAX);
            links.clear();
        }
        MmsResult Add(uint32_t index,uint32_t row) {
            if (index>=heads.size()) return MMS_E_STALE;
            size_t previous=SIZE_MAX, current=heads[index];
            while (current!=SIZE_MAX && links[current].row<row) {
                previous=current;
                current=links[current].next;
            }
            if (current!=SIZE_MAX && links[current].row==row) return MMS_OK;
            const auto pos=links.size();
            links.push_back({row,current});
            if (previous==SIZE_MAX) heads[index]=pos;
            else links[previous].next=pos;
            return MMS_OK;
        }
        template<class Emit>
        void Visit(uint32_t index,Emit& emit) const {
            if (index>=heads.size()) return;
            for (auto pos=heads[index];pos!=SIZE_MAX;pos=links[pos].next) emit(links[pos].row);
        }
    } bones_,morphs_;
    std::array<uint32_t,kModelSlotCount> accessories_{};
    uint32_t modelSlot_=UINT32_MAX,display_=UINT32_MAX,count_=0;

    MmsResult Global(MMDApp& app,const timeline_rows::View& view,uint32_t count) {
        if (!timeline_rows::detail::published.order.Current(app)) return MMS_E_STALE;
        accessories_.fill(UINT32_MAX);
        for (uint32_t row=0;row<count;++row) {
            const auto& track=view.rows[row];
            if (row<timeline_rows::FixedRows) {
                if (!(track==timeline_rows::GlobalRow(row))) return MMS_E_STALE;
                continue;
            }
            if (track.kind==timeline_rows::Empty) continue;
            const auto slot=track.ownerSlot;
            if (track.kind!=timeline_rows::Accessory || slot>=accessories_.size() ||
                !timeline_rows::CurrentAccessory(app,view,row-timeline_rows::FixedRows,slot) ||
                accessories_[slot]!=UINT32_MAX) return MMS_E_STALE;
            accessories_[slot]=row;
        }
        return MMS_OK;
    }
    MmsResult Model(const mdl::ModelRecord& model,const timeline_rows::View& view,uint32_t first,uint32_t end) {
        bones_.Reset(model.boneCount);
        morphs_.Reset(model.morphCount);
        display_=UINT32_MAX;
        std::unordered_map<uint32_t,uint32_t> collapsed;
        const auto groups=mdl::DisplayGroupCount(model);
        const auto* labels=static_cast<const mdl::DisplayGroup*>(model.groupNames);
        for (uint32_t row=first;row<end;++row) {
            const auto& track=view.rows[row];
            if (track.kind==timeline_rows::Empty) continue;
            if (track.ownerSlot!=modelSlot_) return MMS_E_STALE;
            switch (track.kind) {
            case timeline_rows::Bone:
                if (auto r=bones_.Add(track.index,row)) return r;
                break;
            case timeline_rows::Morph:
                if (auto r=morphs_.Add(track.index,row)) return r;
                break;
            case timeline_rows::Display:
                if (display_!=UINT32_MAX) return MMS_E_STALE;
                display_=row;
                break;
            case timeline_rows::Group:
                if (!labels || track.index>=groups ||
                    bool(track.flags & timeline_rows::Collapsed)!=(labels[track.index].flags==0))
                    return MMS_E_STALE;
                if (track.flags & timeline_rows::Collapsed) collapsed.emplace(track.index,row);
                break;
            default: return MMS_E_STALE;
            }
        }
        if (collapsed.empty()) return MMS_OK;
        // Face group numbers are one below their display-frame index.
        // Bone group numbers already use the display-frame index.
        const auto expand=[&](const mdl::FrameGroup* members,uint32_t size,uint32_t bias,Tracks& tracks)->MmsResult {
            if (size && !members) return MMS_E_STALE;
            for (uint32_t i=0;i<size;++i) {
                const auto group=mdl::FrameGroupIndex(members[i]);
                if (group>=groups || group+bias>=groups) return MMS_E_STALE;
                const auto found=collapsed.find(group+bias);
                if (found!=collapsed.end())
                    if (auto r=tracks.Add(mdl::FrameTargetIndex(members[i]),found->second)) return r;
            }
            return MMS_OK;
        };
        if (auto r=expand(model.displayFrames,mdl::FacialFrameCount(model),1,morphs_)) return r;
        return expand(static_cast<const mdl::FrameGroup*>(model.rbGroups),model.rigidBodyCount,0,bones_);
    }
public:
    MmsResult Build(MMDApp& app,const MmsUiTimelineViewV1& grid) {
        count_=0;
        if (grid.part!=MMS_UI_TIMELINE_GRID || !grid.rowCount || grid.rowCount>timeline_rows::RowCount)
            return MMS_E_ARGUMENT;
        const auto* view=timeline_rows::Current(&app);
        if (!view || !view->revision || grid.rowsRevision!=view->revision ||
            grid.modelSlot!=view->modelSlot || grid.listScroll!=view->listScroll) return MMS_E_STALE;
        modelSlot_=view->modelSlot;
        const auto result=Boundary([&]() -> MmsResult {
            if (modelSlot_==UINT32_MAX) return Global(app,*view,grid.rowCount);
            if (modelSlot_>=kModelSlotCount || !timeline_rows::ModelLayoutCurrent(app)) return MMS_E_STALE;
            return Model(*mdl::Mdl(app.SelectedModel()),*view,0,grid.rowCount);
        });
        if (!result) count_=grid.rowCount;
        return result;
    }

    MmsResult BuildCollapsed(MMDApp& app,const MmsUiTimelineCellV1& cell,uint64_t& revision) {
        count_=0;
        if (cell.kind!=MMS_UI_TIMELINE_GROUP || cell.flags!=MMS_UI_TIMELINE_COLLAPSED) return MMS_E_UNSUPPORTED;
        const auto* view=timeline_rows::Current(&app);
        if (!view || !view->revision || (revision && revision!=view->revision) ||
            cell.ownerSlot>=kModelSlotCount || view->modelSlot!=cell.ownerSlot || !timeline_rows::ModelLayoutCurrent(app) ||
            cell.row>=view->rows.size() ||
            !(view->rows[cell.row]==timeline_rows::Row{cell.kind,cell.ownerSlot,cell.index,cell.flags}))
            return MMS_E_STALE;
        modelSlot_=cell.ownerSlot;
        if (auto r=Model(*mdl::Mdl(app.SelectedModel()),*view,cell.row,cell.row+1)) return r;
        count_=1;
        revision=view->revision;
        return MMS_OK;
    }

    template<class Emit>
    void ForEach(const MmsSelectionKeyV1& key,Emit emit) const {
        if (!count_) return;
        if (modelSlot_==UINT32_MAX) {
            if (key.kind<timeline_rows::FixedRows && key.kind<count_ && key.ownerSlot==UINT32_MAX) emit(key.kind);
            if (key.kind==MMS_TIMELINE_ACCESSORY && key.ownerSlot<accessories_.size()) {
                const auto row=accessories_[key.ownerSlot];
                if (row!=UINT32_MAX) emit(row);
            }
        } else if (key.ownerSlot==modelSlot_) {
            if (key.kind==MMS_TIMELINE_DISPLAY && display_!=UINT32_MAX) emit(display_);
            if (key.kind==MMS_TIMELINE_BONE) bones_.Visit(key.index,emit);
            if (key.kind==MMS_TIMELINE_MORPH) morphs_.Visit(key.index,emit);
        }
    }
};
}
