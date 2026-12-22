/* Compile as C, independently of the C++ SDK. The nested packing must restore
   an including C plugin's prior state rather than leak the ABI's pack(8). */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#pragma pack(push, 1)
#include <mms/ui_pointer.h>
struct CallerPackingAfterPointer { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterPointer, second) == 1, "pointer restores caller packing");
_Static_assert(sizeof(MmsUiPointerStateV1) == 24 && offsetof(MmsUiPointerStateV1, xPx) == 8 &&
               offsetof(MmsUiPointerStateV1, yPx) == 12 && offsetof(MmsUiPointerStateV1, previousXPx) == 16 &&
               offsetof(MmsUiPointerStateV1, previousYPx) == 20, "editor pointer samples");
_Static_assert(sizeof(MmsUiPointerApiV1) == 40 && offsetof(MmsUiPointerApiV1, context) == 8 &&
               offsetof(MmsUiPointerApiV1, readState) == 16 &&
               offsetof(MmsUiPointerApiV1, acquireViewportLock) == 24 &&
               offsetof(MmsUiPointerApiV1, releaseViewportLock) == 32, "editor pointer service");
#include <mms/ui_keymap.h>
struct CallerPackingAfterKeymap { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterKeymap, second) == 1, "keymap restores caller packing");
_Static_assert(sizeof(MmsUiKeyBindingV1) == 152 && sizeof(MmsUiKeyResolveResultV1) == 160 &&
               sizeof(MmsUiKeymapApiV1) == 72 && offsetof(MmsUiKeymapApiV1, resolveKey) == 40,
               "keymap 1.0 layout under caller packing");
_Static_assert(MMS_UI_KEYMOD_FUNCTION(8) == 0x0800u &&
               (MMS_UI_KEYMOD_FUNCTION(24) & ~MMS_UI_KEYMOD_FUNCTION_MASK) == 0 &&
               (MMS_UI_KEYMOD_FUNCTION_MASK & (MMS_UI_KEYMOD_CTRL | MMS_UI_KEYMOD_SHIFT |
                MMS_UI_KEYMOD_ALT | MMS_UI_KEYMOD_META)) == 0, "function click modifier field");
#include <mms/pose.h>
struct CallerPackingAfterPose { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterPose, second) == 1, "pose restores caller packing");
_Static_assert(sizeof(MmsLocalPoseViewV1) == 72 && offsetof(MmsLocalPoseViewV1, projectEpoch) == 32 &&
               offsetof(MmsLocalPoseViewV1, modelSlot) == 48 && offsetof(MmsLocalPoseViewV1, frame) == 56 &&
               offsetof(MmsLocalPoseViewV1, physicsMode) == 64 && offsetof(MmsLocalPoseViewV1, reserved) == 68,
               "local pose identity and signed frame");
_Static_assert(sizeof(MmsLocalBonePoseV1) == 64 && offsetof(MmsLocalBonePoseV1, rotation) == 12 &&
               offsetof(MmsLocalBonePoseV1, edited) == 28 && offsetof(MmsLocalBonePoseV1, backupTranslation) == 32 &&
               offsetof(MmsLocalBonePoseV1, backupRotation) == 44 && offsetof(MmsLocalBonePoseV1, flags) == 60,
               "local pose and physics readout");
_Static_assert(sizeof(MmsLocalBoneEditV1) == 120 && offsetof(MmsLocalBoneEditV1, before) == 24 &&
               offsetof(MmsLocalBoneEditV1, translation) == 88 && offsetof(MmsLocalBoneEditV1, rotation) == 100 &&
               offsetof(MmsLocalBoneEditV1, reserved) == 116,
               "atomic local pose edits");
_Static_assert(sizeof(MmsBoneKeySetV1) == 80 && offsetof(MmsBoneKeySetV1, poolGeneration) == 48 &&
               offsetof(MmsBoneKeySetV1, keyCount) == 68 && offsetof(MmsBoneKeySetV1, frame) == 76,
               "registered bone key set");
_Static_assert(sizeof(MmsRegisteredBoneKeyV1) == 68 && offsetof(MmsRegisteredBoneKeyV1, translation) == 20 &&
               offsetof(MmsRegisteredBoneKeyV1, interpolation) == 48 && offsetof(MmsRegisteredBoneKeyV1, selected) == 64,
               "registered bone keys");
_Static_assert(sizeof(MmsLocalMorphViewV1) == 72 && offsetof(MmsLocalMorphViewV1, morphCount) == 60 &&
               offsetof(MmsLocalMorphViewV1, frame) == 64, "local morph header");
_Static_assert(sizeof(MmsKeyedBoneEditV1) == 128 && offsetof(MmsKeyedBoneEditV1, rotation) == 112 &&
               sizeof(MmsMorphWeightEditV1) == 12, "pose edit rows");
_Static_assert(sizeof(MmsBoneEditFlagV1) == 72 && offsetof(MmsBoneEditFlagV1, before) == 8 &&
               sizeof(MmsPoseModelEditV1) == 88 && offsetof(MmsPoseModelEditV1, bones) == 56 &&
               offsetof(MmsPoseModelEditV1, morphKeys) == 80 &&
               offsetof(MmsPoseModelEditV1, flagEditCount) == 52 && offsetof(MmsPoseModelEditV1, flags) == 72 &&
               sizeof(MmsPoseBatchV1) == 64 && offsetof(MmsPoseBatchV1, models) == 40 &&
               offsetof(MmsPoseBatchV1, morphKeyCount) == 56 &&
               offsetof(MmsPoseBatchV1, physicsMode) == 48, "pose batch");
_Static_assert(sizeof(MmsBoneKeyDeltaV1) == 136 && offsetof(MmsBoneKeyDeltaV1, after) == 68 &&
               sizeof(MmsBoneKeyModelEditV1) == 96 && offsetof(MmsBoneKeyModelEditV1, changes) == 88 &&
               sizeof(MmsBoneKeyBatchV1) == 32 && offsetof(MmsBoneKeyBatchV1, models) == 24, "bone key batch");
_Static_assert(sizeof(MmsMorphKeySetV1) == 80 && offsetof(MmsMorphKeySetV1, poolGeneration) == 48 &&
               offsetof(MmsMorphKeySetV1, morphCount) == 60 && offsetof(MmsMorphKeySetV1, frame) == 76,
               "morph key set");
_Static_assert(sizeof(MmsRegisteredMorphKeyV1) == 28 && offsetof(MmsRegisteredMorphKeyV1, frame) == 8 &&
               offsetof(MmsRegisteredMorphKeyV1, previous) == 12 && offsetof(MmsRegisteredMorphKeyV1, next) == 16 &&
               offsetof(MmsRegisteredMorphKeyV1, weight) == 20 && offsetof(MmsRegisteredMorphKeyV1, selected) == 24,
               "registered morph key");
_Static_assert(sizeof(MmsMorphKeyDeltaV1) == 56 && offsetof(MmsMorphKeyDeltaV1, after) == 28 &&
               sizeof(MmsMorphKeyModelEditV1) == 96 && offsetof(MmsMorphKeyModelEditV1, changes) == 88 &&
               sizeof(MmsMorphKeyBatchV1) == 32 && offsetof(MmsMorphKeyBatchV1, models) == 24, "morph key batch");
