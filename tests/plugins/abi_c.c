#include <mms/display_names.h>
#include <mms/bone_motion_curve.h>
#include <mms/bone_curve_edit.h>
_Static_assert(sizeof(MmsBoneCurveHandleV1) == 80 && offsetof(MmsBoneCurveHandleV1, bone) == 32 &&
    offsetof(MmsBoneCurveHandleV1, firstFrame) == 56 && offsetof(MmsBoneCurveHandleV1, value) == 72 &&
    sizeof(MmsBoneCurvePreviewV1) == 144 && offsetof(MmsBoneCurvePreviewV1, changed) == 136 &&
    sizeof(MmsBoneCurveEditApiV1) == 32 && offsetof(MmsBoneCurveEditApiV1, preview) == 16,
    "bone curve edit 1.0");
_Static_assert(sizeof(MmsBoneCurveInfoV1) == 64 && offsetof(MmsBoneCurveInfoV1, keyCounts) == 28 &&
    sizeof(MmsBoneCurveKeyV1) == 56 && offsetof(MmsBoneCurveKeyV1, tangent) == 8 &&
    offsetof(MmsBoneCurveKeyV1, value) == 16 && offsetof(MmsBoneCurveKeyV1, outWeight) == 48 &&
    sizeof(MmsBoneCurvePageV1) == 1832 && offsetof(MmsBoneCurvePageV1, axis) == 24 &&
    offsetof(MmsBoneCurvePageV1, keys) == 40, "bone curve sampling layout");
_Static_assert(sizeof(MmsSignedBoneValueAxisV1) == 56 && offsetof(MmsSignedBoneValueAxisV1, outWeight) == 24 &&
    offsetof(MmsSignedBoneValueAxisV1, inSlope) == 48 && sizeof(MmsSignedBoneValuesV1) == 208 &&
    offsetof(MmsSignedBoneValuesV1, bone) == 8 && offsetof(MmsSignedBoneValuesV1, keyIndex) == 24 &&
    offsetof(MmsSignedBoneValuesV1, storedAxes) == 32 && offsetof(MmsSignedBoneValuesV1, axes) == 40,
    "signed bone Value query layout");
_Static_assert(_Generic(((MmsSceneApiV1*)0)->readName,
    MmsResult (MMS_CALL *)(void*, const MmsSceneNameQueryV1*, MmsSceneNameInfoV1*, char*, uint64_t):1, default:0),
    "display names expose the stable scene name signature");
#include <mms/settings.h>
#include <mms/mesh_export.h>
#include <mms/dx9_material.h>
#include <mms/dx9_export_context.h>
_Static_assert(sizeof(MmsDx9ExportContextV1) == 56 && offsetof(MmsDx9ExportContextV1, deviceGeneration) == 8 &&
    offsetof(MmsDx9ExportContextV1, frameSerial) == 16 && offsetof(MmsDx9ExportContextV1, exportSessionId) == 24 &&
    offsetof(MmsDx9ExportContextV1, outputFrame) == 32 && offsetof(MmsDx9ExportContextV1, sampleIndex) == 40 &&
    offsetof(MmsDx9ExportContextV1, exportMode) == 44 && offsetof(MmsDx9ExportContextV1, isExport) == 48 &&
    offsetof(MmsDx9ExportContextV1, reserved) == 52, "DX9 export context");
_Static_assert(sizeof(MmsDx9ExportContextApiV1) == 24 && offsetof(MmsDx9ExportContextApiV1, readCurrent) == 16 &&
    _Generic(((MmsDx9ExportContextApiV1*)0)->readCurrent,
        MmsResult (MMS_CALL *)(void*, MmsDx9ExportContextV1*):1, default:0), "DX9 export context service");
#include <mms/dx12_material.h>
_Static_assert(sizeof(MmsDx12FrameGravityDataV1) == 48 &&
    offsetof(MmsDx12FrameGravityDataV1, gravity) == 16 &&
    offsetof(MmsDx12FrameGravityDataV1, magnitude) == 28 &&
    offsetof(MmsDx12FrameGravityDataV1, direction) == 32 &&
    offsetof(MmsDx12FrameGravityDataV1, noise) == 44, "DX12 live gravity layout");
#include <mms/dx12_depth_transfer.h>
#include <mms/dx12_sampler_defaults.h>
#include <mms/dx12_export_history.h>
#include <mms/dx12_readback.h>
_Static_assert(sizeof(MmsDx12ReadbackCapsV1) == 48 && offsetof(MmsDx12ReadbackCapsV1, maxCopyBytes) == 16, "readback caps");
_Static_assert(sizeof(MmsDx12ReadbackScopeV1) == 32 && offsetof(MmsDx12ReadbackScopeV1, frameSerial) == 24, "readback scope");
_Static_assert(sizeof(MmsDx12BufferReadbackV1) == 48 && offsetof(MmsDx12BufferReadbackV1, sourceOffset) == 24, "readback request");
_Static_assert(sizeof(MmsDx12ReadbackInfoV1) == 64 && offsetof(MmsDx12ReadbackInfoV1, chargedBytes) == 56, "readback status");
_Static_assert(sizeof(MmsDx12ReadbackApiV1) == 72 && offsetof(MmsDx12ReadbackApiV1, currentRecording) == 24 &&
    offsetof(MmsDx12ReadbackApiV1, release) == 64, "readback service");
_Static_assert(sizeof(MmsDx12ExportHistoryV1) == 16 && offsetof(MmsDx12ExportHistoryV1, previewGeneration) == 8, "export history source");
_Static_assert(sizeof(MmsDx12ExportHistoryApiV1) == 24 && offsetof(MmsDx12ExportHistoryApiV1, readPreview) == 16, "export history service");
_Static_assert(sizeof(MmsDx12SamplerSnapshotApiV1) == 24 && offsetof(MmsDx12SamplerSnapshotApiV1, readCurrent) == 16,
    "sampler snapshot callback layout");
_Static_assert(sizeof(MmsDx12SamplerDefaultsApiV1) == 24 && offsetof(MmsDx12SamplerDefaultsApiV1, readDefaults) == 16,
    "sampler defaults callback layout");
_Static_assert(sizeof(MmsDx12SamplerDefaultsV1) == 24 && offsetof(MmsDx12SamplerDefaultsV1, minFilter) == 8 &&
    offsetof(MmsDx12SamplerDefaultsV1, magFilter) == 12 && offsetof(MmsDx12SamplerDefaultsV1, mipFilter) == 16 &&
    offsetof(MmsDx12SamplerDefaultsV1, maxAnisotropy) == 20, "sampler defaults fields");
_Static_assert(sizeof(MmsDx12DepthTransferApiV1) == 24 && offsetof(MmsDx12DepthTransferApiV1, readPolicy) == 16,
    "optional depth transfer service");
_Static_assert(sizeof(MmsDx12DepthTransferV1) == 32 && offsetof(MmsDx12DepthTransferV1, depthExpand) == 8 &&
    offsetof(MmsDx12DepthTransferV1, stencilExpand) == 12 && offsetof(MmsDx12DepthTransferV1, depthResolve) == 16 &&
    offsetof(MmsDx12DepthTransferV1, depthSample) == 20 && offsetof(MmsDx12DepthTransferV1, stencilResolve) == 24 &&
    offsetof(MmsDx12DepthTransferV1, stencilSample) == 28, "depth and stencil transfer fields");
_Static_assert(sizeof(MmsDx12SceneViewV1) == 184 && sizeof(MmsDx12SceneViewExcludeV1) == 8 &&
    offsetof(MmsDx12SceneViewV1, exclude) == 168 &&
    offsetof(MmsDx12ViewportFrameV1, recordSceneView) == offsetof(MmsDx12ViewportFrameV1, queryData) + sizeof(void*),
    "DX12 same-frame view ABI");
_Static_assert(offsetof(MmsDx12ViewportFrameV1, rasterFlags) == offsetof(MmsDx12ViewportFrameV1, reserved2) &&
    MMS_DX12_RASTER_MULTISAMPLE_TARGETS == 1 && MMS_DX12_RASTER_SRGB_RESOLVE == 2 &&
    offsetof(MmsDx12ViewportFrameV1, queryData) == offsetof(MmsDx12ViewportFrameV1, frameDataContext) + sizeof(void*) &&
    offsetof(MmsDx12FrameTemporalDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameShadowDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameRaytracingDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameGBufferDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameTextureStateV1, textureCacheRevision) == 8,
    "DX12 raster capabilities and extensible frame data query layout");
_Static_assert(MMS_DX12_OBJECT_LIGHT == 3 &&
    offsetof(MmsDx12ObjectValueV1, values) == 8 &&
    offsetof(MmsDx12ObjectValueV1, flags) == 72, "DX12 unified object value");
