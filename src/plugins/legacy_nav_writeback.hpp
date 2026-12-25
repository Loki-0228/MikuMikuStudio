#pragma once

#include "legacy_scene_memory.hpp"
#include "mikumikustudio/app_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/update_coordinator.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mikumikustudio::plugins {

inline constexpr std::int32_t kLegacyNavMinFrame = -100000;
inline constexpr std::int32_t kLegacyNavMaxFrame = 1000000;
inline constexpr std::uint32_t kLegacyNavMaxModelSlot =
    static_cast<std::uint32_t>(sizeof(MMDAppState::modelSlots) / sizeof(MMDAppState::modelSlots[0]));
inline constexpr std::uint32_t kLegacyNavMaxObjectSlot =
    static_cast<std::uint32_t>(sizeof(MMDAppState::objectSlots) / sizeof(MMDAppState::objectSlots[0]));

// Pure navigation / view state controlled writeback for MMDMainData:
// - camera_mode      -> MMDAppState::optflag[0] (1-byte unsigned char, 0 or 1)
// - select_model     -> MMDAppState::slotIdx (1-byte unsigned char, 0..kLegacyNavMaxModelSlot-1)
// - select_bone_type -> MMDAppState::editMode (4-byte int32_t, MMS_EDIT_MODE_* except TOOL_DRAG)
// - select_object      -> MMDAppState::selectedObjectSlot (1-byte unsigned char, 0..kLegacyNavMaxObjectSlot-1)
// - object_list_scroll -> MMDAppState::displayObjectListScrollPosition (4-byte int32_t, 0..max(0, count-1))
// - camera/light/selfshadow/gravity_row_enabled -> MMDAppState::globalTrackSelected[0..3] (4 x 1-byte bool 0/1)
// - now_frame          -> MMDAppState::currentFrame (4-byte int32_t)
// - view_left_frame  -> MMDAppState::timelineStartFrame (4-byte int32_t)
// Intentionally bypasses SharedHistory so read-only navigation never pollutes undo/redo.
struct LegacyNavWriteback {
    bool hasCameraMode = false;
    std::uint8_t cameraMode = 0;
    bool hasSelectModel = false;
    std::uint8_t selectModel = 0;
    bool hasEditMode = false;
    std::int32_t editMode = 0;
    bool hasSelectObject = false;
    std::uint8_t selectObject = 0;
    bool hasObjectListScroll = false;
    std::int32_t objectListScroll = 0;
    bool hasGlobalTrackSelected[4]{};
    std::uint8_t globalTrackSelected[4]{};
    bool hasCurrentFrame = false;
    std::int32_t currentFrame = 0;
    bool hasViewLeftFrame = false;
    std::int32_t viewLeftFrame = 0;

    bool Any() const noexcept {
        return hasCameraMode || hasSelectModel || hasEditMode || hasSelectObject ||
               hasObjectListScroll || hasGlobalTrackSelected[0] || hasGlobalTrackSelected[1] ||
               hasGlobalTrackSelected[2] || hasGlobalTrackSelected[3] ||
               hasCurrentFrame || hasViewLeftFrame;
    }
};

namespace legacy_nav_detail {

inline bool SpanInside(std::size_t idx, std::size_t off, std::size_t len) noexcept {
    return idx >= off && idx < off + len;
}

template <class T>
inline T ReadField(const std::vector<unsigned char>& bytes, std::size_t off) noexcept {
    T value{};
    std::memcpy(&value, bytes.data() + off, sizeof(T));
    return value;
}

}  // namespace legacy_nav_detail