_Static_assert(sizeof(MmsPoseTrackViewV1) == 112 && offsetof(MmsPoseTrackViewV1, projectEpoch) == 32 &&
               offsetof(MmsPoseTrackViewV1, bonePoolGeneration) == 48 && offsetof(MmsPoseTrackViewV1, morphPoolGeneration) == 56 &&
               offsetof(MmsPoseTrackViewV1, modelSlot) == 64 && offsetof(MmsPoseTrackViewV1, frame) == 76 &&
               offsetof(MmsPoseTrackViewV1, flags) == 80 && offsetof(MmsPoseTrackViewV1, reserved) == 84 &&
               offsetof(MmsPoseTrackViewV1, display) == 88 &&
               offsetof(MmsPoseTrackViewV1, displayPoolGeneration) == 96 &&
               offsetof(MmsPoseTrackViewV1, keyframeSlotCursor) == 104 && offsetof(MmsPoseTrackViewV1, reserved2) == 108 &&
               sizeof(MmsPoseTrackStateV1) == 8 && offsetof(MmsPoseTrackStateV1, active) == 4 &&
               offsetof(MmsPoseTrackStateV1, reserved) == 5, "playback track states");
_Static_assert(sizeof(MmsDisplayKeySetV1) == 88 && offsetof(MmsDisplayKeySetV1, poolGeneration) == 48 &&
               offsetof(MmsDisplayKeySetV1, modelSlot) == 56 && offsetof(MmsDisplayKeySetV1, keyCount) == 64 &&
               offsetof(MmsDisplayKeySetV1, ikCount) == 72 && offsetof(MmsDisplayKeySetV1, parentCount) == 76 &&
               offsetof(MmsDisplayKeySetV1, frame) == 80 && offsetof(MmsDisplayKeySetV1, reserved) == 84 &&
               sizeof(MmsRegisteredDisplayKeyV1) == 20 && offsetof(MmsRegisteredDisplayKeyV1, visible) == 16 &&
               offsetof(MmsRegisteredDisplayKeyV1, flags) == 18 && sizeof(MmsDisplayParentV1) == 8 &&
               offsetof(MmsDisplayParentV1, boneIndex) == 4, "display key set and payloads");
_Static_assert(sizeof(MmsDisplayKeyDeltaV1) == 128 && offsetof(MmsDisplayKeyDeltaV1, field) == 20 &&
               offsetof(MmsDisplayKeyDeltaV1, beforeParent) == 32 && offsetof(MmsDisplayKeyDeltaV1, beforeObject) == 48 &&
               offsetof(MmsDisplayKeyDeltaV1, beforeBone) == 96 && offsetof(MmsDisplayKeyDeltaV1, afterBone) == 112 &&
               sizeof(MmsDisplayKeyModelEditV1) == 104 && offsetof(MmsDisplayKeyModelEditV1, changes) == 96 &&
               sizeof(MmsDisplayKeyBatchV1) == 32 && offsetof(MmsDisplayKeyBatchV1, models) == 24, "display key edits");
_Static_assert(sizeof(MmsDisplayParentStateV1) == 16 && offsetof(MmsDisplayParentStateV1, parent) == 0 &&
               offsetof(MmsDisplayParentStateV1, windowStart) == 8 && offsetof(MmsDisplayParentStateV1, windowEnd) == 12 &&
               sizeof(MmsDisplayKeyPreviewV1) == 24 && offsetof(MmsDisplayKeyPreviewV1, activeSlot) == 8 &&
               offsetof(MmsDisplayKeyPreviewV1, flags) == 12 && offsetof(MmsDisplayKeyPreviewV1, visible) == 16 &&
               offsetof(MmsDisplayKeyPreviewV1, reserved) == 17, "display key evaluation");
_Static_assert(sizeof(MmsPoseApiV1) == 112 && offsetof(MmsPoseApiV1, readLocalBones) == 16 &&
               offsetof(MmsPoseApiV1, applyLocalBones) == 24 && offsetof(MmsPoseApiV1, readBoneKeys) == 32 &&
               offsetof(MmsPoseApiV1, readLocalMorphs) == 40 && offsetof(MmsPoseApiV1, applyPoseBatch) == 48 &&
               offsetof(MmsPoseApiV1, applyBoneKeys) == 56 && offsetof(MmsPoseApiV1, readMorphKeys) == 64 &&
               offsetof(MmsPoseApiV1, applyMorphKeys) == 72 && offsetof(MmsPoseApiV1, readTrackStates) == 80 &&
               offsetof(MmsPoseApiV1, readDisplayKeys) == 88 && offsetof(MmsPoseApiV1, applyDisplayKeys) == 96 &&
               offsetof(MmsPoseApiV1, previewDisplayKeys) == 104, "pose 1.0");
#include <mms/ui_catalog.h>
struct CallerPackingAfterCatalog { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterCatalog, second) == 1, "catalog restores caller packing");
_Static_assert(sizeof(struct CallerPackingAfterCatalog) == 9, "caller pack(1) survives header");
#include <mms/ui_geometry.h>
struct CallerPackingAfterGeometry { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterGeometry, second) == 1, "geometry restores caller packing");
#include <mms/ui_input.h>
struct CallerPackingAfterInput { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterInput, second) == 1, "input restores caller packing");
#include <mms/ui_gesture.h>
_Static_assert(MMS_UI_GESTURE_SOURCE_TOUCHPAD == 4u, "touchpad source bit");
#include <mms/ui_hud.h>
struct CallerPackingAfterHud { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterHud, second) == 1, "HUD restores packing");
_Static_assert(sizeof(MmsUiHudHitV1) == 152 && offsetof(MmsUiHudHitV1, projectedPx) == 104 &&
               sizeof(MmsUiHudEventV1) == 128 && offsetof(MmsUiHudEventV1, gesture) == 120 &&
               sizeof(MmsUiHudBindingV1) == 56 && offsetof(MmsUiHudBindingV1, onInput) == 48 &&
               sizeof(MmsUiHudApiV1) == 56 && offsetof(MmsUiHudApiV1, pick) == 48, "HUD 1.0");
