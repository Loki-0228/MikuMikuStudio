// Included inside mikumikustudio::plugins. Only the completed projection is
// published. Never copy the editor's paint caches into a plugin view.
namespace {
constexpr size_t kHitExtent = 200;
constexpr size_t kGridBytes = kHitExtent * kHitExtent * sizeof(int32_t);
static_assert(sizeof(MMDAppState::rowHitBone) == kGridBytes &&
              sizeof(MMDAppState::rowHitMorph) == kGridBytes &&
              sizeof(MMDAppState::rowHitIk) == kGridBytes &&
              sizeof(MMDAppState::rowHitAcc) == kGridBytes);

// Model grids use 0 for an empty cell and -10 for a direct hit on slot
// zero. For a collapsed group a selected member wins over an unselected one.
void ProjectModelHit(MMDAppState& image, const MmsTimelineKeyV1& key, size_t column) {
    auto& grid = key.kind == MMS_TIMELINE_BONE ? image.rowHitBone :
                 key.kind == MMS_TIMELINE_MORPH ? image.rowHitMorph : image.rowHitIk;
    auto& cell = grid[column * kHitExtent + key.row];
    if (key.flags & MMS_TIMELINE_COLLAPSED) {
        if (cell != -1) cell = (key.flags & MMS_TIMELINE_SELECTED) ? -1 : -2;
    } else {
        cell = key.slot ? int32_t(key.slot) : -10;
    }
}


#include "legacy_model_timeline.inc"

// Keep the normal single-read case on the stack. A short read publishes
// only the required count. Never mix its metadata with a later successful view.
struct TimelineCapture {
    MmsTimelineKeyV1 local[128];
    std::unique_ptr<MmsTimelineKeyV1[]> overflow;
    template<class AllocateRows>
    MmsTimelineKeyV1* ReadModel(const MmsTimelineApiV1& api, MmsTimelineViewV1& view,
                               mdl::ModelRecord& model, uint32_t slot, MmsObjectRef expected, AllocateRows allocate) {
        ModelTimelineCapture capture;
        capture.Read(api);
        const auto& sample = capture.sample;
        Require(sample.view.modelSlot == slot && sample.object.id.lo == expected.id.lo &&
                sample.object.id.hi == expected.id.hi && sample.object.generation == expected.generation,
                "legacy timeline: active model changed");
        LegacyModelRows layout;
        layout.Build(model, sample, capture.tracks.data());
        capture.ReadLabels(api, layout, model, allocate);
        view = sample.view;
        if (view.keyCount > std::size(local)) overflow.reset(new MmsTimelineKeyV1[view.keyCount]);
        auto* result = overflow ? overflow.get() : local;
        uint32_t count = 0;
        for (uint32_t i = 0; i < view.keyCount; ++i) {
            const auto& key = capture.keys.data()[i];
            // Negative storage has no 9.32 pool slot. A positive key
            // dragged across zero retains its original identity until UP.
            if (key.frame < 0) {
                Require(key.slot == UINT32_MAX, "legacy timeline: negative key has a native slot");
                continue;
            }
            Require(!(key.flags & ~MMS_TIMELINE_SELECTED) && key.slot != UINT32_MAX &&
                    (key.frame || key.slot == (key.kind == MMS_TIMELINE_DISPLAY ? 0u : key.index)),
                    "legacy timeline: invalid native model slot");
            const auto link = layout.Link(model, key);
            const bool pinned = key.kind == MMS_TIMELINE_BONE && key.index == model.displayRootBone && sample.groupCount;
            const bool selected = (key.flags & MMS_TIMELINE_SELECTED) != 0;
            const auto column = int64_t(key.frame) - view.firstFrame +
                (selected && key.frame ? view.previewDelta : 0);
            const bool visible = (link || pinned) && column >= 0 && column < view.columnCount;
            if (!visible && !(selected && (view.flags & (MMS_TIMELINE_DRAG_NEW | MMS_TIMELINE_DRAG_EXISTING))))
                continue;
            result[count++] = {key.kind, slot, key.slot, uint32_t(key.frame),
                visible ? uint32_t(std::abs(link)) : UINT32_MAX,
                key.flags | (visible && link < 0 ? MMS_TIMELINE_COLLAPSED : 0u)};
        }
        view.keyCount = count;
        return result;
    }
    MmsTimelineKeyV1* ReadGlobal(const MmsTimelineApiV1& api, MmsTimelineViewV1& view) {
        uint32_t capacity = uint32_t(std::size(local));
        auto* rows = local;
        for (unsigned attempt = 0; ; ++attempt) {
            view = {{sizeof(view), 1, 0}};
            const auto rc = api.readView(api.context, &view, rows, capacity);
            if (rc == MMS_OK) {
                Require(view.keyCount <= capacity, "legacy timeline: invalid returned count");
                return rows;
            }
            Require(rc == MMS_E_MEMORY && attempt < 2 && view.keyCount > capacity &&
                    view.keyCount <= kByteLimit / sizeof(*rows), "legacy timeline: unavailable or oversized");
            capacity = view.keyCount;
            overflow.reset(new MmsTimelineKeyV1[capacity]);
            rows = overflow.get();
        }
    }
};
}

