#pragma once
#include "../../sdk/mms/include/mms/pose.h"
#include "../../sdk/mms/include/mms/scene.h"
#include "../../sdk/mms/include/mms/selection.h"
#include "../../sdk/mms/include/mms/timeline.h"
#include "../../sdk/mms/include/mms/ui_curve.h"
#include "../../sdk/mms/include/mms/ui_geometry.h"
#include "../../sdk/mms/include/mms/ui_pointer.h"
#include "../../sdk/mms/include/mms/ui_timeline.h"
#include "../../sdk/mms/include/mms/ui_workspace.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "parent_projection.hpp"

namespace mikumikustudio::facade_native {
struct EditorFlagField {
    std::uint64_t bit;
    std::size_t offset;
};
// These destinations belong to the private mmd_plugin.h projection, not to
// native host storage. The native service describes meanings, never offsets.
inline constexpr EditorFlagField editorFlags[] = {
    {MMS_SCENE_EDITOR_GROUND_SHADOW,              0x13E8},
    {MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY,     0x9FA72},
    {MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING,      0x9FCA0},
    {MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME,    0x9FCA1},
    {MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY, 0x9FCA2},
    {MMS_SCENE_EDITOR_SELF_SHADOW,                0xA10F8},
    {MMS_SCENE_EDITOR_BLACK_BACKGROUND,           0xA1104},
    {MMS_SCENE_EDITOR_CHARACTER_HIDDEN,           0xA1105},
    {MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE,          0xA1106},
    {MMS_SCENE_EDITOR_FLOOR_VISIBLE,              0xA1107},
    {MMS_SCENE_EDITOR_WIREFRAME,                  0xA1154},
};
inline constexpr std::size_t editorFlagExtent = 0xA1155;
inline constexpr std::uint64_t editorFlagMask =
    MMS_SCENE_EDITOR_GROUND_SHADOW | MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY |
    MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING | MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME |
    MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY | MMS_SCENE_EDITOR_SELF_SHADOW |
    MMS_SCENE_EDITOR_BLACK_BACKGROUND | MMS_SCENE_EDITOR_CHARACTER_HIDDEN |
    MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE | MMS_SCENE_EDITOR_FLOOR_VISIBLE |
    MMS_SCENE_EDITOR_WIREFRAME;
using ProjectEditorFlagsFn = MmsResult (MMS_CALL*)(void*, std::uint64_t);

// Owned metadata for the private legacy projection. No host layout or pointer
// is retained as a native identity. Service entry points provide owner-thread
// and lifecycle admission; an active token cannot be released underneath them.
class ParentProjectionStore {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    ParentProjectionStore();
    ~ParentProjectionStore();
    ParentProjectionStore(const ParentProjectionStore&) = delete;
    ParentProjectionStore& operator=(const ParentProjectionStore&) = delete;
    MmsResult Capture(const MmsSceneApiV1&, MmsHandle source, const ParentProjectionInput*, MmsHandle*);
    MmsResult Begin(MmsHandle);
    void End(MmsHandle) noexcept;
    MmsResult Prepare(const MmsSceneApiV1&, MmsHandle, const ParentProjectionBlock*, std::uint32_t,
                      std::vector<MmsAccessoryAttachmentEditV1>&, bool&);
    MmsResult Source(MmsHandle, MmsHandle&) const noexcept;
    bool Cancelled(MmsHandle) const noexcept;
    void Consume(MmsHandle) noexcept;
    MmsResult Cancel(MmsHandle) noexcept;
    MmsResult Release(MmsHandle) noexcept;
    void CancelAll() noexcept;
    void Clear() noexcept;
};
}

// Host-internal projection operation. The caller supplies an owned writable
// legacy image; all nonzero results preserve every byte of that image.
extern "C" MmsResult MMS_CALL MMSFacadeProjectEditorFlags(void*, std::uint64_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadModelRow(std::uint32_t*);
extern "C" MmsResult MMS_CALL MMSFacadeReadCurveRateState(MmsUiCurveRateStateV1*);
extern "C" MmsResult MMS_CALL MMSFacadeReadPointerState(MmsUiPointerStateV1*);
extern "C" MmsResult MMS_CALL MMSFacadeReadUiCoordApis(
    MmsUiGeometryApiV1*, MmsUiTimelineApiV1*, MmsUiCurveApiV1*, MmsUiCanvasGeometryApiV1*);
extern "C" MmsResult MMS_CALL MMSFacadeReadTimeline(MmsTimelineViewV1*, MmsTimelineKeyV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadAccessoryTracks(MmsAccessoryTracksV1*, MmsAccessoryTrackV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadModelTracks(MmsModelTracksV1*, MmsModelTrackV1*, std::uint32_t,
    MmsModelTimelineKeyV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadModelTrackLabels(MmsModelTrackLabelsV1*, MmsModelTrackLabelV1*,
    std::uint32_t, char*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadModelMarks(MmsModelMarksV1*, std::uint8_t*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadBoneEdits(MmsBoneEditsV1*, std::uint8_t*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadLocalBoneSamples(MmsLocalPoseViewV1*, MmsLocalBonePoseV1*, std::uint32_t, MmsId*);
extern "C" MmsResult MMS_CALL MMSFacadeReadBoneKeys(MmsBoneKeySetV1*, MmsRegisteredBoneKeyV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadLocalMorphs(MmsLocalMorphViewV1*, float*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadMorphKeys(MmsMorphKeySetV1*, MmsRegisteredMorphKeyV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadTrackStates(MmsPoseTrackViewV1*, MmsPoseTrackStateV1*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadDisplayKeys(MmsDisplayKeySetV1*, MmsRegisteredDisplayKeyV1*, std::uint32_t,
    std::uint8_t*, std::uint32_t, MmsDisplayParentV1*, std::uint32_t);
// Host menu projection. The caller owns the immutable arrays through return
// and leaves source zero. Only the dispatched command binds a writable source.
extern "C" MmsResult MMS_CALL MMSFacadeApplyPoseBatch(const MmsPoseBatchV1*);
extern "C" MmsResult MMS_CALL MMSFacadeApplyBoneKeys(const MmsBoneKeyBatchV1*);
extern "C" MmsResult MMS_CALL MMSFacadeApplyMorphKeys(const MmsMorphKeyBatchV1*);
extern "C" MmsResult MMS_CALL MMSFacadeApplyDisplayKeys(const MmsDisplayKeyBatchV1*);
extern "C" MmsResult MMS_CALL MMSFacadeReadAccessoryAttachment(std::uint64_t, std::uint64_t*, std::int32_t*);
// Compatibility text copy. The alias is resolved only inside the Facade; the
// native name service receives the full object reference and semantic query.
extern "C" std::uint32_t MMS_CALL MMSFacadeReadObjectNameW(std::uint32_t, std::uint32_t,
    std::uint32_t, std::uint32_t, std::uint32_t, wchar_t*, std::uint32_t);
extern "C" MmsResult MMS_CALL MMSFacadeReadObjectSourcePathW(std::uint32_t, wchar_t*, std::uint32_t, std::uint32_t*);
// Trusted built-in Router only: it first validates the complete current legacy
// alias cohort. This point projection does not validate any other alias.
extern "C" MmsResult MMS_CALL MMSFacadeReadObjectSourcePathAtW(std::uint32_t nativeKind,
    std::uint32_t denseIndex, std::uint32_t expectedAlias, wchar_t*, std::uint32_t, std::uint32_t*);