struct CallerPackingAfterGesture { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterGesture, second) == 1, "gesture restores caller packing");
#include <mms/ui_paint.h>
struct CallerPackingAfterPaint { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterPaint, second) == 1, "paint restores caller packing");
#include <mms/ui_workspace.h>
struct CallerPackingAfterWorkspace { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterWorkspace, second) == 1, "workspace restores caller packing");
#include <mms/ui_shell.h>
struct CallerPackingAfterShell { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterShell, second) == 1, "shell restores caller packing");
#include <mms/ui_timeline.h>
struct CallerPackingAfterTimeline { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterTimeline, second) == 1, "timeline restores caller packing");
#include <mms/ui_timeline_edit.h>
struct CallerPackingAfterTimelineEdit { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterTimelineEdit, second) == 1, "timeline editing restores caller packing");
#include <mms/ui_display_edit.h>
struct CallerPackingAfterDisplayEdit { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterDisplayEdit, second) == 1, "display editing restores caller packing");
#include <mms/selection.h>
struct CallerPackingAfterSelection { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterSelection, second) == 1, "selection restores caller packing");
#include <mms/ui_curve.h>
struct CallerPackingAfterCurve { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterCurve, second) == 1, "curve restores caller packing");
#include <mms/ui_curve_edit.h>
struct CallerPackingAfterCurveEdit { char first; uint64_t second; };
_Static_assert(offsetof(struct CallerPackingAfterCurveEdit, second) == 1, "curve editing restores caller packing");
#pragma pack(pop)
_Static_assert(sizeof(void*) == 8, "catalog C ABI is x64");
_Static_assert(sizeof(MmsUiCatalogEntryV1) == 200, "entry size");
_Static_assert(offsetof(MmsUiCatalogEntryV1, element) == 8, "entry original element");
_Static_assert(offsetof(MmsUiCatalogEntryV1, id) == 16, "entry borrowed identifier");
_Static_assert(offsetof(MmsUiCatalogEntryV1, descriptionGeneration) == 112, "entry description revision");
_Static_assert(offsetof(MmsUiCatalogEntryV1, target) == 120, "entry original target");
_Static_assert(offsetof(MmsUiCatalogEntryV1, bounds) == 152, "entry DIP bounds");
_Static_assert(offsetof(MmsUiCatalogEntryV1, kind) == 168, "entry kind");
_Static_assert(offsetof(MmsUiCatalogEntryV1, knownFields) == 180, "entry known fields");
_Static_assert(offsetof(MmsUiCatalogEntryV1, reserved) == 196, "entry tail");
_Static_assert(sizeof(MmsUiCatalogRegistrationV1) == 72, "registration size");
_Static_assert(offsetof(MmsUiCatalogRegistrationV1, handle) == 8, "registration original handle");
_Static_assert(offsetof(MmsUiCatalogRegistrationV1, kind) == 64, "registration kind");
_Static_assert(sizeof(MmsUiCatalogCapabilitiesV1) == 56, "capabilities size");
_Static_assert(offsetof(MmsUiCatalogCapabilitiesV1, maxLeasesGlobal) == 16, "global lease quota");
_Static_assert(offsetof(MmsUiCatalogCapabilitiesV1, maxRetainedBytesGlobal) == 40, "global memory quota");
_Static_assert(sizeof(MmsUiCatalogSnapshotV1) == 104, "snapshot size");
_Static_assert(offsetof(MmsUiCatalogSnapshotV1, projectEpoch) == 32, "snapshot original project epoch");
_Static_assert(offsetof(MmsUiCatalogSnapshotV1, elements) == 56, "snapshot elements span");
_Static_assert(offsetof(MmsUiCatalogSnapshotV1, registrations) == 80, "snapshot registrations span");
_Static_assert(sizeof(MmsUiCatalogApiV1) == 48, "table size");
_Static_assert(offsetof(MmsUiCatalogApiV1, context) == 8, "table borrowed context");
_Static_assert(offsetof(MmsUiCatalogApiV1, getCapabilities) == 16, "capabilities slot");
_Static_assert(offsetof(MmsUiCatalogApiV1, acquireSnapshot) == 24, "acquire slot");
_Static_assert(offsetof(MmsUiCatalogApiV1, resolveElement) == 32, "resolve slot");
_Static_assert(offsetof(MmsUiCatalogApiV1, releaseSnapshot) == 40, "release slot");
_Static_assert(sizeof(MmsUiGeometryPointV1) == 16, "geometry point size");
_Static_assert(offsetof(MmsUiGeometryPointV1, y) == 8, "geometry point second coordinate");
_Static_assert(sizeof(MmsUiGeometrySnapshotV1) == 96, "geometry snapshot size");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, handle) == 8, "geometry lease handle");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, target) == 16, "geometry original target");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, geometryRevision) == 48, "geometry target revision");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, originPx) == 56, "geometry client pixel origin");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, widthDip) == 72, "geometry local width");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, heightDip) == 80, "geometry local height");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, targetDpi) == 88, "geometry target DPI");
_Static_assert(offsetof(MmsUiGeometrySnapshotV1, clientDpi) == 92, "geometry client DPI");
_Static_assert(sizeof(MmsUiGeometryApiV1) == 48, "geometry service size");
_Static_assert(offsetof(MmsUiGeometryApiV1, context) == 8, "geometry borrowed context");
_Static_assert(offsetof(MmsUiGeometryApiV1, resolve) == 16, "geometry resolve slot");
_Static_assert(offsetof(MmsUiGeometryApiV1, acquire) == 24, "geometry acquire slot");
_Static_assert(offsetof(MmsUiGeometryApiV1, mapPoints) == 32, "geometry map points slot");
_Static_assert(offsetof(MmsUiGeometryApiV1, releaseSnapshot) == 40, "geometry release slot");
_Static_assert(sizeof(MmsUiPointerEventV1) == 104, "input event size");
_Static_assert(offsetof(MmsUiPointerEventV1, target) == 16, "input target");
_Static_assert(offsetof(MmsUiPointerEventV1, localDip) == 56, "local DIP");
_Static_assert(offsetof(MmsUiPointerEventV1, clientPx) == 72, "client pixels");
_Static_assert(offsetof(MmsUiPointerEventV1, cancelReason) == 96, "input cancellation reason");
_Static_assert(sizeof(MmsUiInputRegionV1) == 96, "input registration size");
_Static_assert(offsetof(MmsUiInputRegionV1, geometryRevision) == 40, "input registration revision");
_Static_assert(offsetof(MmsUiInputRegionV1, onPointer) == 88, "input callback");
_Static_assert(sizeof(MmsUiInputApiV1) == 72, "input service size");
_Static_assert(offsetof(MmsUiInputApiV1, invalidatePanelMapping) == 64, "panel mapping invalidation slot");
_Static_assert(offsetof(MmsUiInputApiV1, registerRegion) == 16, "input registration slot");
_Static_assert(offsetof(MmsUiInputApiV1, requestFocus) == 56, "input focus slot");
_Static_assert(sizeof(MmsUiGestureCapsV1) == 32 && offsetof(MmsUiGestureCapsV1, sources) == 8 &&
               offsetof(MmsUiGestureCapsV1, maxBindings) == 24, "gesture capabilities");
_Static_assert(sizeof(MmsUiContactV1) == 80 && offsetof(MmsUiContactV1, localDip) == 24 &&
               offsetof(MmsUiContactV1, pressure) == 56, "gesture contact sample");
_Static_assert(sizeof(MmsUiGestureEventV1) == 168 && offsetof(MmsUiGestureEventV1, geometryRevision) == 48 &&
               offsetof(MmsUiGestureEventV1, contacts) == 96 && offsetof(MmsUiGestureEventV1, scale) == 152,
               "gesture event and contact span");
_Static_assert(sizeof(MmsUiGestureBindingV1) == 40 && offsetof(MmsUiGestureBindingV1, onGesture) == 32,
               "gesture binding");