_Static_assert(MMS_DX12_OBJECT_MME_LIGHT_CAPTURE == 6 &&
    offsetof(MmsDx12MmeLightCaptureV1, beginWorld) == sizeof(MmsDx12ObjectValueV1) &&
    offsetof(MmsDx12MmeLightCaptureV1, cameraView) == sizeof(MmsDx12ObjectValueV1) + 64 &&
    offsetof(MmsDx12MmeLightCaptureV1, lightDirection) == sizeof(MmsDx12ObjectValueV1) + 128,
    "DX12 MME light capture layout");
_Static_assert(MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW == 1 &&
    MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW == 2 &&
    sizeof(MmsDx12ViewportMaterialShadowV1) == 4 &&
    sizeof(MmsDx12FrameLayerV1) == 128 &&
    sizeof(MmsDx12FrameLayerListV1) == 2064 &&
    sizeof(MmsDx12ViewportApiV1) == 256 &&
    offsetof(MmsDx12ViewportApiV1, requestMainStencil) == 216 &&
    offsetof(MmsDx12ViewportApiV1, readMaterialShadows) == 224 &&
    offsetof(MmsDx12ViewportApiV1, readSceneSamples) == 232 &&
    offsetof(MmsDx12ViewportApiV1, setLayerProducer) == 240 &&
    offsetof(MmsDx12ViewportApiV1, publishLayer) == 248,
    "DX12 unified viewport service");
_Static_assert(sizeof(MmsDx9MaterialApiV1) == 40 &&
    offsetof(MmsDx9MaterialApiV1, setBackgroundRecorder) == 24 &&
    offsetof(MmsDx9MaterialApiV1, setClearRecorder) == 32, "DX9 unified material service");
_Static_assert(sizeof(MmsDx9BackgroundDrawV1) == 64 &&
    offsetof(MmsDx9BackgroundDrawV1, indexed) == 56, "DX9 background callback payload");
_Static_assert(sizeof(MmsDx9ClearV1) == 48 &&
    offsetof(MmsDx9ClearV1, rectangles) == 16 && offsetof(MmsDx9ClearV1, mainTarget) == 44, "DX9 clear payload");
_Static_assert(sizeof(MmsDx9SceneApiV1) == 64 &&
    offsetof(MmsDx9SceneApiV1, setMaterialNames) == 56, "DX9 unified scene service");
_Static_assert(sizeof(MmsDx9SceneFrameV1) == 248 &&
    offsetof(MmsDx9SceneFrameV1, readMaterialName) == 240, "DX9 unified scene frame payload");
_Static_assert(sizeof(MmsDx12MaterialApiV1) == 32 &&
    offsetof(MmsDx12MaterialApiV1, setSelector) == 16 &&
    offsetof(MmsDx12MaterialApiV1, requestRedraw) == 24, "DX12 unified material service");
_Static_assert(sizeof(MmsDx12SceneTurnContextsV1) == sizeof(MmsDx12ObjectValueV1) + 2 * sizeof(void*) &&
    offsetof(MmsDx12SceneTurnContextsV1, beforeGeometry) == sizeof(MmsDx12ObjectValueV1) &&
    offsetof(MmsDx12SceneTurnContextsV1, afterGeometry) == sizeof(MmsDx12ObjectValueV1) + sizeof(void*),
    "DX12 scene turn callback contexts");
_Static_assert(sizeof(MmsAlembicExportV1) == 80 && offsetof(MmsAlembicExportV1, firstFrame) == 56, "Alembic export request");
_Static_assert(sizeof(MmsMeshExportCallbacksV1) == 32 && offsetof(MmsMeshExportCallbacksV1, frame) == 24, "mesh export callbacks");
_Static_assert(sizeof(MmsMeshExportApiV1) == 104 && offsetof(MmsMeshExportApiV1, writeAlembic) == 24 &&
    offsetof(MmsMeshExportApiV1, submitAlembic) == 32 &&
    offsetof(MmsMeshExportApiV1, submitPhysicsAlembic) == 64 &&
    offsetof(MmsMeshExportApiV1, submitProjectCache) == 72 &&
    offsetof(MmsMeshExportApiV1, submitAccessoryProjectCache) == 88 &&
    offsetof(MmsMeshExportApiV1, preparePlaybackProjectCache) == 96, "unified mesh export 1.0 C table");
_Static_assert(sizeof(MmsSimulatedAlembicExportV1) == 104 && offsetof(MmsSimulatedAlembicExportV1, exportRequest) == 24, "simulated mesh export input");
_Static_assert(sizeof(MmsProjectMeshCacheRequestV1) == 80 && offsetof(MmsProjectMeshCacheRequestV1, maxWorkspaceBytes) == 72, "project mesh cache input");
_Static_assert(sizeof(MmsPlaybackProjectMeshCacheRequestV1) == 64 && offsetof(MmsPlaybackProjectMeshCacheRequestV1, maxWorkspaceBytes) == 56, "playback project cache request layout");
_Static_assert(sizeof(MmsAccessoryProjectMeshCacheRequestV1) == 64 && offsetof(MmsAccessoryProjectMeshCacheRequestV1, maxWorkspaceBytes) == 56, "accessory project cache request");
_Static_assert(sizeof(MmsMeshExportJobInfoV1) == 32 && offsetof(MmsMeshExportJobInfoV1, result) == 24, "mesh export job state");
#include <mms/dx12_postprocess.h>
_Static_assert(sizeof(MmsDx12PostprocessFrameV1) == 272, "DX12 unified postprocess frame");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, commands) == 48, "DX12 postprocess commands");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, exportMode) == 88, "DX12 postprocess export fields");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, depth) == 120, "DX12 postprocess depth");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, view) == 128, "DX12 postprocess view");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, projection) == 192, "DX12 postprocess projection");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, frameDataContext) == 256, "DX12 postprocess frameDataContext");
_Static_assert(offsetof(MmsDx12PostprocessFrameV1, queryData) == 264, "DX12 postprocess queryData");
_Static_assert(sizeof(MmsDx12PostprocessApiV1) == 40 && offsetof(MmsDx12PostprocessApiV1, setPass) == 16 &&
    offsetof(MmsDx12PostprocessApiV1, setPassModes) == 24, "DX12 unified postprocess table");
