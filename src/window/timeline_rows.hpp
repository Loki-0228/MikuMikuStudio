#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"

namespace mikumikustudio::timeline_rows {

// Keep the native track values aligned with mms.timeline. A group header
// can represent several tracks, even at a frame with just one visible key.
enum Kind : std::uint32_t {
    Camera = 0, Light = 1, Shadow = 2, Gravity = 3, Accessory = 4,
    Bone = 5, Morph = 6, Display = 7, Group = 8, Empty = UINT32_MAX
};
inline constexpr std::uint32_t Collapsed = 1;
inline constexpr std::uint32_t FixedRows = 4;
inline constexpr std::uint32_t RowCount = 200;

struct Row {
    std::uint32_t kind = Empty, ownerSlot = UINT32_MAX, index = UINT32_MAX, flags = 0;

    constexpr bool operator==(const Row& other) const noexcept {
        return kind == other.kind && ownerSlot == other.ownerSlot &&
               index == other.index && flags == other.flags;
    }
};

constexpr Row GlobalRow(std::uint32_t row) noexcept {
    return row < FixedRows ? Row{row} : Row{};
}

struct View {
    std::uint64_t revision = 0;
    std::uint32_t modelSlot = UINT32_MAX;
    std::int32_t listScroll = 0;
    std::array<Row, RowCount> rows{};
};

namespace detail {
struct TrackOwner {
    const void* object = nullptr;
    std::uint64_t identity = 0;
    const void* borrowed = nullptr;
    bool operator==(const TrackOwner& other) const noexcept {
        return object == other.object && identity == other.identity && borrowed == other.borrowed;
    }
};

// Pool growth keeps the identity. A borrowed pool has no identity and
// must keep its address. Neither address leaves the UI-thread publication.
template<class Key>
inline TrackOwner PoolOwner(const Key* pool, const void* object = nullptr) {
    const auto id = mdl::KeyPoolIdentity(pool);
    return {object, id, id ? nullptr : pool};
}

inline TrackOwner AccessoryOwner(MMDApp& app, int slot) {
    return PoolOwner(app.AccessoryKeys(slot), app.AccessorySlot(slot));
}

// The native order is an unsigned byte. Equal ranks keep increasing slot
// order, even for a partially populated list. No heap sort on every repaint.
struct AccessoryOrder {
    static constexpr int limit = 255;
    std::array<std::uint8_t, limit> ranks{}, slots{};
    int count = 0;

    void Capture(MMDApp& app) noexcept {
        std::array<std::uint8_t, limit> offsets{};
        for (int slot = 0; slot < limit; ++slot) {
            const auto* item = app.AccessorySlot(slot);
            const auto rank = ranks[slot] = item ? item->order : UINT8_MAX;
            if (rank < limit) ++offsets[rank];
        }
        count = 0;
        for (auto& offset : offsets) {
            const int length = offset;
            offset = static_cast<std::uint8_t>(count);
            count += length;
        }
        for (int slot = 0; slot < limit; ++slot)
            if (ranks[slot] < limit)
                slots[offsets[ranks[slot]]++] = static_cast<std::uint8_t>(slot);
    }
    int Clamp(int scroll) const noexcept { return std::clamp(scroll, 0, (std::max)(0, count - 1)); }
    bool Current(MMDApp& app) const noexcept {
        for (int slot = 0; slot < limit; ++slot) {
            const auto* item = app.AccessorySlot(slot);
            if (ranks[slot] != (item ? item->order : UINT8_MAX)) return false;
        }
        return true;
    }
};

// A key repaint can replace a pool without rebuilding the track list.
// Keep the hit owners with the cells, separate from the layout revision.
struct PaintedHits {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    std::uint64_t scene = 0;
    int firstFrame = 0, columns = 0;
    std::array<TrackOwner, FixedRows> pools{};
    const mdl::ModelRecord* model = nullptr;
    unsigned slot = UINT32_MAX;
    int scroll = 0;

    bool Matches(MMDApp& owner, int first, int end) const {
        return app == &owner && window == owner.MainWindow() && scene == owner.SceneGeneration() &&
               firstFrame == owner.TimelineStartFrame() && first >= 0 && first <= end &&
               end <= columns && end <= int(RowCount);
    }
};
inline thread_local PaintedHits painted{};

// A collapsed cell has no single slot in the native map. Preserve just
// the members which actually drew a collapsed marker, not a second grid.
struct FoldedKey {
    std::uint32_t slot;
    std::uint8_t column, line;
    bool bone;
};
inline thread_local std::vector<FoldedKey> folded;

inline std::array<TrackOwner, FixedRows> ModelPools(const mdl::ModelRecord& model) {
    const auto bones = mdl::BoneKeyPoolIdentity(model.boneKeys);
    const auto morphs = mdl::MorphKeyPoolIdentity(model.morphKeys);
    return {{{model.boneTable, bones, bones ? nullptr : model.boneKeys},
             {model.morphs, morphs, morphs ? nullptr : model.morphKeys},
             PoolOwner(model.displayKeys), {}}};
}

struct ModelTrackLayout;
struct ModelDisplayState;
struct Publication {
    View view;
    AccessoryOrder order;
    std::array<std::uint64_t, 4> accessoryMarks{};
    unsigned selectedAccessory = UINT32_MAX;
    unsigned globalRowMask = 0;
    int nameAnchor = -1;
    std::array<TrackOwner, RowCount> owners{};
    MMDApp* owner = nullptr;
    HWND window = nullptr;
    std::uint64_t scene = 0;
    const mdl::ModelRecord* model = nullptr;
    std::shared_ptr<const ModelTrackLayout> layout;
    std::shared_ptr<const ModelDisplayState> display;
    // A bone or display selection does not change the stored label tables.
    std::shared_ptr<const std::vector<std::uint8_t>> boneMarks, boneEdits;
    int activeBone = -1;
    int32_t keyframeSlotCursor = 0;
    std::uint8_t displayMark = 0;
    std::array<std::int32_t,4> morphPanel{};
    // The native per-bone reverse map retains the last visible occurrence.
    // Keep only overwritten links, including the pinned root when repeated.
    // Single-occurrence models allocate no additional storage.
    using Link = std::pair<std::uint32_t, int>;
    std::vector<Link> earlierBones;
    bool ready = false;