_Static_assert(sizeof(MmsUiGestureApiV1) == 48 && offsetof(MmsUiGestureApiV1, queryCaps) == 16 &&
               offsetof(MmsUiGestureApiV1, bind) == 24 && offsetof(MmsUiGestureApiV1, unbind) == 32 &&
               offsetof(MmsUiGestureApiV1, cancel) == 40, "gesture service slots");
_Static_assert(sizeof(MmsUiPaintCommandV1) == 40, "paint command size");
_Static_assert(offsetof(MmsUiPaintCommandV1, rgba) == 4, "paint color");
_Static_assert(offsetof(MmsUiPaintCommandV1, x0) == 8, "paint start");
_Static_assert(offsetof(MmsUiPaintCommandV1, y1) == 32, "paint end");
_Static_assert(sizeof(MmsUiPaintListV1) == 64, "paint list size");
_Static_assert(offsetof(MmsUiPaintListV1, target) == 8, "paint target");
_Static_assert(offsetof(MmsUiPaintListV1, geometryRevision) == 40, "paint revision");
_Static_assert(offsetof(MmsUiPaintListV1, commands) == 48, "paint borrowed commands");
_Static_assert(offsetof(MmsUiPaintListV1, count) == 56, "paint command count");
_Static_assert(offsetof(MmsUiPaintListV1, reserved) == 60, "paint reserved tail");
_Static_assert(sizeof(MmsUiPaintApiV1) == 48, "paint service size");
_Static_assert(offsetof(MmsUiPaintApiV1, context) == 8, "paint borrowed context");
_Static_assert(offsetof(MmsUiPaintApiV1, createLayer) == 16, "paint create slot");
_Static_assert(offsetof(MmsUiPaintApiV1, submit) == 24, "paint submission slot");
_Static_assert(offsetof(MmsUiPaintApiV1, destroyLayer) == 32, "paint destruction slot");
_Static_assert(offsetof(MmsUiPaintApiV1, preview) == 40, "paint preview slot");
struct WorkspaceAlignment { char first; MmsUiWorkspaceApiV1 table; };
struct CanvasAlignment { char first; MmsUiCanvasStateV1 state; };
_Static_assert(offsetof(struct WorkspaceAlignment, table) == 8 && offsetof(struct CanvasAlignment, state) == 8,
               "workspace table and state use ABI alignment");
_Static_assert(MMS_UI_CANVAS_AVAILABLE == 1u && MMS_UI_CANVAS_OWNED == 2u &&
               MMS_UI_CANVAS_OCCUPIED == 3u && MMS_UI_CANVAS_DISABLED == 4u, "canvas ownership states");
_Static_assert(sizeof(MmsUiCanvasStateV1) == 32, "canvas state size");
_Static_assert(offsetof(MmsUiCanvasStateV1, h) == 0, "canvas state header");
_Static_assert(offsetof(MmsUiCanvasStateV1, contentRevision) == 8, "canvas content revision");
_Static_assert(offsetof(MmsUiCanvasStateV1, status) == 16, "canvas status");
_Static_assert(offsetof(MmsUiCanvasStateV1, reserved) == 20, "canvas reserved");
_Static_assert(offsetof(MmsUiCanvasStateV1, region) == 24, "owned input registration");
_Static_assert(sizeof(MmsUiCanvasPartV1) == 56 && offsetof(MmsUiCanvasPartV1, id) == 0 &&
               offsetof(MmsUiCanvasPartV1, reserved) == 4 && offsetof(MmsUiCanvasPartV1, center) == 8 &&
               offsetof(MmsUiCanvasPartV1, left) == 24 && offsetof(MmsUiCanvasPartV1, top) == 32 &&
               offsetof(MmsUiCanvasPartV1, right) == 40 && offsetof(MmsUiCanvasPartV1, bottom) == 48,
               "canvas part identity, center and bounds");
_Static_assert(sizeof(MmsUiCanvasFrameV1) == 96 && offsetof(MmsUiCanvasFrameV1, h) == 0 &&
               offsetof(MmsUiCanvasFrameV1, paint) == 8 && offsetof(MmsUiCanvasFrameV1, contentRevision) == 72 &&
               offsetof(MmsUiCanvasFrameV1, parts) == 80 && offsetof(MmsUiCanvasFrameV1, partCount) == 88 &&
               offsetof(MmsUiCanvasFrameV1, reserved) == 92, "canvas atomic frame");
_Static_assert(sizeof(MmsUiCanvasMapV1) == 72 && offsetof(MmsUiCanvasMapV1, h) == 0 &&
               offsetof(MmsUiCanvasMapV1, target) == 8 && offsetof(MmsUiCanvasMapV1, geometryRevision) == 40 &&
               offsetof(MmsUiCanvasMapV1, contentRevision) == 48 && offsetof(MmsUiCanvasMapV1, presentationRevision) == 56 &&
               offsetof(MmsUiCanvasMapV1, partCount) == 64 && offsetof(MmsUiCanvasMapV1, flags) == 68 &&
               MMS_UI_CANVAS_MAP_PREVIEW == 1u, "read-only canvas map");
_Static_assert(sizeof(MmsUiCanvasGeometryApiV1) == 40 && offsetof(MmsUiCanvasGeometryApiV1, h) == 0 &&
               offsetof(MmsUiCanvasGeometryApiV1, context) == 8 && offsetof(MmsUiCanvasGeometryApiV1, readMap) == 16 &&
               offsetof(MmsUiCanvasGeometryApiV1, locate) == 24 && offsetof(MmsUiCanvasGeometryApiV1, hitTest) == 32,
               "canvas geometry table");
_Static_assert(sizeof(MmsUiFloatingWindowDescV1) == 64 &&
               offsetof(MmsUiFloatingWindowDescV1, h) == 0 &&
               offsetof(MmsUiFloatingWindowDescV1, elementId) == 8 &&
               offsetof(MmsUiFloatingWindowDescV1, title) == 24 &&
               offsetof(MmsUiFloatingWindowDescV1, x) == 40 &&
               offsetof(MmsUiFloatingWindowDescV1, y) == 44 &&
               offsetof(MmsUiFloatingWindowDescV1, width) == 48 &&
               offsetof(MmsUiFloatingWindowDescV1, height) == 52 &&
               offsetof(MmsUiFloatingWindowDescV1, flags) == 56 &&
               offsetof(MmsUiFloatingWindowDescV1, reserved) == 60, "floating window desc layout");
_Static_assert(sizeof(MmsUiFloatingWindowStateV1) == 40 &&
               offsetof(MmsUiFloatingWindowStateV1, h) == 0 &&
               offsetof(MmsUiFloatingWindowStateV1, x) == 8 &&
               offsetof(MmsUiFloatingWindowStateV1, y) == 12 &&
               offsetof(MmsUiFloatingWindowStateV1, width) == 16 &&
               offsetof(MmsUiFloatingWindowStateV1, height) == 20 &&
               offsetof(MmsUiFloatingWindowStateV1, dpi) == 24 &&
               offsetof(MmsUiFloatingWindowStateV1, flags) == 28 &&
               offsetof(MmsUiFloatingWindowStateV1, geometryRevision) == 32, "floating window state layout");