_Static_assert(sizeof(MmsDx12PostprocessModesV1) == 16, "DX12 postprocess export modes");
_Static_assert(sizeof(MmsSettingsApiV1) == 32, "settings C table size");
_Static_assert(offsetof(MmsSettingsApiV1, context) == 8, "settings C context offset");
_Static_assert(offsetof(MmsSettingsApiV1, read) == 16, "settings C read offset");
_Static_assert(offsetof(MmsSettingsApiV1, compareAndMerge) == 24, "settings C merge offset");
#include <mms/surface.h>
#include <mms/layout_session.h>
_Static_assert(sizeof(MmsUiLayoutSessionApiV1) == 128, "unified layout session C table");
_Static_assert(sizeof(MmsUiLayoutSessionValueV1) == 48, "unified layout session C value");
_Static_assert(sizeof(MmsUiLayoutSessionTargetV1) == 32, "unified layout session C claim");
_Static_assert(sizeof(MmsUiLayoutSessionInfoV1) == 32, "layout session C state");
_Static_assert(offsetof(MmsUiLayoutSessionApiV1, release) == 80, "layout session C release");
_Static_assert(offsetof(MmsUiLayoutSessionApiV1, queryCapabilitiesEx) == 88, "layout session C Ex callbacks");
_Static_assert(offsetof(MmsUiLayoutSessionTargetV1, parent) == 24, "layout session C claim parent");
_Static_assert(offsetof(MmsUiLayoutSessionValueV1, parent) == 40, "layout session C value parent");
#include <mms/refresh.h>
#include <mms/refresh_binding.h>
#include <mms/refresh_state.h>
#include <mms/refresh_dependency.h>
#include <mms/refresh_subscription.h>
#include <mms/property_refresh.h>
#include <mms/render_image.h>
_Static_assert(sizeof(MmsRenderImageCapsV1) == 56, "image capabilities");
_Static_assert(sizeof(MmsRenderImageDescV1) == 40, "image descriptor");
_Static_assert(sizeof(MmsRenderImageInfoV1) == 56, "image info");
_Static_assert(sizeof(MmsRenderImageMapV1) == 40, "image mapping");
_Static_assert(sizeof(MmsRenderImageApiV1) == 72, "image API");
_Static_assert(offsetof(MmsRenderImageDescV1, rowStride) == 32, "image stride offset");
_Static_assert(offsetof(MmsRenderImageApiV1, release) == 64, "image release offset");
_Static_assert(sizeof(MmsUiRefreshSubscriptionCapabilitiesV1) == 32, "subscription capabilities");
_Static_assert(sizeof(MmsUiRefreshSubscriptionDescV1) == 32, "subscription descriptor");
_Static_assert(sizeof(MmsUiRefreshSubscriptionStateV1) == 72, "subscription state");
_Static_assert(sizeof(MmsUiRefreshSubscriptionApiV1) == 64, "unified subscription API");
_Static_assert(offsetof(MmsUiRefreshSubscriptionDescV1, binding) == 8, "subscription binding offset");
_Static_assert(offsetof(MmsUiRefreshSubscriptionStateV1, lastResult) == 56, "subscription result offset");
_Static_assert(offsetof(MmsUiRefreshSubscriptionApiV1, unsubscribe) == 40, "subscription unsubscribe offset");
_Static_assert(offsetof(MmsUiRefreshSubscriptionApiV1, subscribeScoped) == 48, "subscription subscribeScoped offset");
_Static_assert(offsetof(MmsUiRefreshSubscriptionApiV1, queryScoped) == 56, "subscription queryScoped offset");
_Static_assert(sizeof(MmsUiRefreshDependencyCapabilitiesV1) == 24, "dependency capabilities");
_Static_assert(sizeof(MmsUiRefreshDependencyDescV1) == 80, "dependency descriptor");
_Static_assert(sizeof(MmsUiRefreshDependencyApiV1) == 40, "dependency API");
_Static_assert(offsetof(MmsUiRefreshDependencyDescV1, dependent) == 40, "dependency target offset");
_Static_assert(sizeof(MmsUiStateContentV1) == 64, "STATE content");
_Static_assert(sizeof(MmsUiInputStateContentV1) == 80, "INPUT STATE content");
_Static_assert(offsetof(MmsUiInputStateContentV1, content) == 0, "INPUT STATE prefix");
_Static_assert(offsetof(MmsUiInputStateContentV1, enabled) == 64, "INPUT STATE tail");
_Static_assert(sizeof(MmsUiStateContentDescV1) == 64, "STATE provider descriptor");
_Static_assert(sizeof(MmsUiStateContentCapabilitiesV1) == 40, "STATE content capabilities");
_Static_assert(sizeof(MmsUiRefreshStateContentApiV1) == 56, "STATE content API");
_Static_assert(sizeof(MmsUiRefreshBindingApiV1) == 96, "DATA binding API");
_Static_assert(sizeof(MmsUiDataCapabilitiesV1) == 56, "DATA capabilities");
_Static_assert(sizeof(MmsUiDataSourceDescV1) == 40, "DATA source descriptor");
_Static_assert(sizeof(MmsUiDataSourcePublishV1) == 48, "DATA publication");
_Static_assert(sizeof(MmsUiDataSourceStateV1) == 40, "DATA source state");
_Static_assert(sizeof(MmsUiDataPrepareV1) == 88, "DATA prepare input");
_Static_assert(sizeof(MmsUiDataBindingDescV1) == 80, "DATA binding descriptor");
_Static_assert(sizeof(MmsUiDataDisplayV1) == 72, "DATA display lease");
_Static_assert(sizeof(MmsUiDirtyRectV1) == 16, "refresh dirty rectangle");
_Static_assert(sizeof(MmsUiTargetRefV1) == 32, "UI target reference");
_Static_assert(sizeof(MmsUiRefreshCapabilitiesV1) == 40, "refresh capabilities");
_Static_assert(sizeof(MmsUiRefreshTargetV1) == 72, "refresh target");
_Static_assert(sizeof(MmsUiRefreshRequestV1) == 112, "refresh request");
_Static_assert(sizeof(MmsUiRefreshStateV1) == 40, "refresh state");
_Static_assert(sizeof(MmsUiRefreshApiV1) == 64, "refresh API");
#include <mms/edit.h>
#include <mms/layout.h>
#include <mms/events.h>
#include <mms/tasks.h>
#include <mms/ui_style.h>
#include <mms/ui_canvas.h>
#include <mms/animation_time.h>
#include <mms/topology.h>
#include <mms/schema_data.h>
#include <mms/format_provider.h>
#include <mms/dx12_deformer.h>
#include <mms/animation_layers.h>
#include <mms/parameter_tracks.h>
#include <mms/scene.h>
#include <mms/storage.h>
#include <mms/cache.h>
_Static_assert(sizeof(MmsCachePolicyV1) == 16 && offsetof(MmsCachePolicyV1, flags) == 8, "cache policy layout");
_Static_assert(sizeof(MmsCacheApiV1) == 40 && offsetof(MmsCacheApiV1, queryPolicy) == 16 &&
    offsetof(MmsCacheApiV1, getDirectory) == 24 && offsetof(MmsCacheApiV1, touch) == 32, "cache api layout");
#include <mms/recovery.h>
_Static_assert(sizeof(MmsRecoveryApiV1) == 24 && offsetof(MmsRecoveryApiV1, setRefreshCheck) == 16, "recovery");
_Static_assert(sizeof(MmsSerializerV1) == 72 && offsetof(MmsSerializerV1, captureProject) == 56, "unified serializer 1.0");
_Static_assert(sizeof(MmsStorageApiV1) == 32, "storage");
_Static_assert(sizeof(MmsProjectSaveRequestV1) == 40 && offsetof(MmsProjectSaveRequestV1, projectPath) == 24, "project save request");
_Static_assert(sizeof(MmsSceneQueryV1) == 80, "scene query");
_Static_assert(sizeof(MmsSnapshotV1) == 40, "scene snapshot");
_Static_assert(sizeof(MmsSceneApiV1) == 112 &&
    offsetof(MmsSceneApiV1, acquireTextureImage) == 48 &&
    offsetof(MmsSceneApiV1, readEditorFlags) == 56, "unified scene 1.0 service");
_Static_assert(offsetof(MmsSceneApiV1, describeLiveObjects) == 64 &&
    offsetof(MmsSceneApiV1, readLiveObjects) == 72 &&
    offsetof(MmsSceneApiV1, readAccessoryAttachment) == 80 &&
    offsetof(MmsSceneApiV1, readName) == 88 &&
    offsetof(MmsSceneApiV1, readSourcePath) == 96 && offsetof(MmsSceneApiV1, queryRevisions) == 104 &&
    sizeof(MmsSceneRevisionsV1) == 88 && offsetof(MmsSceneRevisionsV1, observedChannels) == 8 &&
    offsetof(MmsSceneRevisionsV1, dirtyChannels) == 16 && offsetof(MmsSceneRevisionsV1, structureRevision) == 24 &&
    offsetof(MmsSceneRevisionsV1, topologyRevision) == 56 && offsetof(MmsSceneRevisionsV1, textureRevision) == 80, "live scene 1.0 methods");
_Static_assert(sizeof(MmsSceneObjectListV1) == 24 && sizeof(MmsSceneLiveObjectV1) == 40 &&
    sizeof(MmsSceneAttachmentV1) == 56, "live scene records");
_Static_assert(sizeof(MmsSceneNameQueryV1) == 64 && offsetof(MmsSceneNameQueryV1, object) == 8 &&
    offsetof(MmsSceneNameQueryV1, expectedElement) == 32 && offsetof(MmsSceneNameQueryV1, kind) == 48 &&
    offsetof(MmsSceneNameQueryV1, index) == 52 && offsetof(MmsSceneNameQueryV1, language) == 56 &&
    offsetof(MmsSceneNameQueryV1, form) == 60, "stable name query layout");
_Static_assert(sizeof(MmsSceneNameInfoV1) == 32 && offsetof(MmsSceneNameInfoV1, element) == 8 &&
    offsetof(MmsSceneNameInfoV1, utf8Bytes) == 24, "stable name info layout");
_Static_assert(sizeof(MmsSceneSourcePathInfoV1) == 16 && offsetof(MmsSceneSourcePathInfoV1, utf8Bytes) == 8,
    "stable source path info layout");
_Static_assert(_Generic(((MmsSceneApiV1*)0)->readSourcePath,
    MmsResult (MMS_CALL *)(void*, MmsObjectRef, MmsSceneSourcePathInfoV1*, char*, uint64_t):1, default:0),
    "stable source path signature");
_Static_assert(sizeof(MmsSceneEditorFlagsV1) == 24 && offsetof(MmsSceneEditorFlagsV1, known) == 8 &&
    offsetof(MmsSceneEditorFlagsV1, enabled) == 16, "scene editor flags");
