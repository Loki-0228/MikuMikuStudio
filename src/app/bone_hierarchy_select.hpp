#pragma once

#include <cstdint>
#include <vector>

#include "mikumikustudio/model.hpp"

namespace mikumikustudio::bone_hierarchy {

// Selects parent or next-level child bones across a multi-bone selection.
// Order when `extend == false`:
//   1. Snapshot all currently selected bones and gather their target relatives
//      (for Children: every bone whose parent is currently selected;
//       for Parent: each selected bone's valid parent index).
//   2. Deselect each initially selected bone ONLY if it actually has at least
//      one target relative (prevents clearing root/leaf bones).
//   3. Select all gathered targets (prevents wrongly deselecting an initially
//      selected bone that is itself the target of another selected bone in a
//      chain).
// When `extend == true`, step 2 is skipped so the current selection is kept.
// Returns true if the selection array or `selectedBone` changed.
inline bool Select(mdl::ModelRecord* record, bool children, bool extend) {
    if (!record || record->boneCount == 0 || !record->boneTable || !record->boneSelection)
        return false;
    const std::int32_t count = static_cast<std::int32_t>(record->boneCount);
    const mdl::BoneRecord* const bones = record->boneTable;
    unsigned char* const sel = record->boneSelection;

    std::vector<unsigned char> initial(static_cast<std::size_t>(count), 0);
    std::vector<unsigned char> hasTarget(static_cast<std::size_t>(count), 0);
    std::vector<unsigned char> targets(static_cast<std::size_t>(count), 0);

    bool anySelected = false;
    for (std::int32_t i = 0; i < count; ++i) {
        if (sel[i] != 0) {
            initial[static_cast<std::size_t>(i)] = 1;
            anySelected = true;
        }
    }
    if (!anySelected)
        return false;

    // 1. Gather targets from the initial selection snapshot.
    if (children) {
        for (std::int32_t i = 0; i < count; ++i) {
            const std::int32_t parent = bones[i].parent;
            if (parent >= 0 && parent < count && parent != i &&
                initial[static_cast<std::size_t>(parent)] != 0) {
                hasTarget[static_cast<std::size_t>(parent)] = 1;
                targets[static_cast<std::size_t>(i)] = 1;
            }
        }
    } else {
        for (std::int32_t i = 0; i < count; ++i) {
            if (initial[static_cast<std::size_t>(i)] == 0)
                continue;
            const std::int32_t parent = bones[i].parent;
            if (parent >= 0 && parent < count && parent != i) {
                hasTarget[static_cast<std::size_t>(i)] = 1;
                targets[static_cast<std::size_t>(parent)] = 1;
            }
        }
    }

    bool changed = false;
    // 2. Deselect initially selected bones that have targets (replace mode only).
    if (!extend) {
        for (std::int32_t i = 0; i < count; ++i) {
            if (initial[static_cast<std::size_t>(i)] != 0 &&
                hasTarget[static_cast<std::size_t>(i)] != 0 && sel[i] != 0) {
                sel[i] = 0;
                changed = true;
            }
        }
    }

    // 3. Select all gathered targets.
    std::int32_t firstTarget = -1;
    for (std::int32_t i = 0; i < count; ++i) {
        if (targets[static_cast<std::size_t>(i)] != 0) {
            if (firstTarget < 0)
                firstTarget = i;
            if (sel[i] == 0) {
                sel[i] = 1;
                changed = true;
            }
        }
    }

    // Keep `selectedBone` valid; prefer the first newly targeted bone.
    const std::int32_t current = record->selectedBone;
    if (current < 0 || current >= count || sel[current] == 0) {
        std::int32_t nextActive = firstTarget;
        if (nextActive < 0) {
            for (std::int32_t i = 0; i < count; ++i) {
                if (sel[i] != 0) {
                    nextActive = i;
                    break;
                }
            }
        }
        if (nextActive != current) {
            record->selectedBone = nextActive;
            changed = true;
        }
    }
    return changed;
}

}  // namespace mikumikustudio::bone_hierarchy