_Static_assert(sizeof(MmsUiWorkspacePresetInfoV1) == 96 &&
               offsetof(MmsUiWorkspacePresetInfoV1, h) == 0 &&
               offsetof(MmsUiWorkspacePresetInfoV1, name) == 8 &&
               offsetof(MmsUiWorkspacePresetInfoV1, nameBytes) == 72 &&
               offsetof(MmsUiWorkspacePresetInfoV1, hiddenRegions) == 76 &&
               offsetof(MmsUiWorkspacePresetInfoV1, flags) == 80 &&
               offsetof(MmsUiWorkspacePresetInfoV1, reserved) == 84 &&
               offsetof(MmsUiWorkspacePresetInfoV1, revision) == 88, "workspace preset info layout");
_Static_assert(sizeof(MmsUiWorkspaceApiV1) == 200, "workspace table size");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, h) == 0, "workspace header");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, context) == 8, "workspace context");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, queryCanvas) == 16, "workspace query slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, mountCanvas) == 24, "workspace mount slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, presentCanvas) == 32, "workspace present slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, releaseCanvas) == 40, "workspace release slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, previewCanvas) == 48, "workspace preview slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, queryRegions) == 56, "workspace queryRegions slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, acquireRegion) == 64, "workspace acquireRegion slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, releaseRegion) == 72, "workspace releaseRegion slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, openFloatingWindow) == 80, "workspace openFloatingWindow slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, closeFloatingWindow) == 88, "workspace closeFloatingWindow slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, setFloatingBounds) == 96, "workspace setFloatingBounds slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, queryFloatingWindow) == 104, "workspace queryFloatingWindow slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, savePreset) == 112, "workspace savePreset slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, applyPreset) == 120, "workspace applyPreset slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, deletePreset) == 128, "workspace deletePreset slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, listPresets) == 136, "workspace listPresets slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, exportPresetJson) == 144, "workspace exportPresetJson slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, importPresetJson) == 152, "workspace importPresetJson slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, queryDockTree) == 160, "workspace queryDockTree slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, setDockTree) == 168, "workspace setDockTree slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, dockPanel) == 176, "workspace dockPanel slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, setSplitRatio) == 184, "workspace setSplitRatio slot");
_Static_assert(offsetof(MmsUiWorkspaceApiV1, setActiveTab) == 192, "workspace setActiveTab slot");
_Static_assert(sizeof(MmsUiShellViewportV1) == 32 && offsetof(MmsUiShellViewportV1, left) == 8 &&
               offsetof(MmsUiShellViewportV1, bottom) == 20 && offsetof(MmsUiShellViewportV1, flags) == 24 &&
               offsetof(MmsUiShellViewportV1, reserved) == 28, "shell viewport layout");
_Static_assert(sizeof(MmsUiShellDescV1) == 72 && offsetof(MmsUiShellDescV1, id) == 8 &&
               offsetof(MmsUiShellDescV1, context) == 24 && offsetof(MmsUiShellDescV1, flags) == 32 &&
               offsetof(MmsUiShellDescV1, onActivate) == 40 && offsetof(MmsUiShellDescV1, onDeactivate) == 48 &&
               offsetof(MmsUiShellDescV1, onNcHitTest) == 56 && offsetof(MmsUiShellDescV1, onViewportInput) == 64,
               "shell desc layout");
_Static_assert(sizeof(MmsUiShellStateV1) == 48 && offsetof(MmsUiShellStateV1, active) == 8 &&
               offsetof(MmsUiShellStateV1, activeShell) == 24 && offsetof(MmsUiShellStateV1, shellRevision) == 32 &&
               offsetof(MmsUiShellStateV1, viewportRevision) == 40, "shell state layout");
_Static_assert(sizeof(MmsUiShellPanelInfoV1) == 216 && offsetof(MmsUiShellPanelInfoV1, id) == 8 &&
               offsetof(MmsUiShellPanelInfoV1, ownerPlugin) == 136 && offsetof(MmsUiShellPanelInfoV1, idBytes) == 200 &&
               offsetof(MmsUiShellPanelInfoV1, ownerBytes) == 204 && offsetof(MmsUiShellPanelInfoV1, flags) == 208 &&
               offsetof(MmsUiShellPanelInfoV1, reserved) == 212, "shell panel info layout");
_Static_assert(sizeof(MmsUiShellApiV1) == 120 && offsetof(MmsUiShellApiV1, registerShell) == 16 &&
               offsetof(MmsUiShellApiV1, unregisterShell) == 24 && offsetof(MmsUiShellApiV1, activateShell) == 32 &&
               offsetof(MmsUiShellApiV1, deactivateShell) == 40 && offsetof(MmsUiShellApiV1, setViewport) == 48 &&
               offsetof(MmsUiShellApiV1, queryState) == 56 && offsetof(MmsUiShellApiV1, listPanels) == 64 &&
               offsetof(MmsUiShellApiV1, mountPanel) == 72 && offsetof(MmsUiShellApiV1, unmountPanel) == 80 &&
               offsetof(MmsUiShellApiV1, focusPanel) == 88 &&
               offsetof(MmsUiShellApiV1, queryViewportSurfaceCaps) == 96 &&
               offsetof(MmsUiShellApiV1, acquireViewportSurface) == 104 &&
               offsetof(MmsUiShellApiV1, releaseViewportSurface) == 112, "shell api layout");
_Static_assert(sizeof(MmsTimelineViewV1) == 56, "timeline snapshot size");
_Static_assert(offsetof(MmsTimelineViewV1, globalRowMask) == 36 && MMS_TIMELINE_GLOBAL_ROW_MASK ==
               ((1u << MMS_TIMELINE_CAMERA) | (1u << MMS_TIMELINE_LIGHT) |
                (1u << MMS_TIMELINE_SHADOW) | (1u << MMS_TIMELINE_GRAVITY)), "timeline global row selection");
_Static_assert(sizeof(MmsModelTrackLabelV1) == 32 && offsetof(MmsModelTrackLabelV1, offset) == 16 &&
               offsetof(MmsModelTrackLabelV1, fallbackOrdinal) == 28 &&
               sizeof(MmsModelTrackLabelsV1) == 56 && offsetof(MmsModelTrackLabelsV1, format) == 40 &&
               offsetof(MmsModelTrackLabelsV1, byteCount) == 48, "model track labels");
_Static_assert(sizeof(MmsTimelineApiV1) == 48 && offsetof(MmsTimelineApiV1, readView) == 16 &&
               offsetof(MmsTimelineApiV1, readAccessoryTracks) == 24 &&
               offsetof(MmsTimelineApiV1, readModelTracks) == 32 &&
               offsetof(MmsTimelineApiV1, readModelTrackLabels) == 40, "timeline queries");
_Static_assert(sizeof(MmsModelTrackV1) == 20 && offsetof(MmsModelTrackV1, flags) == 16, "model track");
_Static_assert(sizeof(MmsModelTimelineKeyV1) == 20 && offsetof(MmsModelTimelineKeyV1, frame) == 12, "signed model key");
_Static_assert(sizeof(MmsModelTracksV1) == 112 && offsetof(MmsModelTracksV1, rowsRevision) == 32 &&
               offsetof(MmsModelTracksV1, view) == 40 && offsetof(MmsModelTracksV1, count) == 96, "model track metadata");