_Static_assert(sizeof(MmsAccessoryAttachmentEditV1) == 72 &&
    offsetof(MmsAccessoryAttachmentEditV1, child) == 8 &&
    offsetof(MmsAccessoryAttachmentEditV1, parentObject) == 32 &&
    offsetof(MmsAccessoryAttachmentEditV1, parentBone) == 56, "accessory attachment edit layout");
_Static_assert(sizeof(MmsAccessoryAttachmentBatchEditV1) == 32 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, count) == 8 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, reserved) == 12 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, edits) == 16 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, source) == 24, "accessory attachment batch layout");
_Static_assert(sizeof(MmsSceneEditSourceV1) == 24 && offsetof(MmsSceneEditSourceV1, source) == 8 &&
    offsetof(MmsSceneEditSourceV1, kind) == 16 && offsetof(MmsSceneEditSourceV1, flags) == 20,
    "scene edit source layout");
_Static_assert(sizeof(MmsSceneEditApiV1) == 72 &&
    offsetof(MmsSceneEditApiV1, removeAccessory) == 16 &&
    offsetof(MmsSceneEditApiV1, importAccessory) == 24 &&
    offsetof(MmsSceneEditApiV1, removeModel) == 32 &&
    offsetof(MmsSceneEditApiV1, importModel) == 40 &&
    offsetof(MmsSceneEditApiV1, setAccessoryAttachment) == 48 &&
    offsetof(MmsSceneEditApiV1, setAccessoryAttachments) == 56 &&
    offsetof(MmsSceneEditApiV1, readEditSource) == 64, "unified scene edit 1.0 service");
_Static_assert(sizeof(MmsBoneMotionBatchModelV1) == 48 && sizeof(MmsBoneMotionBatchV1) == 32, "bone motion batch layout");
_Static_assert(sizeof(MmsAccessoryMeshSampleQueryV1) == 48 && sizeof(MmsAccessoryMeshFrameInfoV1) == 232 &&
    offsetof(MmsAccessoryMeshFrameInfoV1, placement) == 64, "accessory mesh records");
_Static_assert(sizeof(MmsEditApiV1) == 112 &&
    offsetof(MmsEditApiV1, stageBoneMotionBatch) == 88 &&
    offsetof(MmsEditApiV1, stageSignedBoneMotionBatch) == 96 && offsetof(MmsEditApiV1, stageMotionBatch) == 104, "unified edit 1.0 table");
_Static_assert(sizeof(MmsMotionBatchV1) == 56 && offsetof(MmsMotionBatchV1, bones) == 8 &&
    offsetof(MmsMotionBatchV1, morphs) == 32 && sizeof(MmsMorphMotionBatchModelV1) == 48 &&
    offsetof(MmsMorphMotionBatchModelV1, range) == 8, "mixed native motion batch layout");
_Static_assert(sizeof(MmsObjectV1) == 168, "scene object");
_Static_assert(sizeof(MmsBoneV1) == 336, "scene bone");
_Static_assert(sizeof(MmsHeader) == 8, "header");
_Static_assert(sizeof(MmsId) == 16, "id");
_Static_assert(sizeof(MmsSpan) == 24, "span");
_Static_assert(sizeof(MmsValue) == 40, "value");
_Static_assert(sizeof(MmsCreateInfoV1) == 64, "create info");
_Static_assert(sizeof(MmsEventV1) == 64, "event");
_Static_assert(sizeof(MmsObjectDuplicatedEventV1) == 64, "object duplicated event");
_Static_assert(sizeof(MmsHostV1) == 64, "host");
_Static_assert(sizeof(MmsPluginApiV1) == 48, "entry");
_Static_assert(sizeof(MmsUiSnapshotV1) == 96, "UI snapshot");
_Static_assert(sizeof(MmsUiApiV1) == 160, "UI table");
_Static_assert(sizeof(MmsCommandInfoV1) == 104, "command info");
_Static_assert(sizeof(MmsCommandDescV1) == 128, "command registration");
_Static_assert(sizeof(MmsUiElementV1) == 136, "UI element");
_Static_assert(sizeof(MmsLayoutOpV1) == 88, "layout operation");
_Static_assert(sizeof(MmsUiAnchorV1) == 56, "anchor");
_Static_assert(sizeof(MmsUiMountV1) == 56, "mount");
_Static_assert(sizeof(MmsUiSurfaceDescV1) == 96, "surface factory");
_Static_assert(sizeof(MmsUiSurfaceApiV1) == 48, "surface service");
_Static_assert(sizeof(MmsTransactionParticipantV1) == 72, "participant");
_Static_assert(sizeof(MmsUiLayoutHintsV1) == 96, "layout hints");
_Static_assert(sizeof(MmsUiLayoutItemV1) == 264, "layout item");
_Static_assert(sizeof(MmsEventCapabilitiesV1) == 32, "event capabilities");
_Static_assert(sizeof(MmsEventSubscriptionDescV1) == 40, "event subscription desc");
_Static_assert(sizeof(MmsEventSubscriptionStateV1) == 56, "event subscription state");
_Static_assert(sizeof(MmsEventSubscriptionApiV1) == 48, "event subscription api");
_Static_assert(sizeof(MmsTaskCapabilitiesV1) == 32, "task capabilities");
_Static_assert(sizeof(MmsTaskDescV1) == 64, "task desc");
_Static_assert(sizeof(MmsTaskStateV1) == 40, "task state");
_Static_assert(sizeof(MmsTaskApiV1) == 56, "task api");
_Static_assert(sizeof(MmsUiStyleMetricsV1) == 40, "ui style metrics");
_Static_assert(sizeof(MmsUiPaletteV1) == 48, "ui palette");
_Static_assert(sizeof(MmsUiThemeTokensV1) == 104, "ui theme tokens");
_Static_assert(offsetof(MmsUiThemeTokensV1, themeRevision) == 8 && offsetof(MmsUiThemeTokensV1, palette) == 56, "ui theme tokens offsets");
_Static_assert(sizeof(MmsUiThemeOverrideV1) == 96, "ui theme override");
_Static_assert(offsetof(MmsUiThemeOverrideV1, palette) == 16 && offsetof(MmsUiThemeOverrideV1, radiusSmallDip) == 84, "ui theme override offsets");
_Static_assert(sizeof(MmsUiStyleApiV1) == 72, "ui style api");
_Static_assert(offsetof(MmsUiStyleApiV1, getTheme) == 48 && offsetof(MmsUiStyleApiV1, clearThemeOverride) == 64, "ui style api offsets");
_Static_assert(sizeof(MmsUiCanvasDescV1) == 24, "ui canvas desc");
_Static_assert(sizeof(MmsUiCanvasRectV1) == 16, "ui canvas rect");
_Static_assert(sizeof(MmsUiCanvasPixelsV1) == 40, "ui canvas pixels");
_Static_assert(sizeof(MmsUiCanvasApiV1) == 104, "ui canvas api");
_Static_assert(sizeof(MmsAnimationTimingV1) == 32, "animation timing");
_Static_assert(sizeof(MmsAnimationTimeApiV1) == 56, "animation time api");
_Static_assert(sizeof(MmsTopologyEntryV1) == 56, "topology entry");
_Static_assert(sizeof(MmsTopologyMapInfoV1) == 56, "topology map info");
_Static_assert(sizeof(MmsTopologyApiV1) == 72, "topology api");
_Static_assert(sizeof(MmsSchemaDescV1) == 40, "schema desc");
_Static_assert(sizeof(MmsDataBlockMetaV1) == 88, "data block meta");
_Static_assert(sizeof(MmsSchemaDataApiV1) == 80, "schema data api");
_Static_assert(sizeof(MmsFormatProbeResultV1) == 24, "format probe result");
_Static_assert(sizeof(MmsFormatProviderDescV1) == 104, "format provider desc");
_Static_assert(sizeof(MmsFormatInfoV1) == 80, "format info");
_Static_assert(sizeof(MmsFormatRegistryApiV1) == 64, "format registry api");
_Static_assert(sizeof(MmsComputeCapsV1) == 24, "compute caps");
_Static_assert(sizeof(MmsDeformerEvalInputV1) == 104, "deformer eval input");
_Static_assert(sizeof(MmsDeformerEvalOutputV1) == 32, "deformer eval output");
_Static_assert(sizeof(MmsDx12DeformerRangeV1) == 48, "dx12 deformer range");
_Static_assert(sizeof(MmsDx12DeformerConstantsV1) == 32 &&
    offsetof(MmsDx12DeformerConstantsV1, bytes) == 8 &&
    offsetof(MmsDx12DeformerConstantsV1, reserved) == 12 &&
    offsetof(MmsDx12DeformerConstantsV1, cpu) == 16 &&
    offsetof(MmsDx12DeformerConstantsV1, gpu) == 24, "dx12 deformer constants");