// Decodes root-block edits if and only if EVERY changed byte falls strictly
// within the 11 supported navigation fields. Returns MMS_E_UNSUPPORTED for mixed
// edits or other root fields so callers fall through to existing planners.
inline MmsResult DecodeLegacyNavWriteback(const LegacySceneMemoryEdits& edits,
                                          LegacyNavWriteback& out) noexcept {
    out = {};
    if (!edits.Meshes().empty()) return MMS_E_UNSUPPORTED;
    if (edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_OK;

    const std::size_t offCamera = offsetof(MMDAppState, optflag);
    const std::size_t offSlot = offsetof(MMDAppState, slotIdx);
    const std::size_t offEditMode = offsetof(MMDAppState, editMode);
    const std::size_t offObject = offsetof(MMDAppState, selectedObjectSlot);
    const std::size_t offObjectScroll = offsetof(MMDAppState, displayObjectListScrollPosition);
    const std::size_t offGlobalTracks = offsetof(MMDAppState, globalTrackSelected);
    const std::size_t offFrame = offsetof(MMDAppState, currentFrame);
    const std::size_t offLeft = offsetof(MMDAppState, timelineStartFrame);

    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (legacy_nav_detail::SpanInside(i, offCamera, sizeof(MMDAppState::optflag[0]))) {
                out.hasCameraMode = true;
            } else if (legacy_nav_detail::SpanInside(i, offSlot, sizeof(MMDAppState::slotIdx))) {
                out.hasSelectModel = true;
            } else if (legacy_nav_detail::SpanInside(i, offEditMode, sizeof(MMDAppState::editMode))) {
                out.hasEditMode = true;
            } else if (legacy_nav_detail::SpanInside(i, offObject, sizeof(MMDAppState::selectedObjectSlot))) {
                out.hasSelectObject = true;
            } else if (legacy_nav_detail::SpanInside(i, offObjectScroll, sizeof(MMDAppState::displayObjectListScrollPosition))) {
                out.hasObjectListScroll = true;
            } else if (legacy_nav_detail::SpanInside(i, offGlobalTracks, sizeof(MMDAppState::globalTrackSelected))) {
                out.hasGlobalTrackSelected[i - offGlobalTracks] = true;
            } else if (legacy_nav_detail::SpanInside(i, offFrame, sizeof(MMDAppState::currentFrame))) {
                out.hasCurrentFrame = true;
            } else if (legacy_nav_detail::SpanInside(i, offLeft, sizeof(MMDAppState::timelineStartFrame))) {
                out.hasViewLeftFrame = true;
            } else {
                out = {};
                return MMS_E_UNSUPPORTED;
            }
        }
    }

    if (out.hasCameraMode) {
        out.cameraMode = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offCamera);
        if (out.cameraMode > 1u) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasSelectModel) {
        out.selectModel = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offSlot);
        if (static_cast<std::uint32_t>(out.selectModel) >= kLegacyNavMaxModelSlot) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasEditMode) {
        out.editMode = legacy_nav_detail::ReadField<std::int32_t>(block.after, offEditMode);
        // MMS_EDIT_MODE_SELECT(0)..SCALE(6), excluding transient TOOL_DRAG(5) per ui_timeline.h.
        if (out.editMode < 0 || out.editMode > 6 || out.editMode == 5) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasSelectObject) {
        out.selectObject = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offObject);
        if (static_cast<std::uint32_t>(out.selectObject) >= kLegacyNavMaxObjectSlot) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasObjectListScroll) {
        out.objectListScroll = legacy_nav_detail::ReadField<std::int32_t>(block.after, offObjectScroll);
        if (out.objectListScroll < 0) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    for (std::size_t k = 0; k < 4u; ++k) {
        if (!out.hasGlobalTrackSelected[k]) continue;
        out.globalTrackSelected[k] = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offGlobalTracks + k);
        if (out.globalTrackSelected[k] > 1u) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasCurrentFrame) {
        out.currentFrame = legacy_nav_detail::ReadField<std::int32_t>(block.after, offFrame);
        if (out.currentFrame < kLegacyNavMinFrame || out.currentFrame > kLegacyNavMaxFrame) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    if (out.hasViewLeftFrame) {
        out.viewLeftFrame = legacy_nav_detail::ReadField<std::int32_t>(block.after, offLeft);
        if (out.viewLeftFrame < kLegacyNavMinFrame || out.viewLeftFrame > kLegacyNavMaxFrame) {
            out = {};
            return MMS_E_ARGUMENT;
        }
    }
    return MMS_OK;
}

