#include <mms/timeline.h>
#include "ui_timeline_draft.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/morph_display_rows.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "../window/timeline_press.hpp"
#include "../window/timeline_rows.hpp"
#include "../window/model_timeline_layout.hpp"
#include "../animation/negative_selection.hpp"

namespace mikumikustudio::plugins {
namespace {
template<class Key, class Visit>
MmsResult WalkTimelineKeys(const Key* pool, size_t capacity, uint32_t heads,
                           uint8_t Key::*selection, Visit visit) {
    if (!pool || !heads) return MMS_OK;
    if (heads > capacity) return MMS_E_FAILED;
    for (uint32_t head = 0; head < heads; ++head) {
        uint32_t slot = head;
        for (;;) {
            const auto& key = pool[slot];
            if (key.frame > uint32_t(frame_limits::maximum) || (slot == head && key.frame)) return MMS_E_FAILED;
            visit(head, slot, key.frame, key.*selection != 0);
            // Strict frame order rules out cycles. The backlink admits one predecessor.
            const auto next = key.next;
            if (!next) break;
            if (next < heads || next >= capacity || pool[next].previous != slot ||
                pool[next].frame <= key.frame) return MMS_E_FAILED;
            slot = next;
        }
    }
    return MMS_OK;
}

// Produce semantic rows, independent of the panel bitmap and its hit caches.
// The native pools retain their committed positions throughout a private drag.
struct TimelineRows {
    const MmsTimelineViewV1& view;
    std::vector<MmsTimelineKeyV1>& keys;

    bool Dragging() const {
        return (view.flags & (MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW)) != 0;
    }

    template<class Key, class Rows>
    MmsResult Track(uint32_t kind, uint32_t owner, const Key* pool, size_t capacity,
                    uint32_t heads, uint8_t Key::*selection, const Rows& rows) const {
        return WalkTimelineKeys(pool, capacity, heads, selection,
            [&](uint32_t head, uint32_t slot, uint32_t frame, bool selected) {
                const auto column = int64_t(frame) - view.firstFrame +
                    (selected && frame ? view.previewDelta : 0);
                const uint32_t flags = selected ? MMS_TIMELINE_SELECTED : 0;
                bool emitted = false;
                if (column >= 0 && column < view.columnCount) {
                    rows(head, [&](int link) {
                        if (link <= -200 || link >= 200) return;
                        keys.push_back({kind, owner, slot, frame, uint32_t(link < 0 ? -link : link),
                            flags | (link < 0 ? MMS_TIMELINE_COLLAPSED : 0) |
                            (emitted ? MMS_TIMELINE_REPEAT : 0)});
                        emitted = true;
                    });
                }
                if (!emitted && selected && Dragging())
                    keys.push_back({kind, owner, slot, frame, UINT32_MAX, flags});
            });
    }

    MmsResult Global(MMDApp& app) const {
        const auto single = [&](uint32_t kind, const auto* pool, uint32_t owner, int row) {
            return Track(kind, owner, pool, mdl::KeyPoolCapacity(pool), 1, &std::remove_pointer_t<decltype(pool)>::selected,
                [row](uint32_t, auto emit) { if (row >= 0) emit(row); });
        };
        if (auto r = single(MMS_TIMELINE_CAMERA, app.CameraKeys(), UINT32_MAX, 0)) return r;
        if (auto r = single(MMS_TIMELINE_LIGHT, app.LightKeys(), UINT32_MAX, 0)) return r;
        if (auto r = single(MMS_TIMELINE_SHADOW, app.ShadowKeys(), UINT32_MAX, 0)) return r;
        if (auto r = single(MMS_TIMELINE_GRAVITY, app.GravityKeys(), UINT32_MAX, 0)) return r;

        // PostLanguageSweep publishes display order after vertical scrolling.
        // A dragged selection may also contain accessories outside that list.
        std::array<int, 255> displayRows;
        displayRows.fill(-1);
        const auto* published = timeline_rows::Current(&app);
        if (!published) {
            // A global-only scene does not need the accessory list.
            for (const auto* object : app.state.objectSlots)
                if (object) return MMS_E_NOT_READY;
            return MMS_OK;
        }
        if (!timeline_rows::detail::published.order.Current(app)) return MMS_E_STALE;
        for (int row = 0; row < 200; ++row) {
            const auto slot = app.state.jointLineMap[row];
            if (slot < 0) break;
            if (slot >= int(displayRows.size())) return MMS_E_STALE;
            if (displayRows[slot] >= 0 || !timeline_rows::CurrentAccessory(app, *published, row, slot)) return MMS_E_STALE;
            displayRows[slot] = row;
        }
        for (uint32_t slot = 0; slot < displayRows.size(); ++slot) {
            if (displayRows[slot] < 0 && (!Dragging() || !app.AccessorySlot(slot))) continue;
            if (auto r = single(MMS_TIMELINE_ACCESSORY, app.AccessoryKeys(slot), slot, displayRows[slot])) return r;
        }
        return MMS_OK;
    }