_Static_assert(sizeof(MmsDx12DeformerMaterialRangeV1) == 8 &&
    offsetof(MmsDx12DeformerMaterialRangeV1, indexCount) == 4, "dx12 material interval");
_Static_assert(sizeof(MmsDx12DeformerMaterialsV1) == 40 &&
    offsetof(MmsDx12DeformerMaterialsV1, rangeIndex) == 8 &&
    offsetof(MmsDx12DeformerMaterialsV1, materialCount) == 12 &&
    offsetof(MmsDx12DeformerMaterialsV1, materials) == 16 &&
    offsetof(MmsDx12DeformerMaterialsV1, indices) == 24 &&
    offsetof(MmsDx12DeformerMaterialsV1, topologyRevision) == 32, "dx12 material query");
_Static_assert(sizeof(MmsDx12SkinVertexV1) == 192 && offsetof(MmsDx12SkinVertexV1, type) == 28 &&
    offsetof(MmsDx12SkinVertexV1, weights) == 64 && offsetof(MmsDx12SkinVertexV1, r1) == 112, "skin vertex");
_Static_assert(sizeof(MmsDx12SkinBoneV1) == 208 && offsetof(MmsDx12SkinBoneV1, stretch) == 80 &&
    offsetof(MmsDx12SkinBoneV1, normalMatrix) == 128 && offsetof(MmsDx12SkinBoneV1, flags) == 176, "skin bone");
_Static_assert(sizeof(MmsDx12DeformerSkinningV1) == 80 && offsetof(MmsDx12DeformerSkinningV1, rangeIndex) == 8 &&
    offsetof(MmsDx12DeformerSkinningV1, bones) == 24 && offsetof(MmsDx12DeformerSkinningV1, boneOffset) == 48 &&
    offsetof(MmsDx12DeformerSkinningV1, materialOffset) == 56 &&
    offsetof(MmsDx12DeformerSkinningV1, bindVertexState) == 72, "deformer skin input");
_Static_assert(sizeof(MmsDx12DeformerFrameV1) == 144, "dx12 deformer frame");
_Static_assert(sizeof(MmsDeformerDescV1) == 64, "deformer desc");
_Static_assert(sizeof(MmsComputeDeformerApiV1) == 56, "compute deformer api");
_Static_assert(sizeof(MmsAnimationLayerDescV1) == 72, "animation layer desc");
_Static_assert(sizeof(MmsAnimationLayerInfoV1) == 104, "animation layer info");
_Static_assert(sizeof(MmsAnimationClipDescV1) == 56, "animation clip desc");
_Static_assert(sizeof(MmsAnimationLayerApiV1) == 80, "animation layer api");
_Static_assert(sizeof(MmsParamKeyV1) == 56, "param key");
_Static_assert(sizeof(MmsParamTrackDescV1) == 96, "param track desc");
_Static_assert(sizeof(MmsParameterTrackApiV1) == 64, "parameter track api");
_Static_assert(sizeof(MmsUiLayoutSnapshotV1) == 56, "layout snapshot");
_Static_assert(sizeof(MmsUiLayoutApiV1) == 72, "unified layout service");
_Static_assert(offsetof(MmsHostV1, queryService) == 16, "service offset");
_Static_assert(offsetof(MmsCommandDescV1, context) == 104, "private callbacks offset");
_Static_assert(offsetof(MmsUiElementV1, surfaceId) == 104, "surface offset");
_Static_assert(offsetof(MmsPluginApiV1, create) == 8, "entry offset");
int mms_abi_c_probe(void) { return 0; }
_Static_assert(sizeof(MmsVertexV1) == 128 && offsetof(MmsVertexV1, sourceVertex) == 104, "vertex layout");
_Static_assert(sizeof(MmsTriangleV1) == 32 && sizeof(MmsMeshV1) == 80, "mesh layout");
_Static_assert(sizeof(MmsWeightV1) == 120 && sizeof(MmsBindingV1) == 104, "binding layout");
_Static_assert(sizeof(MmsMaterialV1) == 272 && sizeof(MmsTextureV1) == 64, "material layout");
_Static_assert(sizeof(MmsMorphV1) == 96 && sizeof(MmsRigidV1) == 296 && sizeof(MmsJointV1) == 336 && sizeof(MmsShapeV1) == 136, "definition layout");
_Static_assert(MMS_MORPH_FLIP == 9 && MMS_MORPH_IMPULSE == 10 && sizeof(MmsMorphFlipElementV1) == 24 && offsetof(MmsMorphFlipElementV1, weight) == 16 &&
    sizeof(MmsMorphImpulseElementV1) == 48 && offsetof(MmsMorphImpulseElementV1, local) == 16 &&
    offsetof(MmsMorphImpulseElementV1, velocity) == 24 && offsetof(MmsMorphImpulseElementV1, torque) == 36,
    "PMX 2.1 morph element layout");
_Static_assert(sizeof(MmsMorphGroupElementV1) == 24 && sizeof(MmsMorphVertexElementV1) == 32 && sizeof(MmsMorphBoneElementV1) == 48 && sizeof(MmsMorphUvElementV1) == 32 && sizeof(MmsMorphMaterialElementV1) == 136, "morph element layout");

/* New original-property refresh ABI: x64 pack(8) binary layout. */
_Static_assert(sizeof(MmsUiPropertyRefV1) == 32, "property reference");
_Static_assert(offsetof(MmsUiPropertyRefV1, h) == 0, "property reference header offset");
_Static_assert(offsetof(MmsUiPropertyRefV1, property) == 8, "property reference property offset");
_Static_assert(offsetof(MmsUiPropertyRefV1, registrationGeneration) == 16, "property reference registration offset");
_Static_assert(offsetof(MmsUiPropertyRefV1, projectEpoch) == 24, "property reference epoch offset");
_Static_assert(sizeof(MmsUiPropertyRefreshCapabilitiesV1) == 32, "property refresh capabilities");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, h) == 0, "property refresh capabilities header offset");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, maxSubscriptionsPerPlugin) == 8, "property refresh capabilities count offset");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, supportedKinds) == 12, "property refresh capabilities kinds offset");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, supportedFlags) == 16, "property refresh capabilities flags offset");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, flags) == 20, "property refresh capabilities feature offset");
_Static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, reserved) == 24, "property refresh capabilities reserved offset");
_Static_assert(sizeof(MmsUiPropertyRefreshSubscriptionDescV1) == 88, "property refresh descriptor");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, h) == 0, "property refresh descriptor header offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, target) == 8, "property refresh descriptor target offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, property) == 40, "property refresh descriptor property offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, kinds) == 72, "property refresh descriptor kinds offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, flags) == 76, "property refresh descriptor flags offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, reserved) == 80, "property refresh descriptor reserved offset");
_Static_assert(sizeof(MmsUiPropertyRefreshSubscriptionStateV1) == 120, "property refresh state");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, h) == 0, "property refresh state header offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, subscription) == 8, "property refresh state subscription offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, target) == 16, "property refresh state target offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, property) == 48, "property refresh state property offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, latestSequence) == 80, "property refresh state latest offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, submittedSequence) == 88, "property refresh state submitted offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, completedSequence) == 96, "property refresh state completed offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, lastResult) == 104, "property refresh state result offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, pending) == 108, "property refresh state pending offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, waitingFor) == 112, "property refresh state waiting offset");
_Static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, reserved) == 116, "property refresh state reserved offset");
_Static_assert(sizeof(MmsUiPropertyRefreshApiV1) == 88, "unified property refresh API");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, h) == 0, "property refresh API header offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, context) == 8, "property refresh API context offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, getCapabilities) == 16, "property refresh API getCapabilities offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, getPropertyRef) == 24, "property refresh API getPropertyRef offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, subscribe) == 32, "property refresh API subscribe offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, notify) == 40, "property refresh API notify offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, query) == 48, "property refresh API query offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, unsubscribe) == 56, "property refresh API unsubscribe offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, getScopedCapabilities) == 64, "property refresh API getScopedCapabilities offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, subscribeScoped) == 72, "property refresh API subscribeScoped offset");
_Static_assert(offsetof(MmsUiPropertyRefreshApiV1, queryScoped) == 80, "property refresh API queryScoped offset");