_Static_assert(sizeof(MmsAccessoryTracksV1) == 24 && offsetof(MmsAccessoryTracksV1, listScroll) == 16, "accessory list metadata");
_Static_assert(sizeof(MmsAccessoryTrackV1) == 40 && offsetof(MmsAccessoryTrackV1, cursor) == 32, "accessory playback cursor");
_Static_assert(offsetof(MmsTimelineViewV1, marqueeAnchorX) == 40, "timeline canvas anchor X");
_Static_assert(offsetof(MmsTimelineViewV1, marqueeAnchorY) == 44, "timeline canvas anchor Y");
_Static_assert(offsetof(MmsTimelineViewV1, currentFrame) == 48, "timeline playhead frame");
_Static_assert(offsetof(MmsTimelineViewV1, editMode) == 52, "timeline viewport edit mode");
_Static_assert(sizeof(MmsUiTimelineViewV1) == 88, "timeline view size");
_Static_assert(offsetof(MmsUiTimelineViewV1, target) == 8, "timeline target");
_Static_assert(offsetof(MmsUiTimelineViewV1, geometryRevision) == 40, "timeline geometry");
_Static_assert(offsetof(MmsUiTimelineViewV1, scrollRevision) == 48, "timeline horizontal scroll");
_Static_assert(offsetof(MmsUiTimelineViewV1, rowsRevision) == 56, "timeline tracks");
_Static_assert(offsetof(MmsUiTimelineViewV1, part) == 64, "timeline part");
_Static_assert(offsetof(MmsUiTimelineViewV1, listScroll) == 84, "timeline vertical scroll");
_Static_assert(sizeof(MmsUiTimelineCellV1) == 72, "timeline cell size");
_Static_assert(offsetof(MmsUiTimelineCellV1, frame) == 8, "signed frame");
_Static_assert(offsetof(MmsUiTimelineCellV1, kind) == 20, "track kind");
_Static_assert(offsetof(MmsUiTimelineCellV1, left) == 40, "timeline bounds");
_Static_assert(sizeof(MmsUiTimelineScrollV1) == 24, "timeline scroll size");
_Static_assert(offsetof(MmsUiTimelineScrollV1, mask) == 8, "timeline scroll mask");
_Static_assert(offsetof(MmsUiTimelineScrollV1, reserved) == 12, "timeline scroll reserved");
_Static_assert(offsetof(MmsUiTimelineScrollV1, firstFrame) == 16, "timeline scroll frame");
_Static_assert(offsetof(MmsUiTimelineScrollV1, listScroll) == 20, "timeline scroll row");
_Static_assert(sizeof(MmsUiTimelineApiV1) == 80, "timeline table");
_Static_assert(offsetof(MmsUiTimelineApiV1, readView) == 16, "timeline read slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, hitTest) == 24, "timeline hit slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, locate) == 32, "timeline locate slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, bindPointer) == 40, "timeline gesture slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, applyScroll) == 48, "timeline scroll slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, seekFrame) == 56, "timeline seek slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, setEditMode) == 64, "timeline edit mode slot");
_Static_assert(offsetof(MmsUiTimelineApiV1, selectActiveModel) == 72, "timeline select model slot");
_Static_assert(sizeof(MmsUiTimelineEditApiV1) == 80, "timeline edit table size");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, readCommittedFrame) == 72, "timeline committed frame");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, h) == 0, "timeline edit header");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, context) == 8, "timeline edit context");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, readKey) == 16, "timeline key lookup slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, beginDraft) == 24, "timeline draft start slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, updateDraft) == 32, "timeline draft update slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, commitDraft) == 40, "timeline draft commit slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, cancelDraft) == 48, "timeline draft cancel slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, readDraft) == 56, "timeline effective frame slot");
_Static_assert(offsetof(MmsUiTimelineEditApiV1, readResult) == 64, "timeline draft result slot");
_Static_assert((MMS_UI_TIMELINE_KEY_FIXED & MMS_TIMELINE_SELECTED) == 0, "fixed keys can also be selected");
struct DisplayEditAlignment { char first; MmsUiDisplayEditApiV1 table; };
_Static_assert(offsetof(struct DisplayEditAlignment, table) == 8, "display edit table alignment");
_Static_assert(sizeof(MmsUiDisplayEditApiV1) == 64, "display edit table size");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, h) == 0, "display edit header");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, context) == 8, "display edit context");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, beginDraft) == 16, "display draft start slot");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, updateDraft) == 24, "display draft update slot");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, commitDraft) == 32, "display draft commit slot");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, cancelDraft) == 40, "display draft cancel slot");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, readDraft) == 48, "display draft preview slot");
_Static_assert(offsetof(MmsUiDisplayEditApiV1, readResult) == 56, "display draft result slot");
_Static_assert(sizeof(MmsSelectionKeyV1) == 20, "selection key size");
_Static_assert(offsetof(MmsSelectionKeyV1, kind) == 0, "selection track kind");
_Static_assert(offsetof(MmsSelectionKeyV1, ownerSlot) == 4, "selection owner");
_Static_assert(offsetof(MmsSelectionKeyV1, index) == 8, "selection track index");
_Static_assert(offsetof(MmsSelectionKeyV1, frame) == 12, "selection signed frame");
_Static_assert(offsetof(MmsSelectionKeyV1, flags) == 16, "selection flags");
_Static_assert(sizeof(MmsTimelineSelectionV1) == 40, "timeline selection size");
_Static_assert(offsetof(MmsTimelineSelectionV1, h) == 0, "timeline selection header");
_Static_assert(offsetof(MmsTimelineSelectionV1, projectEpoch) == 8, "selection project epoch");
_Static_assert(offsetof(MmsTimelineSelectionV1, sceneRevision) == 16, "selection scene revision");
_Static_assert(offsetof(MmsTimelineSelectionV1, selectionRevision) == 24, "selection revision");
_Static_assert(offsetof(MmsTimelineSelectionV1, modelSlot) == 32, "selection active model");
_Static_assert(offsetof(MmsTimelineSelectionV1, keyCount) == 36, "selection required capacity");
_Static_assert(sizeof(MmsTimelineRangeV1) == 16, "inclusive timeline rectangle size");
_Static_assert(offsetof(MmsTimelineRangeV1, firstFrame) == 0, "range start frame");
_Static_assert(offsetof(MmsTimelineRangeV1, lastFrame) == 4, "range end frame");
_Static_assert(offsetof(MmsTimelineRangeV1, firstRow) == 8, "range top row");
_Static_assert(offsetof(MmsTimelineRangeV1, lastRow) == 12, "range bottom row");
_Static_assert(sizeof(MmsModelMemberV1) == 12 && offsetof(MmsModelMemberV1, track) == 8, "model member");
_Static_assert(sizeof(MmsModelSelectionV1) == 72 && offsetof(MmsModelSelectionV1, projectEpoch) == 32 &&
               offsetof(MmsModelSelectionV1, rowsRevision) == 48 && offsetof(MmsModelSelectionV1, memberCount) == 68,
               "model selection");