// Atomically validates live host state and applies Batch-1 navigation fields.
// Does NOT modify SharedHistory.
inline MmsResult ApplyLegacyNavWriteback(MMDApp& app, const LegacyNavWriteback& nav) noexcept {
    if (!nav.Any()) return MMS_OK;
    if (app.PlaybackActive() || app.RecordingWindow() || app.SceneMutationInProgress() ||
        app.sceneRecoveryPending)
        return MMS_E_NOT_READY;
    if (nav.hasSelectModel && !app.ModelSlot(static_cast<int>(nav.selectModel)))
        return MMS_E_ARGUMENT;
    if (nav.hasSelectObject && !app.state.objectSlots[nav.selectObject])
        return MMS_E_ARGUMENT;
    if (nav.hasObjectListScroll) {
        const std::int32_t maxScroll = app.state.displayObjectListMatchCount > 0
            ? (app.state.displayObjectListMatchCount - 1) : 0;
        if (nav.objectListScroll < 0 || nav.objectListScroll > maxScroll)
            return MMS_E_ARGUMENT;
    }
    const bool effectiveCameraMode = nav.hasCameraMode ? (nav.cameraMode != 0) : (app.state.optflag[0] != 0);
    // Non-NONE edit mode in camera mode is a conflict per ui_timeline.h (MMS_EDIT_MODE_NONE == 2).
    if (nav.hasEditMode && effectiveCameraMode && nav.editMode != 2)
        return MMS_E_CONFLICT;

    if (nav.hasCameraMode) app.state.optflag[0] = nav.cameraMode;
    if (nav.hasSelectModel) app.state.slotIdx = nav.selectModel;
    if (nav.hasEditMode) app.state.editMode = nav.editMode;
    if (nav.hasSelectObject) app.state.selectedObjectSlot = nav.selectObject;
    if (nav.hasObjectListScroll) app.state.displayObjectListScrollPosition = nav.objectListScroll;
    for (std::size_t k = 0; k < 4u; ++k)
        if (nav.hasGlobalTrackSelected[k]) app.state.globalTrackSelected[k] = nav.globalTrackSelected[k];
    if (nav.hasCurrentFrame) app.state.currentFrame = nav.currentFrame;
    if (nav.hasViewLeftFrame) app.state.timelineStartFrame = nav.viewLeftFrame;
    app.MessageSeen() = 1;
    updates::RequestViewport(&app);
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::physics_mode
// (MMDAppState::playbackPhysicsMode, 4-byte int32_t in 0..3). Authored project
// state: callers MUST route the decoded mode through PlanPhysicsMode / SharedHistory.
inline MmsResult DecodeLegacyPhysicsModeWriteback(const LegacySceneMemoryEdits& edits,
                                                  std::int32_t& outMode) noexcept {
    outMode = 0;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offPhysics = offsetof(MMDAppState, playbackPhysicsMode);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offPhysics, sizeof(MMDAppState::playbackPhysicsMode)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const std::int32_t mode = legacy_nav_detail::ReadField<std::int32_t>(block.after, offPhysics);
    if (mode < 0 || mode > 3) return MMS_E_ARGUMENT;
    outMode = mode;
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::menu_11d_flag
// (MMDAppState::floorVisible, 1-byte bool 0/1). Authored project state:
// callers MUST route the decoded flag through PlanFloor / SharedHistory.
inline MmsResult DecodeLegacyFloorWriteback(const LegacySceneMemoryEdits& edits,
                                            bool& outEnabled) noexcept {
    outEnabled = false;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offFloor = offsetof(MMDAppState, floorVisible);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offFloor, sizeof(MMDAppState::floorVisible)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const std::uint8_t value = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offFloor);
    if (value > 1u) return MMS_E_ARGUMENT;
    outEnabled = (value != 0u);
    return MMS_OK;
}

// Decodes root-block edits strictly targeting a single global display flag:
//   0: show_axis                  -> MMDAppState::groundGridEnabled
//   1: ground_shadow_enabled      -> MMDAppState::groundShadowEnabled
//   2: ground_shadow_transparency -> MMDAppState::projectedShadowBlendEnabled
//   3: black_background           -> MMDAppState::blackBackgroundEnabled
// Callers MUST route the decoded flag through PlanProjectDisplayFlag / SharedHistory.
inline MmsResult DecodeLegacyDisplayFlagWriteback(const LegacySceneMemoryEdits& edits,
                                                  unsigned& outField, bool& outEnabled) noexcept {
    outField = 0;
    outEnabled = false;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offsets[4] = {
        offsetof(MMDAppState, groundGridEnabled),
        offsetof(MMDAppState, groundShadowEnabled),
        offsetof(MMDAppState, projectedShadowBlendEnabled),
        offsetof(MMDAppState, blackBackgroundEnabled),
    };
    const std::size_t sizes[4] = {
        sizeof(MMDAppState::groundGridEnabled),
        sizeof(MMDAppState::groundShadowEnabled),
        sizeof(MMDAppState::projectedShadowBlendEnabled),
        sizeof(MMDAppState::blackBackgroundEnabled),
    };
    bool matched[4]{};
    unsigned matchCount = 0;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            bool hit = false;
            for (unsigned f = 0; f < 4u; ++f) {
                if (legacy_nav_detail::SpanInside(i, offsets[f], sizes[f])) {
                    if (!matched[f]) {
                        matched[f] = true;
                        ++matchCount;
                    }
                    hit = true;
                    break;
                }
            }
            if (!hit) return MMS_E_UNSUPPORTED;
        }
    }
    if (matchCount != 1u) return MMS_E_UNSUPPORTED;
    unsigned field = 0;
    for (unsigned f = 0; f < 4u; ++f) {
        if (matched[f]) { field = f; break; }
    }
    const std::uint8_t value = legacy_nav_detail::ReadField<std::uint8_t>(block.after, offsets[field]);
    if (value > 1u) return MMS_E_ARGUMENT;
    outField = field;
    outEnabled = (value != 0u);
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::self_shadow_mode
// (MMDAppState::selfShadowMode, 4-byte int32_t in 0..2). Authored project
// state: callers MUST route the decoded mode through PlanSelfShadowMode / SharedHistory.
inline MmsResult DecodeLegacySelfShadowModeWriteback(const LegacySceneMemoryEdits& edits,
                                                     std::int32_t& outMode) noexcept {
    outMode = 0;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offMode = offsetof(MMDAppState, selfShadowMode);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offMode, sizeof(MMDAppState::selfShadowMode)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const std::int32_t mode = legacy_nav_detail::ReadField<std::int32_t>(block.after, offMode);
    if (mode < 0 || mode > 2) return MMS_E_ARGUMENT;
    outMode = mode;
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::self_shadow_param
// (MMDAppState::physicsInterval / MMDApp::ShadowDistance(), 4-byte finite float).
// Authored project state: callers MUST route through PlanSelfShadowDistance / SharedHistory.
inline MmsResult DecodeLegacySelfShadowDistanceWriteback(const LegacySceneMemoryEdits& edits,
                                                         float& outDistance) noexcept {
    outDistance = 0.0f;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offDist = offsetof(MMDAppState, physicsInterval);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offDist, sizeof(MMDAppState::physicsInterval)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const float distance = legacy_nav_detail::ReadField<float>(block.after, offDist);
    if (!std::isfinite(distance)) return MMS_E_ARGUMENT;
    outDistance = distance;
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::is_orthographic
// (MMDAppState::cameraPerspective, 1-byte boolean 0=perspective, 1=orthographic).
// Authored project state: callers MUST route through PlanCameraProjection / SharedHistory.
inline MmsResult DecodeLegacyCameraProjectionWriteback(const LegacySceneMemoryEdits& edits,
                                                       bool& outOrthographic) noexcept {
    outOrthographic = false;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offProj = offsetof(MMDAppState, cameraPerspective);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offProj, sizeof(MMDAppState::cameraPerspective)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const std::uint8_t value = block.after[offProj];
    if (value > 1u) return MMS_E_ARGUMENT;
    outOrthographic = (value != 0u);
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::fov
// (MMDAppState::cameraFov, 4-byte finite float).
// Authored project state: callers MUST route through PlanCameraFov / SharedHistory.
inline MmsResult DecodeLegacyCameraFovWriteback(const LegacySceneMemoryEdits& edits,
                                                float& outFov) noexcept {
    outFov = 0.0f;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offFov = offsetof(MMDAppState, cameraFov);
    bool touched = false;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offFov, sizeof(MMDAppState::cameraFov)))
                return MMS_E_UNSUPPORTED;
            touched = true;
        }
    }
    if (!touched) return MMS_E_UNSUPPORTED;
    const float fov = legacy_nav_detail::ReadField<float>(block.after, offFov);
    if (!std::isfinite(fov)) return MMS_E_ARGUMENT;
    outFov = fov;
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData::light_direction
// (MMDAppState::lightDirection[3], three finite floats). Authored project state:
// callers MUST route through PlanLightDirection / SharedHistory.
inline MmsResult DecodeLegacyLightDirectionWriteback(const LegacySceneMemoryEdits& edits,
                                                     std::array<float, 3>& outDirection,
                                                     unsigned& outMask) noexcept {
    outDirection = {};
    outMask = 0;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::size_t offDir = offsetof(MMDAppState, lightDirection);
    unsigned mask = 0;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            if (!legacy_nav_detail::SpanInside(i, offDir, sizeof(MMDAppState::lightDirection)))
                return MMS_E_UNSUPPORTED;
            const std::size_t component = (i - offDir) / sizeof(float);
            mask |= (1u << component);
        }
    }
    if (!mask) return MMS_E_UNSUPPORTED;
    std::array<float, 3> dir{};
    for (unsigned k = 0; k < 3u; ++k) {
        dir[k] = legacy_nav_detail::ReadField<float>(block.after, offDir + k * sizeof(float));
        if ((mask & (1u << k)) && !std::isfinite(dir[k])) return MMS_E_ARGUMENT;
    }
    outDirection = dir;
    outMask = mask;
    return MMS_OK;
}