_Static_assert(sizeof(MmsUiRefreshScopedSubscriptionDescV1) == 80, "scoped subscription descriptor");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, binding) == 8, "scoped trigger binding");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, seed) == 16, "scoped seed reference");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, scope) == 48, "scoped scope");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, kinds) == 52, "scoped kinds");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, flags) == 56, "scoped flags");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, reserved) == 60, "scoped reserved");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, reservedTail) == 64, "scoped descriptor tail");
_Static_assert(sizeof(MmsUiRefreshScopedSubscriptionStateV1) == 160, "scoped subscription state");
#define MMS_SCOPED_STATE_PREFIX(field) _Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, field) == offsetof(MmsUiRefreshSubscriptionStateV1, field), "scoped state prefix " #field)
MMS_SCOPED_STATE_PREFIX(h); MMS_SCOPED_STATE_PREFIX(subscription); MMS_SCOPED_STATE_PREFIX(binding);
MMS_SCOPED_STATE_PREFIX(projectEpoch); MMS_SCOPED_STATE_PREFIX(latestRevision); MMS_SCOPED_STATE_PREFIX(submittedRevision);
MMS_SCOPED_STATE_PREFIX(completedRevision); MMS_SCOPED_STATE_PREFIX(lastResult); MMS_SCOPED_STATE_PREFIX(pending); MMS_SCOPED_STATE_PREFIX(reserved);
#undef MMS_SCOPED_STATE_PREFIX
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, seed) == 72, "scoped state seed");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, scope) == 104, "scoped state scope");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, kinds) == 108, "scoped state kinds");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, workGeneration) == 112, "scoped latest work");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, submittedWorkGeneration) == 120, "scoped submitted work");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, completedWorkGeneration) == 128, "scoped completed work");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, submittedDependencyRevision) == 136, "scoped graph revision");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, waitingFor) == 144, "scoped wait reason");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, flags) == 148, "scoped state flags");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, reservedTail) == 152, "scoped state reserved tail");
_Static_assert(_Alignof(MmsUiRefreshScopedSubscriptionDescV1) == 8, "scoped descriptor natural alignment");
_Static_assert(_Alignof(MmsUiRefreshScopedSubscriptionStateV1) == 8, "scoped state natural alignment");
_Static_assert(_Alignof(MmsUiRefreshSubscriptionApiV1) == 8, "subscription API natural alignment");
_Static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, h) == 0, "scoped descriptor header offset");
_Static_assert(MMS_UI_REFRESH_SELF == 1u && MMS_UI_REFRESH_SUBTREE == 2u && MMS_UI_REFRESH_DEPENDENTS == 4u, "refresh scope values");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_GRAPH == 1u, "scoped wait graph bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_TARGET == 2u, "scoped wait target bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_QUEUE_CAPACITY == 4u, "scoped wait queue capacity bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_SOURCE == 8u, "scoped wait source bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_CONSUMER == 16u, "scoped wait consumer bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_BINDING == 32u, "scoped wait binding bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_HOST_WAKE == 64u, "scoped wait host wake bit");
_Static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_DISPLAY_CAPACITY == 128u, "scoped wait display capacity bit");
_Static_assert(MMS_ABI_MAJOR == 1u && MMS_ABI_MINOR == 0u, "ABI 1.0");
_Static_assert(_Generic(((MmsUiRefreshSubscriptionApiV1*)0)->subscribeScoped, MmsResult (MMS_CALL *)(void*, const MmsUiRefreshScopedSubscriptionDescV1*, MmsHandle*): 1, default: 0) == 1, "scoped subscribe exact signature");
_Static_assert(_Generic(((MmsUiRefreshSubscriptionApiV1*)0)->queryScoped, MmsResult (MMS_CALL *)(void*, MmsHandle, MmsUiRefreshScopedSubscriptionStateV1*): 1, default: 0) == 1, "scoped query exact signature");
/* mms.ui.refresh.property 1.1 compile-time ABI: scoped capabilities, descriptor,
   state and API append-only layouts, 8-byte natural alignment, frozen WAIT bits
   and exact callback types. All 1.0 assertions above remain in force. */
_Static_assert(sizeof(MmsUiPropertyRefreshScopedCapabilitiesV1) == 40, "scoped property refresh capabilities");
_Static_assert(_Alignof(MmsUiPropertyRefreshScopedCapabilitiesV1) == 8, "scoped property refresh capabilities alignment");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, supportedScopes) == 32, "scoped property refresh capabilities scopes offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, reservedTail) == 36, "scoped property refresh capabilities tail offset");
#define MMS_PROPERTY_SCOPED_CAPS_PREFIX(field) _Static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, field) == offsetof(MmsUiPropertyRefreshCapabilitiesV1, field), "scoped property refresh capabilities prefix " #field)
MMS_PROPERTY_SCOPED_CAPS_PREFIX(h); MMS_PROPERTY_SCOPED_CAPS_PREFIX(maxSubscriptionsPerPlugin);
MMS_PROPERTY_SCOPED_CAPS_PREFIX(supportedKinds); MMS_PROPERTY_SCOPED_CAPS_PREFIX(supportedFlags);
MMS_PROPERTY_SCOPED_CAPS_PREFIX(flags); MMS_PROPERTY_SCOPED_CAPS_PREFIX(reserved);
#undef MMS_PROPERTY_SCOPED_CAPS_PREFIX
_Static_assert(sizeof(MmsUiPropertyRefreshScopedSubscriptionDescV1) == 96, "scoped property refresh descriptor");
_Static_assert(_Alignof(MmsUiPropertyRefreshScopedSubscriptionDescV1) == 8, "scoped property refresh descriptor alignment");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, h) == 0, "scoped property refresh descriptor header offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, property) == 8, "scoped property refresh descriptor property offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, seed) == 40, "scoped property refresh descriptor seed offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, scope) == 72, "scoped property refresh descriptor scope offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, kinds) == 76, "scoped property refresh descriptor kinds offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, flags) == 80, "scoped property refresh descriptor flags offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, reserved) == 84, "scoped property refresh descriptor reserved offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, reservedTail) == 88, "scoped property refresh descriptor tail offset");
_Static_assert(sizeof(MmsUiPropertyRefreshScopedSubscriptionStateV1) == 176, "scoped property refresh state");
_Static_assert(_Alignof(MmsUiPropertyRefreshScopedSubscriptionStateV1) == 8, "scoped property refresh state alignment");
#define MMS_PROPERTY_SCOPED_STATE_PREFIX(field) _Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, field) == offsetof(MmsUiPropertyRefreshSubscriptionStateV1, field), "scoped property refresh state prefix " #field)
MMS_PROPERTY_SCOPED_STATE_PREFIX(h); MMS_PROPERTY_SCOPED_STATE_PREFIX(subscription);
MMS_PROPERTY_SCOPED_STATE_PREFIX(target); MMS_PROPERTY_SCOPED_STATE_PREFIX(property);
MMS_PROPERTY_SCOPED_STATE_PREFIX(latestSequence); MMS_PROPERTY_SCOPED_STATE_PREFIX(submittedSequence);
MMS_PROPERTY_SCOPED_STATE_PREFIX(completedSequence); MMS_PROPERTY_SCOPED_STATE_PREFIX(lastResult);
MMS_PROPERTY_SCOPED_STATE_PREFIX(pending); MMS_PROPERTY_SCOPED_STATE_PREFIX(waitingFor);
MMS_PROPERTY_SCOPED_STATE_PREFIX(reserved);
#undef MMS_PROPERTY_SCOPED_STATE_PREFIX
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, scope) == 120, "scoped property refresh state scope offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, kinds) == 124, "scoped property refresh state kinds offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, flags) == 128, "scoped property refresh state flags offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, reservedTail0) == 132, "scoped property refresh state reserved tail0 offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, workGeneration) == 136, "scoped property refresh state work generation offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, submittedWorkGeneration) == 144, "scoped property refresh state submitted work generation offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, completedWorkGeneration) == 152, "scoped property refresh state completed work generation offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, submittedDependencyRevision) == 160, "scoped property refresh state dependency revision offset");
_Static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, reservedTail) == 168, "scoped property refresh state tail offset");
_Static_assert(_Alignof(MmsUiPropertyRefreshApiV1) == 8, "property refresh API alignment");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_BINDING == 1u, "property WAIT binding bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_TARGET == 2u, "property WAIT target bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_CAPACITY == 4u, "property WAIT capacity bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_CONSUMER == 8u, "property WAIT consumer bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_HOST_WAKE == 16u, "property WAIT host wake bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_GRAPH == 32u, "property WAIT graph bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_SOURCE == 64u, "property WAIT source bit");
_Static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_DISPLAY_CAPACITY == 128u, "property WAIT display capacity bit");
_Static_assert(_Generic(((MmsUiPropertyRefreshApiV1*)0)->getScopedCapabilities, MmsResult (MMS_CALL *)(void*, MmsUiPropertyRefreshScopedCapabilitiesV1*): 1, default: 0) == 1, "scoped property getScopedCapabilities exact signature");
_Static_assert(_Generic(((MmsUiPropertyRefreshApiV1*)0)->subscribeScoped, MmsResult (MMS_CALL *)(void*, const MmsUiPropertyRefreshScopedSubscriptionDescV1*, MmsHandle*): 1, default: 0) == 1, "scoped property subscribeScoped exact signature");
_Static_assert(_Generic(((MmsUiPropertyRefreshApiV1*)0)->queryScoped, MmsResult (MMS_CALL *)(void*, MmsHandle, MmsUiPropertyRefreshScopedSubscriptionStateV1*): 1, default: 0) == 1, "scoped property queryScoped exact signature");

