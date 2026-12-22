#pragma once
#include <Windows.h>
#include <mms/plugin.h>
#include <mms/pose.h>
#include <mms/timeline.h>
#include <mms/selection.h>
#include <mms/ui_curve.h>
#include <mms/ui_geometry.h>
#include <mms/ui_pointer.h>
#include <mms/ui_timeline.h>
#include <mms/ui_workspace.h>
#include "scene_edit_source.hpp"
#include "../legacy_adapter/parent_projection.hpp"

namespace mikumikustudio::plugins {
// Trusted host registration of the already loaded compatibility module. Its
// native client uses the same service tables and retirement as other plugins.
MmsResult AttachFacadeNativeClient(HMODULE) noexcept;
// destination is owned legacy projection storage, never the live host state.
MmsResult MMS_CALL ProjectFacadeEditorFlags(void* destination, uint64_t bytes) noexcept;
MmsResult MMS_CALL ReadFacadeCurveRateState(void*, MmsUiCurveRateStateV1*) noexcept;
MmsResult MMS_CALL ReadFacadePointerState(void*, MmsUiPointerStateV1*) noexcept;
MmsResult ReadFacadeUiCoordApis(MmsUiGeometryApiV1*, MmsUiTimelineApiV1*,
                                MmsUiCurveApiV1*, MmsUiCanvasGeometryApiV1*) noexcept;
MmsResult MMS_CALL ReadFacadeTimeline(void*, MmsTimelineViewV1*, MmsTimelineKeyV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeAccessoryTracks(void*, MmsAccessoryTracksV1*, MmsAccessoryTrackV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeModelTracks(void*, MmsModelTracksV1*, MmsModelTrackV1*, uint32_t,
                                       MmsModelTimelineKeyV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeModelTrackLabels(void*, MmsModelTrackLabelsV1*, MmsModelTrackLabelV1*,
                                            uint32_t, char*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeModelMarks(void*, MmsModelMarksV1*, uint8_t*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeBoneEdits(void*, MmsBoneEditsV1*, uint8_t*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeLocalBones(void*, MmsLocalPoseViewV1*, MmsLocalBonePoseV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeLocalBonesWithIds(void*, MmsLocalPoseViewV1*, MmsLocalBonePoseV1*, uint32_t, MmsId*) noexcept;
MmsResult MMS_CALL ReadFacadeBoneKeys(void*, MmsBoneKeySetV1*, MmsRegisteredBoneKeyV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeMorphKeys(void*, MmsMorphKeySetV1*, MmsRegisteredMorphKeyV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeTrackStates(void*, MmsPoseTrackViewV1*, MmsPoseTrackStateV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeDisplayKeys(void*, MmsDisplayKeySetV1*, MmsRegisteredDisplayKeyV1*, uint32_t,
                                        uint8_t*, uint32_t, MmsDisplayParentV1*, uint32_t) noexcept;
MmsResult MMS_CALL ReadFacadeLocalMorphs(void*, MmsLocalMorphViewV1*, float*, uint32_t) noexcept;
MmsResult ApplyFacadePoseBatch(const MmsPoseBatchV1&) noexcept;
MmsResult ApplyFacadeBoneKeys(const MmsBoneKeyBatchV1&) noexcept;
MmsResult ApplyFacadeMorphKeys(const MmsMorphKeyBatchV1&) noexcept;
MmsResult ApplyFacadeDisplayKeys(const MmsDisplayKeyBatchV1&) noexcept;
inline MmsTimelineApiV1 FacadeTimelineReader() noexcept {
    return {{sizeof(MmsTimelineApiV1), 1, 0}, nullptr, ReadFacadeTimeline, ReadFacadeAccessoryTracks,
            ReadFacadeModelTracks, ReadFacadeModelTrackLabels};
}
std::unique_ptr<ScopedHostSceneEditSource> EnterFacadeEditSource(std::shared_ptr<SceneEditSourceProof>);
MmsResult CaptureFacadeAccessoryParents(const facade_native::ParentProjectionInput&, MmsHandle&) noexcept;
MmsResult ApplyFacadeAccessoryParents(MmsHandle, const facade_native::ParentProjectionBlock*,
    uint32_t count, uint32_t& changed) noexcept;
MmsResult CancelFacadeAccessoryParents(MmsHandle) noexcept;
MmsResult ReleaseFacadeAccessoryParents(MmsHandle) noexcept;
}