    void LinkBone(std::uint32_t bone, std::int32_t& current, int next) {
        if (current == next) return; // multiple members in the same folded header
        if (current || bone == model->displayRootBone) earlierBones.emplace_back(bone, current);
        current = next;
    }

    void OrderBoneLinks() {
        std::sort(earlierBones.begin(), earlierBones.end(), [](Link a, Link b) {
            if (a.first != b.first) return a.first < b.first;
            const auto row = [](int link) { return link < 0 ? -link : link; };
            return row(a.second) < row(b.second);
        });
    }

    bool Matches(MMDApp* app) const noexcept {
        if (!app || app != owner || app->MainWindow() != window || app->SceneGeneration() != scene)
            return false;
        if (app->CameraMode())
            return !model && view.modelSlot == UINT32_MAX &&
                   view.listScroll == app->DisplayObjectListScrollPosition();
        return model && view.modelSlot < kModelSlotCount && app->SelectedModelSlot() == view.modelSlot &&
               mdl::Mdl(app->SelectedModel()) == model && model->boneListPos == view.listScroll;
    }
};
inline thread_local Publication published{};
} // namespace detail

// UI thread only. Copy the values needed before any call that can dispatch
// messages. Key movement and horizontal scrolling do not change row identity.
inline const View* Current(MMDApp* app) noexcept {
    const auto& state = detail::published;
    if (!state.ready || !state.window || !app || app != state.owner || !app->WindowLayoutReady() ||
        app->SceneMutationInProgress() || app->sceneRecoveryPending ||
        FrameEditorViewportRebuilding(app) || !state.Matches(app)) return nullptr;
    return &state.view;
}

// The same model can replace a group or a reference before the next
// label sweep. Validate the mapping before consuming an input coordinate.
bool ModelLayoutCurrent(MMDApp& app);

template<class Visit>
inline bool VisitFixed(MMDApp& app, unsigned mask, Visit visit) {
    return (!(mask & 1u) || visit(Camera, app.CameraKeys(), app.state.rowHitBand0)) &&
           (!(mask & 2u) || visit(Light, app.LightKeys(), app.state.rowHitBand1)) &&
           (!(mask & 4u) || visit(Shadow, app.ShadowKeys(), app.state.rowHitBand2)) &&
           (!(mask & 8u) || visit(Gravity, app.GravityKeys(), app.state.rowHitBand3));
}

template<class Key>
inline bool CurrentKey(const Key* keys, std::size_t capacity, std::uint32_t heads,
                       std::uint32_t index, std::int64_t frame) {
    if (!keys || index >= capacity || keys[index].frame != frame) return false;
    if (index < heads) return !frame;
    const auto previous = keys[index].previous;
    return frame && previous < capacity && keys[previous].next == index;
}

inline bool FixedRangeCurrent(MMDApp& app, unsigned mask, int first, int end) {
    if (!mask || first >= end) return true;
    const auto& hits = detail::painted;
    if (!hits.Matches(app, first, end) || hits.model || !app.CameraMode()) return false;
    return VisitFixed(app, mask, [&](Kind kind, const auto* keys, const auto& cells) {
        if (!(hits.pools[kind] == detail::PoolOwner(keys))) return false;
        const auto capacity = mdl::KeyPoolCapacity(keys);
        for (int col = first; col < end; ++col) {
            const auto index = cells[col];
            if (index == -1) continue;
            if (!CurrentKey(keys, capacity, 1, index, std::int64_t(hits.firstFrame) + col)) return false;
        }
        return true;
    });
}

inline bool ModelRangeCurrent(MMDApp& app, int first, int end, int top, int bottom) {
    const auto& hits = detail::painted;
    if (!hits.Matches(app, first, end) || top < 0 || top > bottom || bottom > int(RowCount) ||
        app.CameraMode() || !hits.model || app.SelectedModelSlot() != hits.slot ||
        mdl::Mdl(app.SelectedModel()) != hits.model) return false;
    const auto& model = *hits.model;
    if (model.boneListPos != hits.scroll || hits.pools != detail::ModelPools(model)) return false;
#if !MMD_ORIGINAL_PROFILE
    if (!ModelLayoutCurrent(app)) return false;
#endif
    const auto bones = mdl::BoneKeyCapacity(model);
    const auto morphs = mdl::MorphKeyCapacity(model);
    const auto displays = mdl::KeyPoolCapacity(model.displayKeys);
    bool aggregate = false;
    for (int column = first; column < end; ++column) {
        const auto frame = std::int64_t(hits.firstFrame) + column;
        const auto valid = [&](int value, const auto* keys, std::size_t size, unsigned heads) {
            if (!value) return true;
            if (value == -1 || value == -2) { aggregate = true; return true; }
            return CurrentKey(keys, size, heads, value == -10 ? 0 : value, frame);
        };
        for (int line = top; line < bottom; ++line) {
            const auto cell = column * RowCount + line;
            if (!valid(app.state.rowHitBone[cell], model.boneKeys, bones, model.boneCount) ||
                !valid(app.state.rowHitMorph[cell], model.morphKeys, morphs, model.morphCount) ||
                !valid(app.state.rowHitIk[cell], model.displayKeys, displays, 1)) return false;
        }
    }
    if (aggregate) {
        for (const auto& key : detail::folded) {
            if (key.column < first || key.column >= end || key.line < top || key.line >= bottom) continue;
            const auto frame = std::int64_t(hits.firstFrame) + key.column;
            if (!(key.bone ? CurrentKey(model.boneKeys, bones, model.boneCount, key.slot, frame) :
                             CurrentKey(model.morphKeys, morphs, model.morphCount, key.slot, frame))) return false;
        }
    }
    return true;
}

// Accessory rows start below the four fixed bands. Resolve the slot and
// its incarnation together before consuming an old hit or a grid request.
inline bool CurrentAccessory(MMDApp& app, const View& view, std::uint32_t line, std::uint32_t slot) {
    if (line >= RowCount || slot >= std::size(app.state.accKeyTracks) ||
        app.state.jointLineMap[line] != static_cast<int>(slot) ||
        !app.AccessorySlot(slot) || !app.AccessoryKeys(slot) || !app.CameraMode()) return false;
    if (line + FixedRows < RowCount) {
        const auto& row = view.rows[line + FixedRows];
        if (row.kind != Accessory || row.ownerSlot != slot) return false;
    }
    return detail::published.order.ranks[slot] == app.AccessorySlot(slot)->order &&
           detail::published.owners[line] == detail::AccessoryOwner(app, slot);
}

// Validate the whole range before replacing the current selection. This
// runs on the owner thread with no message dispatch between check and use.
inline bool AccessoryRangeCurrent(MMDApp& app, int firstLine, int endLine,
                                  int firstColumn = 0, int endColumn = 0) {
    if (firstLine >= endLine) return true;
    if (firstLine < 0 || endLine > int(RowCount) ||
        firstColumn < 0 || endColumn > int(RowCount)) return false;
    const auto* view = Current(&app);
    if (view && !detail::published.order.Current(app)) return false;
    for (int line = firstLine; line < endLine; ++line) {
        const int slot = app.state.jointLineMap[line];
        if (slot >= 0 && (!view || !CurrentAccessory(app, *view, line, slot))) return false;
        if (firstColumn >= endColumn) continue;
        const auto* keys = slot >= 0 ? app.AccessoryKeys(slot) : nullptr;
        const auto capacity = mdl::KeyPoolCapacity(keys);
        for (int column = firstColumn; column < endColumn; ++column) {
            const auto index = app.state.rowHitAcc[RowCount * column + line];
            if (index == -1) continue;
            if (!CurrentKey(keys, capacity, 1, index, std::int64_t(app.TimelineStartFrame()) + column))
                return false;
        }
    }
    return true;
}

// Use within a single UI-thread operation, before any dispatch. Positive
// links and zero name direct rows, negative links name collapsed groups.
class BoneRows {
    const mdl::ModelRecord* model_;
    const std::vector<detail::Publication::Link>* earlier_ = nullptr;
public:
    BoneRows(MMDApp* app, const mdl::ModelRecord* model) noexcept : model_(model) {
        const auto& source = detail::published;
        if (model && !source.earlierBones.empty() && source.model == model && Current(app))
            earlier_ = &source.earlierBones;
    }
    template<class Emit>
    void ForEach(std::uint32_t bone, Emit emit) const {
        if (!model_ || !model_->boneKeyIndices || bone >= model_->boneCount) return;
        const auto link = static_cast<std::int32_t>(model_->boneKeyIndices[bone]);
        if (!link && bone != model_->displayRootBone) return;
        if (earlier_) {
            auto it = std::lower_bound(earlier_->begin(), earlier_->end(), bone,
                [](const auto& entry, std::uint32_t index) { return entry.first < index; });
            for (; it != earlier_->end() && it->first == bone; ++it) emit(it->second);
        }
        if (link > -200 && link < 200) emit(link);
    }
};

} // namespace mikumikustudio::timeline_rows