#include <mms/evaluation.h>
_Static_assert(sizeof(MmsEvaluationCapsV1) == 40, "MmsEvaluationCapsV1 layout");
_Static_assert(sizeof(MmsEvaluationSourceQueryV1) == 48, "MmsEvaluationSourceQueryV1 layout");
_Static_assert(sizeof(MmsEvaluationSourceInfoV1) == 80, "unified MmsEvaluationSourceInfoV1 layout");
_Static_assert(offsetof(MmsEvaluationSourceInfoV1, morphCount) == 64, "source morphCount offset");
_Static_assert(offsetof(MmsEvaluationSourceInfoV1, ikCount) == 72, "source ikCount offset");
_Static_assert(sizeof(MmsEvaluationBoneV1) == 32, "MmsEvaluationBoneV1 layout");
_Static_assert(sizeof(MmsBoneChannelsV1) == 80, "MmsBoneChannelsV1 layout");
_Static_assert(sizeof(MmsEvaluationMorphV1) == 32, "MmsEvaluationMorphV1 layout");
_Static_assert(sizeof(MmsMorphWeightV1) == 16, "MmsMorphWeightV1 layout");
_Static_assert(sizeof(MmsEvaluationIkV1) == 24, "MmsEvaluationIkV1 layout");
_Static_assert(sizeof(MmsEvaluationSelectorV1) == 32, "MmsEvaluationSelectorV1 layout");
_Static_assert(sizeof(MmsDisplayStateV1) == 16, "MmsDisplayStateV1 layout");
_Static_assert(sizeof(MmsIkStateV1) == 16, "MmsIkStateV1 layout");
_Static_assert(sizeof(MmsParentSelectionV1) == 64, "MmsParentSelectionV1 layout");
_Static_assert(sizeof(MmsParentStateV1) == 64, "parent state layout");
_Static_assert(offsetof(MmsParentStateV1, target) == 8 && offsetof(MmsParentStateV1, bone) == 32 &&
    offsetof(MmsParentStateV1, windowStart) == 48 && offsetof(MmsParentStateV1, kind) == 56, "parent state offsets");
_Static_assert(sizeof(MmsEvaluationSceneCapsV1) == 72, "MmsEvaluationSceneCapsV1 layout");
_Static_assert(sizeof(MmsEvaluationSceneQueryV1) == 24, "MmsEvaluationSceneQueryV1 layout");
_Static_assert(sizeof(MmsEvaluationSceneInfoV1) == 40, "MmsEvaluationSceneInfoV1 layout");
_Static_assert(sizeof(MmsEvaluationSceneModelV1) == 48, "MmsEvaluationSceneModelV1 layout");
_Static_assert(sizeof(MmsEvaluationSceneBoneV1) == 32, "MmsEvaluationSceneBoneV1 layout");
_Static_assert(sizeof(MmsEvaluationFrameQueryV1) == 56, "MmsEvaluationFrameQueryV1 layout");
_Static_assert(sizeof(MmsEvaluationFrameInfoV1) == 64, "MmsEvaluationFrameInfoV1 layout");
_Static_assert(sizeof(MmsEvaluationScenePoseV1) == 296, "MmsEvaluationScenePoseV1 layout");
_Static_assert(sizeof(MmsEvaluationApiV1) == 848, "unified MmsEvaluationApiV1 layout");
_Static_assert(offsetof(MmsEvaluationApiV1, context) == 8, "evaluation context offset");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleBone) == 48, "evaluation sampleBone offset");
_Static_assert(offsetof(MmsEvaluationApiV1, createSourceChannels) == 72, "evaluation createSourceChannels offset");
_Static_assert(offsetof(MmsEvaluationApiV1, describeSourceDisplay) == 104, "evaluation describeSourceDisplay offset");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleParentState) == 152, "evaluation sampleParentState offset");
_Static_assert(offsetof(MmsEvaluationApiV1, getSceneCapabilities) == 160, "evaluation getSceneCapabilities offset");
_Static_assert(offsetof(MmsEvaluationApiV1, createCameraMotionSource) == 448, "evaluation createCameraMotionSource offset");
_Static_assert(offsetof(MmsEvaluationApiV1, describeCameraMotion) == 456, "evaluation describeCameraMotion offset");
_Static_assert(offsetof(MmsEvaluationApiV1, readCameraMotionKeys) == 464, "evaluation readCameraMotionKeys offset");
_Static_assert(offsetof(MmsEvaluationApiV1, replaceSignedCameraMotionRange) == 472, "evaluation replaceSignedCameraMotionRange offset");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleCameraMotion) == 480, "evaluation sampleCameraMotion offset");
_Static_assert(offsetof(MmsEvaluationApiV1, createCameraSamplingSource) == 488, "evaluation createCameraSamplingSource offset");
_Static_assert(offsetof(MmsEvaluationApiV1, replaceNegativeCameraMotionCurves) == 496, "evaluation replaceNegativeCameraMotionCurves offset");
_Static_assert(offsetof(MmsEvaluationApiV1, replacePositiveCameraMotionCurves) == 504, "evaluation replacePositiveCameraMotionCurves offset");
_Static_assert(offsetof(MmsEvaluationApiV1, replaceBoneMotionBatch) == 704, "evaluation replaceBoneMotionBatch offset");
_Static_assert(offsetof(MmsEvaluationApiV1, replaceSignedBoneMotionBatch) == 712, "evaluation replaceSignedBoneMotionBatch offset");
_Static_assert(offsetof(MmsEvaluationApiV1, createAccessoryMeshSource) == 720, "evaluation createAccessoryMeshSource offset");
_Static_assert(offsetof(MmsEvaluationApiV1, readAccessoryMeshMaterials) == 760, "evaluation readAccessoryMeshMaterials offset");
_Static_assert(offsetof(MmsEvaluationApiV1, readBonePoses) == 768, "evaluation readBonePoses offset");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleBones) == 776, "evaluation sampleBones offset");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleMorphs) == 784, "evaluation sampleMorphs offset");
_Static_assert(offsetof(MmsEvaluationApiV1, queryData) == 792, "evaluation queryData offset");
_Static_assert(sizeof(MmsSampleTimeV1) == 32 && sizeof(MmsSampleCapsV1) == 48 &&
    sizeof(MmsSampleRequestV1) == 88 && offsetof(MmsSampleRequestV1, times) == 32 &&
    offsetof(MmsSampleRequestV1, channels) == 72, "sample input layout");
_Static_assert(sizeof(MmsSampleJobInfoV1) == 56 && sizeof(MmsSampleResultV1) == 48 &&
    offsetof(MmsSampleResultV1, frame) == 32, "sample output layout");
_Static_assert(offsetof(MmsEvaluationApiV1, sampleCapabilities) == 800 &&
    offsetof(MmsEvaluationApiV1, requestSamples) == 808 &&
    offsetof(MmsEvaluationApiV1, querySamples) == 816 &&
    offsetof(MmsEvaluationApiV1, readSample) == 824 &&
    offsetof(MmsEvaluationApiV1, cancelSamples) == 832 &&
    offsetof(MmsEvaluationApiV1, releaseSamples) == 840, "evaluation samples layout");
