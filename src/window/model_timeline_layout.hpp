#pragma once

#include "timeline_rows.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include <mms/timeline.h>
#include <cstring>

namespace mikumikustudio::timeline_rows::detail {

// The worker consumes stored labels and member marks even when no visible
// row moves. Compare the complete typed tables without rebuilding the grid.
struct ModelDisplayState {
    std::vector<mdl::DisplayGroup> groups;
    std::vector<mdl::FrameGroup> faces, bones;

    template<class T>
    static bool SameTable(const std::vector<T>& saved, const T* current, size_t count) {
        return saved.size() == count && (!count || !std::memcmp(saved.data(), current, count * sizeof(T)));
    }
    static std::shared_ptr<const ModelDisplayState> Capture(const mdl::ModelRecord& model,
            size_t count, size_t morphs, const std::shared_ptr<const ModelDisplayState>& old) {
        const auto* headers = static_cast<const mdl::DisplayGroup*>(model.groupNames);
        const auto* members = static_cast<const mdl::FrameGroup*>(model.rbGroups);
        if (old && SameTable(old->groups, headers, count) &&
            SameTable(old->faces, model.displayFrames, morphs) &&
            SameTable(old->bones, members, model.rigidBodyCount)) return old;
        auto next = std::make_shared<ModelDisplayState>();
        if (count) next->groups.assign(headers, headers + count);
        if (morphs) next->faces.assign(model.displayFrames, model.displayFrames + morphs);
        if (model.rigidBodyCount) next->bones.assign(members, members + model.rigidBodyCount);
        return next;
    }
};

// The 200 published cells cannot describe offscreen groups, or distinguish
// two collapsed headers with different members. Keep a value-only copy in
// the same publication. No extra allocation when just the selection changes.
struct ModelTrackLayout {
    std::uint32_t groups{}, faces{}, bones{}, morphs{};
    int scroll{};
    std::vector<MmsModelTrackV1> tracks;

    // Keep a Shift anchor on this exact occurrence. Several groups may
    // reference one target, and a folded member shares its header's row.
    int RemapVisibleRow(const ModelTrackLayout& previous, int row) const noexcept {
        if (row < 0 || row >= int(RowCount) || groups != previous.groups ||
            faces != previous.faces || tracks.size() != previous.tracks.size()) return -1;
        for (size_t i = 0; i < tracks.size(); ++i) {
            const auto& from = previous.tracks[i];
            if (from.row != unsigned(row) || (i >= groups && (from.flags & MMS_TIMELINE_COLLAPSED))) continue;
            const auto& to = tracks[i];
            if (from.kind != to.kind || from.group != to.group || from.index != to.index ||
                to.row >= RowCount || (i >= groups && (to.flags & MMS_TIMELINE_COLLAPSED))) return -1;
            return int(to.row);
        }
        return -1;
    }

    bool Matches(const mdl::ModelRecord& m) const {
        if (m.boneListPos != scroll || m.boneCount != bones || m.morphCount != morphs ||
            mdl::DisplayGroupCount(m) != groups || mdl::FacialFrameCount(m) != faces ||
            tracks.size() != std::uint64_t(groups) + faces + m.rigidBodyCount ||
            (groups && (tracks[0].index != m.displayRootBone || !m.groupNames)) ||
            (faces && !m.displayFrames) || (m.rigidBodyCount && !m.rbGroups)) return false;
        const auto* names = static_cast<const mdl::DisplayGroup*>(m.groupNames);
        const bool facial = mdl::HasDedicatedFacialGroup(m);
        for (std::uint32_t g = 2; g < groups; ++g)
            if (tracks[g].flags != HeaderFlags(g, names[g], facial)) return false;
        const auto* refs = static_cast<const mdl::FrameGroup*>(m.rbGroups);
        for (std::size_t i = groups; i < tracks.size(); ++i) {
            const bool morph = i - groups < faces;
            const auto& ref = morph ? m.displayFrames[i - groups] : refs[i - groups - faces];
            if (mdl::FrameTargetIndex(ref) != tracks[i].index ||
                mdl::FrameGroupIndex(ref) != tracks[i].group - unsigned(morph)) return false;
        }
        return true;
    }

    static std::shared_ptr<const ModelTrackLayout> Capture(const mdl::ModelRecord& m) {
        auto out = std::make_shared<ModelTrackLayout>();
        const auto groups = out->groups = mdl::DisplayGroupCount(m);
        const auto faces = out->faces = mdl::FacialFrameCount(m);
        out->bones = m.boneCount;
        out->morphs = m.morphCount;
        out->scroll = m.boneListPos;
        const auto count = std::uint64_t(groups) + faces + m.rigidBodyCount;
        const auto* names = static_cast<const mdl::DisplayGroup*>(m.groupNames);
        const auto* refs = static_cast<const mdl::FrameGroup*>(m.rbGroups);
        if (count > UINT32_MAX || out->scroll < 0 || (groups && (!names || m.displayRootBone >= m.boneCount)) ||
            (faces && !m.displayFrames) || (m.rigidBodyCount && !refs)) return {};
        auto& items = out->tracks;
        items.reserve(std::size_t(count));
        if (groups) items.push_back({Bone,m.displayRootBone,0,0,0});
        const auto row = [&](std::uint64_t absolute) {
            const auto offset = std::uint32_t(out->scroll);
            return absolute > offset && absolute - offset < RowCount ? std::uint32_t(absolute - offset) : UINT32_MAX;
        };
        if (groups > 1) items.push_back({Display,UINT32_MAX,1,row(1),0});
        const bool facial = mdl::HasDedicatedFacialGroup(m);
        for (std::uint32_t g = 2; g < groups; ++g)
            items.push_back({Group,g,g,UINT32_MAX,HeaderFlags(g,names[g],facial)});

        // Two linear passes keep the source ordinal even if PMD bone
        // references are interleaved. Native expanded rows list morphs first.
        std::vector<std::uint32_t> next(groups);
        for (std::size_t i = 0; i < count - groups; ++i) {
            const bool morph = i < faces;
            const auto& ref = morph ? m.displayFrames[i] : refs[i - faces];
            const auto index = mdl::FrameTargetIndex(ref);
            const auto group = mdl::FrameGroupIndex(ref) + unsigned(morph);
            if (group < 2 || group >= groups || index >= (morph ? m.morphCount : m.boneCount)) return {};
            const auto collapsed = items[group].flags & MMS_TIMELINE_COLLAPSED;
            items.push_back({morph ? Morph : Bone,index,group,UINT32_MAX,collapsed});
            if (!collapsed) ++next[group];
        }
        std::uint32_t line = 2;
        for (std::uint32_t g = 2; g < groups; ++g) {
            items[g].row = row(line++);
            const auto size = next[g];
            next[g] = line;
            line += size;
        }
        for (std::size_t i = groups; i < items.size(); ++i) {
            auto& item = items[i];
            item.row = item.flags ? items[item.group].row : row(next[item.group]++);
        }
        return out;
    }

private:
    static std::uint32_t HeaderFlags(std::uint32_t g, const mdl::DisplayGroup& group, bool facial) {
        return (group.flags ? 0u : MMS_TIMELINE_COLLAPSED) |
               (facial && g == 2 ? MMS_TIMELINE_TRACK_FACIAL : 0u);
    }
};
} // namespace mikumikustudio::timeline_rows::detail
