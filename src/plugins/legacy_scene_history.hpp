#pragma once
#include "legacy_scene_memory.hpp"
#include "shared_history.hpp"

namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
inline constexpr NativeHistoryAction kLegacyLightingHistoryLabel{"Legacy plugin lighting", HistoryKind::Global};
inline constexpr NativeHistoryAction kLegacyCameraHistoryLabel{"Legacy plugin camera pose", HistoryKind::Global};
inline constexpr NativeHistoryAction kLegacyBoneHistoryLabel{"Legacy plugin bone pose", HistoryKind::Model};
enum class LegacyCameraModeEdit { Light, Pose, Keys };
bool OrdinaryPluginSceneEditReady(MMDApp&, bool replay = false, void* allowedCapture = nullptr) noexcept;
MmsResult PlanLegacyOrdinaryCameraModeEdit(MMDApp&, SharedHistory&,
    const std::shared_ptr<LegacySceneMemoryView>&,
    const std::shared_ptr<const LegacySceneMemoryEdits>&,
    std::shared_ptr<HistoryChange>&, LegacyCameraModeEdit&) noexcept;
MmsResult PlanLegacyOrdinaryBoneEdit(MMDApp&, SharedHistory&,
    const std::shared_ptr<LegacySceneMemoryView>&,
    const std::shared_ptr<const LegacySceneMemoryEdits>&,
    std::shared_ptr<HistoryChange>&) noexcept;
// Prepare one whole private-view edit for the existing bound native journal.
// Currently translates camera position, Euler rotation and distance. Every
// other changed byte rejects the whole edit; nothing is silently dropped.
// Empty edits return OK with no change, preserving the journal's redo branch.
// Keep view/edits alive until PrepareNative has acquired its candidate. The
// candidate owns initial validation evidence; retained history owns only the
// semantic delta and scene identities, not a full scene/view byte snapshot.
// Resident/retained parent model resources remain in the host's scene-resource
// budget, as for the existing camera attachment history participants.
// The caller owns publication/UI refresh and subsequent view reconciliation.
// This does not enable the unfinished production journal or generic getter.
MmsResult PlanLegacySceneCameraEdit(MMDApp&, SharedHistory&,
    const std::shared_ptr<LegacySceneMemoryView>&,
    const std::shared_ptr<const LegacySceneMemoryEdits>&,
    std::shared_ptr<HistoryChange>&) noexcept;
// One atomic journal operation across camera scalars, directional light and any resident models'
// local bone position/quaternion, explicit bone_edited bytes and morph weights. Pose writes
// do not invent edits to flags the plugin left untouched. Light ambient RGB
// also updates PMM colour; authored/device directions remain independent.
// Non-directional light types are not admitted. Derived matrices,
// physics mode, key pools and other fields are not writable through this route.
// Published mesh copies are readable, but pending mesh edits reject the entire
// transaction until resource writeback/history has its own validated command.
MmsResult PlanLegacySceneEdit(MMDApp&, SharedHistory&,
    const std::shared_ptr<LegacySceneMemoryView>&,
    const std::shared_ptr<const LegacySceneMemoryEdits>&,
    std::shared_ptr<HistoryChange>&) noexcept;
}