_Static_assert(_Generic(((MmsEvaluationApiV1*)0)->sampleBone, MmsResult (MMS_CALL *)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*):1, default:0), "evaluation sample signature");
_Static_assert(_Generic(((MmsEvaluationApiV1*)0)->sampleParent, MmsResult (MMS_CALL *)(void*, MmsHandle, uint32_t, MmsTime, MmsParentSelectionV1*):1, default:0), "parent sample signature");
_Static_assert(_Generic(((MmsEvaluationApiV1*)0)->sampleParentState, MmsResult (MMS_CALL *)(void*, MmsHandle, uint32_t, MmsTime, MmsParentStateV1*):1, default:0), "parent state sample signature");
_Static_assert(_Generic(((MmsEvaluationApiV1*)0)->readBonePose, MmsResult (MMS_CALL *)(void*, MmsHandle, uint32_t, uint32_t, MmsEvaluationScenePoseV1*):1, default:0), "scene pose signature");
#include <mms/physics_simulation.h>
_Static_assert(sizeof(MmsPhysicsSimulationApiV1) == 208, "unified physics simulation 1.0 table");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, destroy) == 80, "fixed-step destroy slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, createFromProject) == 88, "project capture slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, tickFromPoseFrame) == 120, "pose driven slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, readBoneSeed) == 128, "bone seed slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, evaluatePoseFrame) == 136, "evaluate pose slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, readBakedBoneKey) == 144, "bake key slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, getBakeCapabilities) == 152, "bake caps slot");
_Static_assert(offsetof(MmsPhysicsSimulationApiV1, releaseBake) == 200, "release bake last slot");
_Static_assert(sizeof(MmsPhysicsSimulationImpulseV1) == 40, "fixed-step impulse record");
_Static_assert(sizeof(MmsPhysicsSimulationBoneSeedV1) == 104, "bone seed layout");
_Static_assert(sizeof(MmsPhysicsBakeRequestV1) == 56 && sizeof(MmsPhysicsBakeTrackV1) == 56, "bake request and track");
_Static_assert(sizeof(MmsPhysicsBakeJobInfoV1) == 48 && sizeof(MmsPhysicsBakeCapsV1) == 24, "bake status and caps");

#include <mms/dx9_validation_context.h>
_Static_assert(sizeof(MmsDx9ValidationRequestV1) == 24, "DX9 validation request layout");
_Static_assert(sizeof(MmsDx9ValidationContextV1) == 64, "DX9 validation context layout");
_Static_assert(sizeof(MmsDx9ValidationContextApiV1) == 24, "DX9 validation table layout");

#include <mms/ui_workspace.h>
_Static_assert(sizeof(MmsUiDockNodeV1) == 104 && offsetof(MmsUiDockNodeV1, nodeId) == 8 &&
    offsetof(MmsUiDockNodeV1, kind) == 16 && offsetof(MmsUiDockNodeV1, orientation) == 24 &&
    offsetof(MmsUiDockNodeV1, splitRatio) == 32 && offsetof(MmsUiDockNodeV1, activeIndex) == 36 &&
    offsetof(MmsUiDockNodeV1, elementId) == 40, "L2 workspace dock node C11 layout");
_Static_assert(sizeof(MmsUiDockTreeInfoV1) == 24 && offsetof(MmsUiDockTreeInfoV1, treeRevision) == 8 &&
    offsetof(MmsUiDockTreeInfoV1, nodeCount) == 16 && offsetof(MmsUiDockTreeInfoV1, rootNodeId) == 20,
    "L2 workspace dock tree info C11 layout");
_Static_assert(sizeof(MmsUiWorkspaceApiV1) == 200 && offsetof(MmsUiWorkspaceApiV1, queryDockTree) == 160 &&
    offsetof(MmsUiWorkspaceApiV1, setDockTree) == 168 && offsetof(MmsUiWorkspaceApiV1, dockPanel) == 176 &&
    offsetof(MmsUiWorkspaceApiV1, setSplitRatio) == 184 && offsetof(MmsUiWorkspaceApiV1, setActiveTab) == 192,
    "unified workspace 1.0 C11 table");

#include <mms/ui_keymap.h>
_Static_assert(sizeof(MmsUiKeyBindingV1) == 152 && offsetof(MmsUiKeyBindingV1, virtualKey) == 8 &&
    offsetof(MmsUiKeyBindingV1, commandId) == 24 && offsetof(MmsUiKeyBindingV1, scope) == 88,
    "keymap binding C11 layout");
_Static_assert(sizeof(MmsUiKeyResolveResultV1) == 160 && offsetof(MmsUiKeyResolveResultV1, matched) == 8 &&
    offsetof(MmsUiKeyResolveResultV1, keymapRevision) == 24 && offsetof(MmsUiKeyResolveResultV1, commandId) == 32 &&
    offsetof(MmsUiKeyResolveResultV1, scope) == 96, "keymap resolve result C11 layout");
_Static_assert(sizeof(MmsUiKeymapApiV1) == 72 && offsetof(MmsUiKeymapApiV1, registerBinding) == 16 &&
    offsetof(MmsUiKeymapApiV1, unregisterBinding) == 24 && offsetof(MmsUiKeymapApiV1, setActiveScopes) == 32 &&
    offsetof(MmsUiKeymapApiV1, resolveKey) == 40 && offsetof(MmsUiKeymapApiV1, queryBindings) == 48 &&
    offsetof(MmsUiKeymapApiV1, setUserOverride) == 56 && offsetof(MmsUiKeymapApiV1, clearUserOverride) == 64,
    "unified keymap 1.0 C11 table");

#include <mms/ui_shell.h>
_Static_assert(sizeof(MmsUiShellViewportSurfaceV1) == 112 &&
    offsetof(MmsUiShellViewportSurfaceV1, lease) == 8 &&
    offsetof(MmsUiShellViewportSurfaceV1, deviceGeneration) == 16 &&
    offsetof(MmsUiShellViewportSurfaceV1, device) == 40 &&
    offsetof(MmsUiShellViewportSurfaceV1, sharedColorHandle) == 72 &&
    offsetof(MmsUiShellViewportSurfaceV1, width) == 88 &&
    offsetof(MmsUiShellViewportSurfaceV1, flags) == 104,
    "L3 shell DX12 viewport surface C11 layout");
_Static_assert(sizeof(MmsUiShellApiV1) == 120 &&
    offsetof(MmsUiShellApiV1, queryViewportSurfaceCaps) == 96 &&
    offsetof(MmsUiShellApiV1, acquireViewportSurface) == 104 &&
    offsetof(MmsUiShellApiV1, releaseViewportSurface) == 112,
    "unified L3 shell 1.0 C11 table");

#include <mms/ui_overlay.h>
_Static_assert(sizeof(MmsUiOverlayDescV1) == 56 &&
    offsetof(MmsUiOverlayDescV1, mode) == 8 &&
    offsetof(MmsUiOverlayDescV1, restoreContext) == 40 &&
    offsetof(MmsUiOverlayDescV1, onRestoreEditor) == 48,
    "L3 overlay desc C11 layout");
_Static_assert(sizeof(MmsUiOverlayFrameV1) == 40 &&
    offsetof(MmsUiOverlayFrameV1, bgraPremulPixels) == 24 &&
    offsetof(MmsUiOverlayFrameV1, byteSize) == 32,
    "L3 overlay frame C11 layout");
_Static_assert(sizeof(MmsUiOverlayStateV1) == 48 &&
    offsetof(MmsUiOverlayStateV1, frameRevision) == 40,
    "L3 overlay state C11 layout");
_Static_assert(sizeof(MmsUiOverlayApiV1) == 72 &&
    offsetof(MmsUiOverlayApiV1, createOverlay) == 16 &&
    offsetof(MmsUiOverlayApiV1, restoreNormalEditor) == 56 &&
    offsetof(MmsUiOverlayApiV1, queryDesktopPetActive) == 64,
    "unified L3 overlay 1.0 C11 table");

#include <mms/ui_progress.h>
_Static_assert(sizeof(MmsUiProgressDescV1) == 32 &&
    offsetof(MmsUiProgressDescV1, flags) == 8 &&
    offsetof(MmsUiProgressDescV1, titleUtf8) == 16 &&
    offsetof(MmsUiProgressDescV1, initialStageUtf8) == 24,
    "progress desc 1.0 C11 layout");
_Static_assert(sizeof(MmsUiProgressUpdateV1) == 64 &&
    offsetof(MmsUiProgressUpdateV1, progress) == 8 &&
    offsetof(MmsUiProgressUpdateV1, current) == 16 &&
    offsetof(MmsUiProgressUpdateV1, total) == 24 &&
    offsetof(MmsUiProgressUpdateV1, stageTextUtf8) == 32 &&
    offsetof(MmsUiProgressUpdateV1, itemTextUtf8) == 40 &&
    offsetof(MmsUiProgressUpdateV1, subProgress) == 48 &&
    offsetof(MmsUiProgressUpdateV1, weightRatio) == 52 &&
    offsetof(MmsUiProgressUpdateV1, subStageTextUtf8) == 56,
    "progress update 1.0 C11 layout");
_Static_assert(sizeof(MmsUiProgressApiV1) == 48 &&
    offsetof(MmsUiProgressApiV1, begin) == 16 &&
    offsetof(MmsUiProgressApiV1, update) == 24 &&
    offsetof(MmsUiProgressApiV1, end) == 32 &&
    offsetof(MmsUiProgressApiV1, setTopmost) == 40,
    "unified progress 1.0 C11 table");