_Static_assert(sizeof(MmsModelMarksV1) == 88 && offsetof(MmsModelMarksV1, object) == 8 &&
               offsetof(MmsModelMarksV1, projectEpoch) == 32 && offsetof(MmsModelMarksV1, modelSlot) == 48 &&
               offsetof(MmsModelMarksV1, activeBone) == 56 && offsetof(MmsModelMarksV1, displayMark) == 60 &&
               offsetof(MmsModelMarksV1, morphPanel) == 64 && offsetof(MmsModelMarksV1, focusedBone) == 80 &&
               offsetof(MmsModelMarksV1, morphCount) == 84, "model editor marks");
_Static_assert(sizeof(MmsBoneEditsV1) == 64 && offsetof(MmsBoneEditsV1, object) == 8 &&
               offsetof(MmsBoneEditsV1, projectEpoch) == 32 && offsetof(MmsBoneEditsV1, sceneRevision) == 40 &&
               offsetof(MmsBoneEditsV1, modelSlot) == 48 && offsetof(MmsBoneEditsV1, boneCount) == 52 &&
               offsetof(MmsBoneEditsV1, frame) == 56 && offsetof(MmsBoneEditsV1, available) == 60,
               "bone edit observations");
_Static_assert(offsetof(MmsSelectionApiV1, beginPanelMove) == 120, "panel selection move slot");
_Static_assert(sizeof(MmsTimelinePanelTrackV1) == 16 && offsetof(MmsTimelinePanelTrackV1, row) == 12, "panel track");
_Static_assert(offsetof(MmsSelectionApiV1, readPanelRange) == 128 &&
               offsetof(MmsSelectionApiV1, beginPanelMarquee) == 136 &&
               offsetof(MmsSelectionApiV1, updatePanelMarquee) == 144, "panel marquee slots");
_Static_assert(sizeof(MmsTimelineRowV1) == 32 && offsetof(MmsTimelineRowV1, kind) == 24 &&
               offsetof(MmsTimelineRowV1, reserved) == 28, "row identity");
_Static_assert(sizeof(MmsRowSelectionV1) == 112 && offsetof(MmsRowSelectionV1, selectionRevision) == 32 &&
               offsetof(MmsRowSelectionV1, activeAccessory) == 40 && offsetof(MmsRowSelectionV1, anchor) == 64 &&
               offsetof(MmsRowSelectionV1, modelSlot) == 96 && offsetof(MmsRowSelectionV1, globalRowMask) == 100 &&
               offsetof(MmsRowSelectionV1, accessoryCount) == 104 && offsetof(MmsRowSelectionV1, selectedCount) == 108,
               "row selection snapshot");
_Static_assert(offsetof(MmsSelectionApiV1, readRows) == 152 && offsetof(MmsSelectionApiV1, applyRows) == 160 &&
               MMS_EVENT_ROW_SELECTION_CHANGED == 20, "row selection slots and explicit event");
_Static_assert(sizeof(MmsModelGroupStateV1) == 8 && offsetof(MmsModelGroupStateV1, expanded) == 4 &&
               offsetof(MmsSelectionApiV1, applyModelGroups) == 168, "model group command");
_Static_assert(sizeof(MmsSelectionApiV1) == 176 && offsetof(MmsSelectionApiV1, readModelMarks) == 104 &&
               offsetof(MmsSelectionApiV1, readBoneEdits) == 112,
               "selection table size and raw mark reader");
_Static_assert(offsetof(MmsSelectionApiV1, readModelMembers) == 88 &&
               offsetof(MmsSelectionApiV1, applyModelMembers) == 96, "member selection slots");
_Static_assert(offsetof(MmsSelectionApiV1, h) == 0, "selection table header");
_Static_assert(offsetof(MmsSelectionApiV1, context) == 8, "selection table context");
_Static_assert(offsetof(MmsSelectionApiV1, readTimeline) == 16, "selection read slot");
_Static_assert(offsetof(MmsSelectionApiV1, applyTimeline) == 24, "selection command slot");
_Static_assert(offsetof(MmsSelectionApiV1, beginTimelineMove) == 32, "selection move slot");
_Static_assert(offsetof(MmsSelectionApiV1, readTimelineRange) == 40, "selection range read slot");
_Static_assert(offsetof(MmsSelectionApiV1, beginMarquee) == 48, "marquee begin slot");
_Static_assert(offsetof(MmsSelectionApiV1, readMarquee) == 56, "marquee preview slot");
_Static_assert(offsetof(MmsSelectionApiV1, commitMarquee) == 64, "marquee commit slot");
_Static_assert(offsetof(MmsSelectionApiV1, cancelMarquee) == 72, "marquee cancellation slot");
_Static_assert(offsetof(MmsSelectionApiV1, readMarqueeResult) == 80, "marquee result slot");
_Static_assert(sizeof(MmsUiCurveControlV1) == 32, "curve control size");
_Static_assert(offsetof(MmsUiCurveControlV1, localDip) == 0, "control location");
_Static_assert(offsetof(MmsUiCurveControlV1, value) == 16, "control data");
_Static_assert(sizeof(MmsUiCurveViewV1) == 184, "curve view size");
_Static_assert(offsetof(MmsUiCurveViewV1, target) == 8, "curve target");
_Static_assert(offsetof(MmsUiCurveViewV1, geometryRevision) == 40, "curve geometry revision");
_Static_assert(offsetof(MmsUiCurveViewV1, curveRevision) == 48, "curve mapping revision");
_Static_assert(offsetof(MmsUiCurveViewV1, mode) == 56, "curve mode");
_Static_assert(offsetof(MmsUiCurveViewV1, flags) == 60, "curve flags");
_Static_assert(offsetof(MmsUiCurveViewV1, kind) == 64, "curve track kind");
_Static_assert(offsetof(MmsUiCurveViewV1, ownerSlot) == 68, "curve track owner");
_Static_assert(offsetof(MmsUiCurveViewV1, channel) == 72, "curve channel");
_Static_assert(offsetof(MmsUiCurveViewV1, axis) == 76, "curve axis");
_Static_assert(offsetof(MmsUiCurveViewV1, boneIndex) == 80, "curve bone");
_Static_assert(offsetof(MmsUiCurveViewV1, selectedCount) == 84, "curve selection size");
_Static_assert(offsetof(MmsUiCurveViewV1, xMin) == 88, "curve frame range");
_Static_assert(offsetof(MmsUiCurveViewV1, yMin) == 104, "curve value range");
_Static_assert(offsetof(MmsUiCurveViewV1, controls) == 120, "curve controls");
_Static_assert(sizeof(MmsUiCurveHitV1) == 32, "curve hit size");
_Static_assert(offsetof(MmsUiCurveHitV1, handle) == 8, "curve grip index");
_Static_assert(offsetof(MmsUiCurveHitV1, reserved) == 12, "curve hit padding");
_Static_assert(offsetof(MmsUiCurveHitV1, value) == 16, "curve pointer data");
_Static_assert(MMS_UI_RATE_UNIFORM == 1u && MMS_UI_RATE_HAS_COPY == 2u, "rate state flags");
_Static_assert(sizeof(MmsUiRateBytesV1) == 4, "rate control bytes");
_Static_assert(offsetof(MmsUiRateBytesV1, x1) == 0 && offsetof(MmsUiRateBytesV1, y1) == 1 &&
               offsetof(MmsUiRateBytesV1, x2) == 2 && offsetof(MmsUiRateBytesV1, y2) == 3,
               "rate control order");