void LegacySceneMemory::ProjectTimeline(const MmsTimelineApiV1& timeline, const TimelineLimits& limits,
                                        const MMDAppState& identities) {
    TimelineCapture capture;
    Require(timeline.h.size == sizeof(timeline) && timeline.h.major == 1 && timeline.h.minor == 0 &&
            timeline.readView && timeline.readAccessoryTracks && timeline.readModelTracks &&
            timeline.readModelTrackLabels,
            "legacy timeline: incomplete service table");
    const bool global = reinterpret_cast<const unsigned char*>(root_)[layout_.Offset(0x328)] != 0;
    auto* model = !global && root_->slotIdx < std::size(root_->modelSlots) ?
        static_cast<mdl::ModelRecord*>(root_->modelSlots[root_->slotIdx]) : nullptr;
    Require(global || model, "legacy timeline: no active model");
    const auto allocate = [&](uint32_t groups, uint32_t faces, uint32_t bones) {
        // Use separate field identities for block reuse. No source table or
        // address is copied to the private arrays.
        const auto* owner = static_cast<const mdl::ModelRecord*>(identities.modelSlots[root_->slotIdx]);
        Require(owner != nullptr, "legacy timeline: missing model identity");
        model->groupNames = Allocate<mdl::DisplayGroup>(groups, &owner->groupNames);
        model->displayFrames = Allocate<mdl::FrameGroup>(faces, &owner->displayFrames);
        model->rbGroups = Allocate<mdl::FrameGroup>(bones, &owner->rbGroups);
    };
    const auto* rows = global ? capture.ReadGlobal(timeline, timeline_) :
        capture.ReadModel(timeline, timeline_, *model, root_->slotIdx, limits.activeModel, allocate);
    const auto& view = timeline_;
    constexpr auto drag = MMS_TIMELINE_DRAG_EXISTING | MMS_TIMELINE_DRAG_NEW;
    // A plugin-owned draft has a drag without a native box selection.
    Require(view.h.size == sizeof(view) && view.h.major == 1 && !view.h.minor &&
            !(view.globalRowMask & ~MMS_TIMELINE_GLOBAL_ROW_MASK) &&
            view.columnCount <= kHitExtent && !(view.flags & ~(MMS_TIMELINE_MARQUEE | drag)) &&
            (view.flags & drag) != drag && (!view.previewDelta || (view.flags & drag)),
            "legacy timeline: invalid view");
    Require(view.modelSlot == (global ? UINT32_MAX : root_->slotIdx),
            "legacy timeline: owner changed during capture");
    // Sparse keys cannot describe tracks with no visible keys. Both calls
    // sample the owner thread without dispatching input or plugin callbacks.
    MmsAccessoryTracksV1 list{{sizeof(list), 1, 0}};
    MmsAccessoryTrackV1 tracks[255];
    Require(timeline.readAccessoryTracks &&
            timeline.readAccessoryTracks(timeline.context, &list, tracks, uint32_t(std::size(tracks))) == MMS_OK &&
            list.h.size == sizeof(list) && list.h.major == 1 && !list.h.minor && !list.reserved &&
            list.count <= std::size(tracks) && list.listScroll >= 0 &&
            uint32_t(list.listScroll) < (std::max)(1u, list.count) &&
            (!global || view.listScroll == list.listScroll), "legacy timeline: inconsistent accessory list");
    root_->displayObjectListScrollPosition = list.listScroll;
    root_->displayObjectListMatchCount = int(list.count) + 1;
    std::fill_n(root_->jointLineMap, kHitExtent, -1);
    bool loaded[255]{};
    for (uint32_t i = 0; i < list.count; ++i) {
        const auto& track = tracks[i];
        const auto slot = track.ownerSlot;
        Require(slot < std::size(loaded) && !loaded[slot] && root_->objectSlots[slot] &&
                track.order < std::size(loaded) && track.object.generation &&
                (track.object.id.lo || track.object.id.hi) &&
                !(track.flags & ~(MMS_TIMELINE_ACCESSORY_SELECTED | MMS_TIMELINE_ACCESSORY_ACTIVE)) &&
                (!i || std::tie(tracks[i-1].order, tracks[i-1].ownerSlot) < std::tie(track.order, slot)),
                "legacy timeline: inconsistent accessory identity");
        loaded[slot] = true;
        auto& item = *static_cast<mdl::AccessoryRecord*>(root_->objectSlots[slot]);
        item.order = static_cast<uint8_t>(track.order);
        item.rowSelected = (track.flags & MMS_TIMELINE_ACCESSORY_SELECTED) != 0;
        const int line = int(i) - list.listScroll;
        if (line >= 0 && line < int(kHitExtent)) root_->jointLineMap[line] = int(slot);
        const bool active = (track.flags & MMS_TIMELINE_ACCESSORY_ACTIVE) != 0;
        const auto* keys = static_cast<const mdl::AccessoryKey*>(root_->accKeyTracks[slot]);
        const bool reachable = keys && track.cursor < limits.accessories[slot] &&
                               (!track.cursor || keys[track.cursor].frame);
        Require(!active || reachable, "legacy timeline: invalid accessory playback cursor");
        root_->accessoryTrackCursor[slot] = reachable ? track.cursor : 0;
        root_->accessoryTrackActive[slot] = active;
    }
    for (size_t slot = 0; slot < std::size(loaded); ++slot)
        Require(loaded[slot] == bool(root_->objectSlots[slot]), "legacy timeline: accessory set changed");
    Require(list.selectedSlot == UINT32_MAX ||
            (list.selectedSlot < std::size(loaded) && loaded[list.selectedSlot]),
            "legacy timeline: invalid selected accessory");
    root_->selectedObjectSlot = list.selectedSlot == UINT32_MAX ? 0 : uint8_t(list.selectedSlot);
    root_->timelineStartFrame = view.firstFrame;
    Require(view.currentFrame == root_->currentFrame, "legacy timeline: playhead mismatch");
    root_->editMode = static_cast<decltype(root_->editMode)>(view.editMode);
    // Four adjacent booleans in the reference view, separate from the
    // selection-record pointer table and the per-key selection flags.
    auto* marks = reinterpret_cast<uint8_t*>(root_) + layout_.Offset(0xA1378);
    for (uint32_t kind = MMS_TIMELINE_CAMERA; kind <= MMS_TIMELINE_GRAVITY; ++kind)
        marks[kind] = uint8_t((view.globalRowMask >> kind) & 1u);
    const int32_t origin[]{view.marqueeAnchorX, view.marqueeAnchorY};
    static_assert(sizeof(root_->pad205) == sizeof(origin));
    std::memcpy(&root_->pad205, origin, sizeof(origin));
    root_->selectionBoxDragging = (view.flags & MMS_TIMELINE_MARQUEE) != 0;
    root_->timelineSelectionChanged = (view.flags & MMS_TIMELINE_DRAG_EXISTING) != 0;

    // Unlike model grids, all five global grids use -1 for empty and 0
    // for the valid root. The other three grids start zeroed by Allocate.
    int32_t* const bands[]{root_->rowHitBand0, root_->rowHitBand1, root_->rowHitBand2, root_->rowHitBand3};
    for (auto* band : bands) std::fill_n(band, kHitExtent, -1);
    std::fill_n(root_->rowHitAcc, kHitExtent * kHitExtent, -1);
    std::vector<bool> seenBones, seenMorphs;
    const auto preview = [&](const MmsTimelineKeyV1& key) {
        return int64_t(key.frame) + (key.frame && (key.flags & MMS_TIMELINE_SELECTED) ? view.previewDelta : 0);
    };
    for (uint32_t i = 0; i < view.keyCount; ++i) {
        const auto& key = rows[i];
        const bool selected = (key.flags & MMS_TIMELINE_SELECTED) != 0;
        const bool hidden = key.row == UINT32_MAX;
        const bool accessory = key.kind == MMS_TIMELINE_ACCESSORY;
        const bool modelRow = key.kind >= MMS_TIMELINE_BONE;
        Require(key.kind <= MMS_TIMELINE_DISPLAY && modelRow != global &&
                !(key.flags & ~(MMS_TIMELINE_SELECTED | MMS_TIMELINE_COLLAPSED)) &&
                (!(key.flags & MMS_TIMELINE_COLLAPSED) || key.kind == MMS_TIMELINE_BONE || key.kind == MMS_TIMELINE_MORPH) &&
                (accessory ? key.ownerSlot < std::size(limits.accessories) : key.ownerSlot == view.modelSlot) &&
                (!modelRow || model), "legacy timeline: invalid track");
        const auto limit = accessory ? limits.accessories[key.ownerSlot] : limits.tracks[key.kind];
        Require(key.slot < limit && key.frame <= uint32_t(frame_limits::maximum),
                "legacy timeline: slot outside captured pool");
        const int64_t frame = preview(key);
        const int64_t column = frame - view.firstFrame;
        Require(frame >= frame_limits::minimum && frame <= frame_limits::maximum &&
                (hidden ? (selected && (view.flags & drag)) :
                    (key.row < kHitExtent && (modelRow || accessory || !key.row) &&
                     column >= 0 && column < view.columnCount)), "legacy timeline: invalid cell");
        if (accessory)
            Require(loaded[key.ownerSlot] && (hidden || root_->jointLineMap[key.row] == int(key.ownerSlot)),
                    "legacy timeline: accessory row changed during capture");

        // Keys() clears retired slots. A non-head zero frame therefore
        // cannot be accepted merely because the numeric slot is in range.
        if (key.kind == MMS_TIMELINE_BONE || key.kind == MMS_TIMELINE_MORPH) {
            auto& seen = key.kind == MMS_TIMELINE_BONE ? seenBones : seenMorphs;
            if (seen.empty()) seen.resize(limit);
            Require(!seen[key.slot], "legacy timeline: duplicate logical model key");
            seen[key.slot] = true;
        }
        const auto project = [&](auto* pool, size_t heads, auto mark) {
            auto& node = pool[key.slot];
            const auto displayed = static_cast<uint32_t>(frame);
            Require((key.slot < heads || key.frame) && node.frame == key.frame &&
                    bool(node.*mark) == selected, "legacy timeline: key changed during capture");
            // Original key frame fields are signed. For a positive key moved
            // through zero the signed preview is confined to the owned image.
            if (frame != key.frame) node.frame = displayed;
        };
        switch (key.kind) {
        case MMS_TIMELINE_CAMERA: project(static_cast<mdl::CameraKey*>(root_->cameraKeyTrack), 1, &mdl::CameraKey::selected); break;
        case MMS_TIMELINE_LIGHT: project(static_cast<mdl::LightKey*>(root_->lightKeyTrack), 1, &mdl::LightKey::selected); break;
        case MMS_TIMELINE_SHADOW: project(static_cast<mdl::SelfShadowKey*>(root_->selfShadowKeyTrack), 1, &mdl::SelfShadowKey::selected); break;
        case MMS_TIMELINE_GRAVITY: project(static_cast<mdl::GravityKey*>(root_->gravityKeyTrack), 1, &mdl::GravityKey::selected); break;
        case MMS_TIMELINE_ACCESSORY:
            project(static_cast<mdl::AccessoryKey*>(root_->accKeyTracks[key.ownerSlot]), 1, &mdl::AccessoryKey::selected);
            break;
        case MMS_TIMELINE_BONE: project(model->boneKeys, model->boneCount, &mdl::BoneKey::allocated); break;
        case MMS_TIMELINE_MORPH: project(model->morphKeys, model->morphCount, &mdl::MorphKey::allocated); break;
        case MMS_TIMELINE_DISPLAY: project(model->displayKeys, 1, &mdl::DisplayKey::allocated); break;
        }
        if (hidden) continue;
        if (modelRow) ProjectModelHit(*root_, key, size_t(column));
        else if (accessory) root_->rowHitAcc[size_t(column) * kHitExtent + key.row] = int32_t(key.slot);
        else bands[key.kind][column] = int32_t(key.slot);
    }
    if (root_->timelineSelectionChanged) ProjectDragLists(identities, rows);
}