    MmsResult Model(MMDApp& app, const mdl::ModelRecord& model) const {
        const timeline_rows::BoneRows links(&app, &model);
        const auto boneRows = [&](uint32_t head, auto emit) {
            links.ForEach(head, emit);
        };
        if (auto r = Track(MMS_TIMELINE_BONE, view.modelSlot, model.boneKeys, mdl::BoneKeyCapacity(model),
                           model.boneCount, &mdl::BoneKey::allocated, boneRows)) return r;
        const morph_display::Rows morphRows(&model);
        if (auto r = Track(MMS_TIMELINE_MORPH, view.modelSlot, model.morphKeys, mdl::MorphKeyCapacity(model),
                           model.morphCount, &mdl::MorphKey::allocated,
                           [&](uint32_t head, auto emit) { morphRows.ForEach(head, emit); })) return r;
        return Track(MMS_TIMELINE_DISPLAY, view.modelSlot, model.displayKeys, mdl::KeyPoolCapacity(model.displayKeys),
                     1, &mdl::DisplayKey::allocated, [&](uint32_t, auto emit) {
                         if (model.boneListSelLine > 0) emit(model.boneListSelLine);
                     });
    }
};
} // namespace

// Read only the requested track, not the full viewport. The catalog already
// resolved the row, including scrolling and repeated morph display rows.
MmsResult ReadCommittedTimelineKey(MMDApp& app, const MmsUiTimelineCellV1& cell, uint32_t& flags) {
    if (cell.frame < 0) {
        bool selected = false;
        if (auto r = negative_frames::QueryNegativeTimelineKey(app, cell, selected)) return r;
        flags = selected ? MMS_TIMELINE_SELECTED : 0;
        return MMS_OK;
    }
    const auto track = [&](const auto* pool, size_t capacity, uint32_t heads, uint32_t head,
                           auto selection) -> MmsResult {
        if (!pool || !heads || head >= heads || heads > capacity) return MMS_E_NOT_READY;
        if (pool[head].frame != 0) return MMS_E_FAILED;
        const auto frame = uint32_t(cell.frame);
        auto slot = head;
        while (pool[slot].frame < frame) {
            const auto next = pool[slot].next;
            if (!next) return MMS_E_NOT_FOUND;
            if (next < heads || next >= capacity || pool[next].previous != slot ||
                pool[next].frame <= pool[slot].frame || pool[next].frame > uint32_t(frame_limits::maximum))
                return MMS_E_FAILED;
            slot = next;
        }
        if (pool[slot].frame != frame) return MMS_E_NOT_FOUND;
        flags = pool[slot].*selection ? MMS_TIMELINE_SELECTED : 0;
        return MMS_OK;
    };
    if (app.CameraMode()) {
        const auto global = [&](const auto* keys) {
            using Key = std::remove_cv_t<std::remove_pointer_t<decltype(keys)>>;
            return track(keys, mdl::KeyPoolCapacity(keys), 1, 0, &Key::selected);
        };
        switch (cell.kind) {
        case MMS_TIMELINE_CAMERA: return global(app.CameraKeys());
        case MMS_TIMELINE_LIGHT: return global(app.LightKeys());
        case MMS_TIMELINE_SHADOW: return global(app.ShadowKeys());
        case MMS_TIMELINE_GRAVITY: return global(app.GravityKeys());
        case MMS_TIMELINE_ACCESSORY:
            if (cell.ownerSlot >= std::size(app.state.accKeyTracks) || !app.AccessorySlot(cell.ownerSlot))
                return MMS_E_STALE;
            return global(app.AccessoryKeys(cell.ownerSlot));
        default: return MMS_E_UNSUPPORTED;
        }
    }
    if (cell.ownerSlot != app.SelectedModelSlot() || cell.ownerSlot >= kModelSlotCount) return MMS_E_STALE;
    const auto* model = mdl::Mdl(app.SelectedModel());
    if (!model) return MMS_E_STALE;
    switch (cell.kind) {
    case MMS_TIMELINE_BONE:
        return track(model->boneKeys, mdl::BoneKeyCapacity(*model), model->boneCount, cell.index,
                     &mdl::BoneKey::allocated);
    case MMS_TIMELINE_MORPH:
        return track(model->morphKeys, mdl::MorphKeyCapacity(*model), model->morphCount, cell.index,
                     &mdl::MorphKey::allocated);
    case MMS_TIMELINE_DISPLAY:
        return track(model->displayKeys, mdl::KeyPoolCapacity(model->displayKeys), 1, 0,
                     &mdl::DisplayKey::allocated);
    default: return MMS_E_UNSUPPORTED;
    }
}

MmsResult CaptureTimelineView(MMDApp* app, MmsTimelineViewV1& out, std::vector<MmsTimelineKeyV1>* keys) {
    if (!app) return MMS_E_NOT_READY;
    if (app->SceneMutationInProgress() || app->sceneRecoveryPending || bake::UiLocked()) return MMS_E_BUSY;
    RECT client{};
    if (app->MainWindow()) GetClientRect(app->MainWindow(), &client);
    const bool global = app->CameraMode() != 0;
    out.modelSlot = global ? UINT32_MAX : app->SelectedModelSlot();
    const auto* model = out.modelSlot < kModelSlotCount ? mdl::Mdl(app->ModelSlot(out.modelSlot)) : nullptr;
    out.firstFrame = app->TimelineStartFrame();
    out.columnCount = MainPanelLayout(app, client.bottom).FrameColumns(app->SidebarWidth());
    out.listScroll = global ? app->DisplayObjectListScrollPosition() : model ? model->boneListPos : 0;
    // Retain each name-column mark even when the active grid is a model.
    static_assert(unsigned(GlobalTimelineTrack::Camera) == MMS_TIMELINE_CAMERA &&
                  unsigned(GlobalTimelineTrack::Light) == MMS_TIMELINE_LIGHT &&
                  unsigned(GlobalTimelineTrack::SelfShadow) == MMS_TIMELINE_SHADOW &&
                  unsigned(GlobalTimelineTrack::Gravity) == MMS_TIMELINE_GRAVITY);
    out.globalRowMask = 0;
    for (uint32_t kind = MMS_TIMELINE_CAMERA; kind <= MMS_TIMELINE_GRAVITY; ++kind)
        out.globalRowMask |= uint32_t(app->GlobalTrackSelected(static_cast<GlobalTimelineTrack>(kind)) != 0) << kind;
    out.flags = app->SelectionBoxDragging() ? MMS_TIMELINE_MARQUEE : 0;
    out.marqueeAnchorX = app->SelectionBoxAnchorX();
    out.marqueeAnchorY = app->SelectionBoxAnchorY();
    out.currentFrame = app->CurrentFrame();
    out.editMode = static_cast<int32_t>(app->EditMode());
    if (out.flags) {
        if (app->TimelineSelectionChanged() == timeline_press::existingSelection) out.flags |= MMS_TIMELINE_DRAG_EXISTING;
        if (app->TimelineSelectionChanged() == timeline_press::newSelection) out.flags |= MMS_TIMELINE_DRAG_NEW;
    } else if (negative_frames::BoundDragActive(app)) out.flags |= MMS_TIMELINE_DRAG_EXISTING;
    out.previewDelta = negative_frames::NativeDragOffset(app);
    if (!keys) return MMS_OK;
    keys->clear();
    const TimelineRows rows{out, *keys};
    if (global) return rows.Global(*app);
    return model ? rows.Model(*app, *model) : MMS_OK;
}

MmsResult CaptureModelTracks(MMDApp* app, MmsModelTracksV1& out, std::vector<MmsModelTrackV1>* tracks,
                             std::vector<MmsModelTimelineKeyV1>* keys) {
    if (auto r = CaptureTimelineView(app, out.view, nullptr)) return r;
    const auto slot = out.view.modelSlot;
    if (slot >= kModelSlotCount || !app->ModelSlot(slot)) return MMS_E_NOT_FOUND;
    const auto* model = mdl::Mdl(app->ModelSlot(slot));
    const auto* published = timeline_rows::Current(app);
    const auto layout = published ? timeline_rows::detail::published.layout :
        timeline_rows::detail::ModelTrackLayout::Capture(*model);
    if (!layout || (published && !layout->Matches(*model))) return MMS_E_STALE;
    out.rowsRevision = published ? published->revision : 0;
    out.count = uint32_t(layout->tracks.size());
    out.boneCount = layout->bones;
    out.morphCount = layout->morphs;
    out.groupCount = layout->groups;
    if (tracks) *tracks = layout->tracks;
    if (!keys) return MMS_OK;

    // Enumerate by business track once, even for empty layouts and
    // members that occur in multiple visible and hidden groups.
    const auto& view = out.view;
    const auto emit = [&](uint32_t kind, uint32_t index, uint32_t source, int32_t frame, uint32_t flags) {
        const bool dragged = flags && (view.flags & (MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW));
        const auto column = int64_t(frame) - view.firstFrame;
        if (dragged || (column >= 0 && column < view.columnCount))
            keys->push_back({kind, index, source, frame, flags});
    };
    const auto walk = [&](uint32_t kind, auto* pool, size_t capacity, uint32_t heads, auto mark) {
        if (!pool && heads && kind != MMS_TIMELINE_DISPLAY) return MmsResult(MMS_E_NOT_READY);
        return WalkTimelineKeys(pool, capacity, heads, mark,
            [&](uint32_t head, uint32_t pos, uint32_t frame, bool selected) {
                emit(kind, kind == MMS_TIMELINE_DISPLAY ? UINT32_MAX : head, pos, int32_t(frame),
                     selected ? MMS_TIMELINE_SELECTED : 0u);
            });
    };
    if (auto r = walk(MMS_TIMELINE_BONE, model->boneKeys, mdl::BoneKeyCapacity(*model),
                      model->boneCount, &mdl::BoneKey::allocated)) return r;
    if (auto r = walk(MMS_TIMELINE_MORPH, model->morphKeys, mdl::MorphKeyCapacity(*model),
                      model->morphCount, &mdl::MorphKey::allocated)) return r;
    if (auto r = walk(MMS_TIMELINE_DISPLAY, model->displayKeys, mdl::KeyPoolCapacity(model->displayKeys),
                      1, &mdl::DisplayKey::allocated)) return r;
    if (view.firstFrame >= 0 && !(view.flags & (MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW)))
        return MMS_OK;
    struct Negative {
        const decltype(emit)& add;
        std::map<int32_t, uint32_t> display;
    } negative{emit};
    const auto status = negative_frames::VisitTimelineSelection(*app, &negative,
        [](void* ctx, uint32_t kind, uint32_t, uint32_t index, int32_t frame, bool& selected) -> MmsResult {
            auto& data = *static_cast<Negative*>(ctx);
            if (kind == MMS_TIMELINE_DISPLAY) data.display[frame] |= selected ? 1u : 2u;
            else data.add(kind, index, UINT32_MAX, frame, selected ? MMS_TIMELINE_SELECTED : 0u);
            return MMS_OK;
        });
    if (status) return status;
    for (const auto& [frame, marks] : negative.display)
        emit(MMS_TIMELINE_DISPLAY, UINT32_MAX, UINT32_MAX, frame,
             marks == 3 ? MMS_TIMELINE_KEY_PARTIAL : marks == 1 ? MMS_TIMELINE_SELECTED : 0u);
    return MMS_OK;
}
#include "timeline_model_labels.inc"
} // namespace mikumikustudio::plugins