_Static_assert(sizeof(MmsUiCurveRateStateV1) == 48, "rate state size");
_Static_assert(offsetof(MmsUiCurveRateStateV1, flags) == 8 &&
               offsetof(MmsUiCurveRateStateV1, dragHandle) == 12, "rate state flags and drag");
_Static_assert(offsetof(MmsUiCurveRateStateV1, controls) == 16 &&
               offsetof(MmsUiCurveRateStateV1, clipboard) == 20 &&
               sizeof(((MmsUiCurveRateStateV1*)0)->clipboard) == 24, "rate state and six copied lanes");
_Static_assert(offsetof(MmsUiCurveRateStateV1, reserved) == 44, "rate state reserved");
_Static_assert(sizeof(MmsUiCurveApiV1) == 56, "curve table size");
_Static_assert(offsetof(MmsUiCurveApiV1, context) == 8, "curve borrowed context");
_Static_assert(offsetof(MmsUiCurveApiV1, readView) == 16, "curve view slot");
_Static_assert(offsetof(MmsUiCurveApiV1, hitTest) == 24, "curve hit slot");
_Static_assert(offsetof(MmsUiCurveApiV1, locate) == 32, "curve inverse slot");
_Static_assert(offsetof(MmsUiCurveApiV1, bindPointer) == 40, "curve gesture slot");
_Static_assert(offsetof(MmsUiCurveApiV1, readRateState) == 48, "rate state slot");
_Static_assert(MMS_UI_CURVE_LINKED == 32u, "curve linked control flag");
_Static_assert(MMS_UI_CURVE_FIRST_BLOCKED == 64u && MMS_UI_CURVE_SECOND_BLOCKED == 128u,
               "curve per-handle availability flags");
_Static_assert(sizeof(MmsUiCurveParametersV1) == 160, "semantic curve snapshot size");
_Static_assert(offsetof(MmsUiCurveParametersV1, h) == 0, "parameter header");
_Static_assert(offsetof(MmsUiCurveParametersV1, projectEpoch) == 8, "parameter project");
_Static_assert(offsetof(MmsUiCurveParametersV1, sceneRevision) == 16, "parameter scene");
_Static_assert(offsetof(MmsUiCurveParametersV1, curveRevision) == 24, "parameter selection and interval");
_Static_assert(offsetof(MmsUiCurveParametersV1, mode) == 32, "parameter mode");
_Static_assert(offsetof(MmsUiCurveParametersV1, flags) == 36, "parameter flags");
_Static_assert(offsetof(MmsUiCurveParametersV1, kind) == 40, "parameter track kind");
_Static_assert(offsetof(MmsUiCurveParametersV1, ownerSlot) == 44, "parameter owner");
_Static_assert(offsetof(MmsUiCurveParametersV1, channel) == 48, "parameter channel");
_Static_assert(offsetof(MmsUiCurveParametersV1, axis) == 52, "parameter component");
_Static_assert(offsetof(MmsUiCurveParametersV1, boneIndex) == 56, "parameter bone");
_Static_assert(offsetof(MmsUiCurveParametersV1, selectedCount) == 60, "parameter selection count");
_Static_assert(offsetof(MmsUiCurveParametersV1, xMin) == 64, "parameter frame minimum");
_Static_assert(offsetof(MmsUiCurveParametersV1, xMax) == 72, "parameter frame maximum");
_Static_assert(offsetof(MmsUiCurveParametersV1, yMin) == 80, "parameter value minimum");
_Static_assert(offsetof(MmsUiCurveParametersV1, yMax) == 88, "parameter value maximum");
_Static_assert(offsetof(MmsUiCurveParametersV1, startValue) == 96, "parameter first endpoint");
_Static_assert(offsetof(MmsUiCurveParametersV1, endValue) == 104, "parameter last endpoint");
_Static_assert(offsetof(MmsUiCurveParametersV1, controls) == 112, "parameter controls");
_Static_assert(offsetof(MmsUiCurveParametersV1, weights) == 144, "parameter weights");
_Static_assert(sizeof(MmsUiCurveOptionsV1) == 16, "curve options size");
_Static_assert(offsetof(MmsUiCurveOptionsV1, mode) == 0, "curve options mode");
_Static_assert(offsetof(MmsUiCurveOptionsV1, channel) == 4, "curve options channel");
_Static_assert(offsetof(MmsUiCurveOptionsV1, axis) == 8, "curve options axis");
_Static_assert(offsetof(MmsUiCurveOptionsV1, flags) == 12, "curve options flags");
_Static_assert(sizeof(MmsUiCurveSettingsV1) == 64, "curve settings size");
_Static_assert(offsetof(MmsUiCurveSettingsV1, h) == 0, "curve settings header");
_Static_assert(offsetof(MmsUiCurveSettingsV1, projectEpoch) == 8, "curve settings epoch");
_Static_assert(offsetof(MmsUiCurveSettingsV1, sceneRevision) == 16, "curve settings scene revision");
_Static_assert(offsetof(MmsUiCurveSettingsV1, settingsRevision) == 24, "curve settings revision");
_Static_assert(offsetof(MmsUiCurveSettingsV1, kind) == 32, "curve settings kind");
_Static_assert(offsetof(MmsUiCurveSettingsV1, ownerSlot) == 36, "curve settings slot");
_Static_assert(offsetof(MmsUiCurveSettingsV1, boneIndex) == 40, "curve settings bone");
_Static_assert(offsetof(MmsUiCurveSettingsV1, axisMask) == 44, "curve settings axis mask");
_Static_assert(offsetof(MmsUiCurveSettingsV1, options) == 48, "curve settings options");
_Static_assert(sizeof(MmsUiCurveEditApiV1) == 104, "curve edit table size");
_Static_assert(offsetof(MmsUiCurveEditApiV1, h) == 0, "curve edit header");
_Static_assert(offsetof(MmsUiCurveEditApiV1, context) == 8, "curve edit context");
_Static_assert(offsetof(MmsUiCurveEditApiV1, beginDraft) == 16, "curve draft start slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, updateDraft) == 24, "curve draft preview slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, commitDraft) == 32, "curve draft commit slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, cancelDraft) == 40, "curve draft cancel slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, readDraft) == 48, "curve draft value slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, readResult) == 56, "curve draft outcome slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, readParameters) == 64, "semantic parameter read slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, previewParameter) == 72, "semantic parameter preview slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, applyParameter) == 80, "semantic parameter command slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, readSettings) == 88, "editor settings read slot");
_Static_assert(offsetof(MmsUiCurveEditApiV1, applySettings) == 96, "editor settings command slot");
int main(void) {
    puts("PASS UI catalog, geometry, input, gesture, paint, workspace, timeline, selection and curve C layout and packing contracts");
    return 0;
}