// Decodes root-block edits strictly targeting MMDMainData camera pose scalars:
//   0..2: camera_pos.{x,y,z} (MMDAppState::cameraPos{X,Y,Z})
//   3..5: camera_rot_{x,y,z} (MMDAppState::camera{Pitch,Yaw,Roll})
//   6:    camera_distance    (MMDAppState::cameraDistance)
// Uses exact per-field offsetof to avoid x64 padding bytes (e.g., pad38).
// Authored project state: callers MUST route through PlanCameraPose / SharedHistory.
inline MmsResult DecodeLegacyCameraPoseWriteback(const LegacySceneMemoryEdits& edits,
                                                 std::array<float, 7>& outValues,
                                                 unsigned& outMask) noexcept {
    outValues = {};
    outMask = 0;
    if (!edits.Meshes().empty() || edits.Blocks().size() != 1u) return MMS_E_UNSUPPORTED;
    const auto& block = edits.Blocks().front();
    if (block.allocationIndex != 0u || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.before.size() != block.after.size() || block.before.size() < sizeof(MMDAppState))
        return MMS_E_UNSUPPORTED;
    if (block.changed.empty()) return MMS_E_UNSUPPORTED;

    const std::array<std::size_t, 7> offsets = {
        offsetof(MMDAppState, cameraPosX),
        offsetof(MMDAppState, cameraPosY),
        offsetof(MMDAppState, cameraPosZ),
        offsetof(MMDAppState, cameraPitch),
        offsetof(MMDAppState, cameraYaw),
        offsetof(MMDAppState, cameraRoll),
        offsetof(MMDAppState, cameraDistance),
    };
    unsigned mask = 0;
    for (const auto& span : block.changed) {
        if (span.bytes == 0 || span.offset > block.after.size() ||
            span.bytes > block.after.size() - span.offset)
            return MMS_E_UNSUPPORTED;
        for (std::size_t i = span.offset; i < span.offset + span.bytes; ++i) {
            bool matched = false;
            for (unsigned k = 0; k < 7u; ++k) {
                if (legacy_nav_detail::SpanInside(i, offsets[k], sizeof(float))) {
                    mask |= (1u << k);
                    matched = true;
                    break;
                }
            }
            if (!matched) return MMS_E_UNSUPPORTED;
        }
    }
    if (!mask) return MMS_E_UNSUPPORTED;
    std::array<float, 7> values{};
    for (unsigned k = 0; k < 7u; ++k) {
        values[k] = legacy_nav_detail::ReadField<float>(block.after, offsets[k]);
        if ((mask & (1u << k)) && !std::isfinite(values[k])) return MMS_E_ARGUMENT;
    }
    outValues = values;
    outMask = mask;
    return MMS_OK;
}

}  // namespace mikumikustudio::plugins
