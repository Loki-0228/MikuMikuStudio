#include <mms/display_names.h>
#include <mms/bone_motion_curve.h>
#include <mms/bone_curve_edit.h>
#include <type_traits>
static_assert(std::is_trivially_copyable_v<MmsBoneCurveHandleV1> &&
    offsetof(MmsBoneCurveHandleV1, model) == 8 && offsetof(MmsBoneCurveHandleV1, axis) == 48 &&
    offsetof(MmsBoneCurvePreviewV1, last) == 80 &&
    std::is_same_v<decltype(MmsBoneCurveEditApiV1::stage),
        MmsResult(MMS_CALL*)(void*, MmsHandle, MmsHandle, const MmsBoneCurveHandleV1*)>);
static_assert(std::is_trivially_copyable_v<MmsBoneCurvePageV1> &&
    offsetof(MmsBoneCurveInfoV1, bone) == 8 && offsetof(MmsBoneCurveInfoV1, flags) == 24 &&
    offsetof(MmsBoneCurvePageV1, firstKey) == 28 && offsetof(MmsBoneCurvePageV1, totalKeys) == 36 &&
    offsetof(MmsBoneCurveKeyV1, inSlope) == 24 && offsetof(MmsBoneCurveKeyV1, inWeight) == 40);
static_assert(std::is_trivially_copyable_v<MmsSignedBoneValuesV1> &&
    offsetof(MmsSignedBoneValuesV1, frame) == 28 && offsetof(MmsSignedBoneValuesV1, activeAxes) == 36 &&
    offsetof(MmsSignedBoneValueAxisV1, startValue) == 8 && offsetof(MmsSignedBoneValueAxisV1, inWeight) == 40);
static_assert(std::is_same_v<decltype(MmsSceneApiV1::readName),
    MmsResult (MMS_CALL *)(void*, const MmsSceneNameQueryV1*, MmsSceneNameInfoV1*, char*, uint64_t)>);
#include <mms/surface.h>
#include <mms/mesh_export.h>
static_assert(sizeof(MmsMeshExportCapsV1) == 24 && sizeof(MmsMeshExportResultV1) == 16);
static_assert(sizeof(MmsAlembicExportV1) == 80 && offsetof(MmsAlembicExportV1, maxWorkspaceBytes) == 72);
static_assert(sizeof(MmsMeshExportApiV1) == 104 && offsetof(MmsMeshExportApiV1, writeAlembic) == 24 &&
    offsetof(MmsMeshExportApiV1, submitAlembic) == 32 && offsetof(MmsMeshExportApiV1, releaseJob) == 56 &&
    offsetof(MmsMeshExportApiV1, submitPhysicsAlembic) == 64 &&
    offsetof(MmsMeshExportApiV1, submitProjectCache) == 72 &&
    offsetof(MmsMeshExportApiV1, submitAccessoryProjectCache) == 88 &&
    offsetof(MmsMeshExportApiV1, preparePlaybackProjectCache) == 96);
static_assert(sizeof(MmsMeshExportJobInfoV1) == 32);
static_assert(sizeof(MmsSimulatedAlembicExportV1) == 104 && offsetof(MmsSimulatedAlembicExportV1, exportRequest) == 24);
static_assert(sizeof(MmsProjectMeshCacheRequestV1) == 80 && offsetof(MmsProjectMeshCacheRequestV1, maxWorkspaceBytes) == 72);
static_assert(sizeof(MmsPlaybackProjectMeshCacheRequestV1) == 64 && offsetof(MmsPlaybackProjectMeshCacheRequestV1, maxWorkspaceBytes) == 56);
static_assert(sizeof(MmsAccessoryProjectMeshCacheRequestV1) == 64 && offsetof(MmsAccessoryProjectMeshCacheRequestV1, maxWorkspaceBytes) == 56);
#include <mms/physics_simulation.h>
#include <mms/dx12_viewport.h>
#include <mms/dx12_deformer.h>
static_assert(std::is_standard_layout_v<MmsDx12DeformerConstantsV1> &&
    std::is_trivially_copyable_v<MmsDx12DeformerConstantsV1> &&
    std::is_same_v<decltype(MmsDx12DeformerConstantsV1::cpu), void*> &&
    std::is_same_v<decltype(MmsDx12DeformerConstantsV1::gpu), uint64_t> &&
    MMS_DX12_DEFORMER_CONSTANT_BYTES == D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16);
static_assert(std::is_standard_layout_v<MmsDx12DeformerSkinningV1> &&
    std::is_trivially_copyable_v<MmsDx12DeformerSkinningV1> &&
    std::is_same_v<decltype(MmsDx12DeformerSkinningV1::vertices), ID3D12Resource*> &&
    offsetof(MmsDx12DeformerSkinningV1, boneCount) == 52 &&
    offsetof(MmsDx12DeformerSkinningV1, reserved) == 76);
static_assert(std::is_standard_layout_v<MmsDx12DeformerMaterialsV1> &&
    std::is_trivially_copyable_v<MmsDx12DeformerMaterialsV1> &&
    std::is_same_v<decltype(MmsDx12DeformerMaterialsV1::indices), const uint32_t*> &&
    std::is_same_v<decltype(MmsDx12DeformerMaterialsV1::materials), const MmsDx12DeformerMaterialRangeV1*>);
static_assert(offsetof(MmsDx12DeformerFrameV1, queryData) == 136 &&
    offsetof(MmsDx12DeformerMaterialsV1, materialCount) == 12);
static_assert(std::is_standard_layout_v<MmsDx12FrameGravityDataV1> &&
    std::is_trivially_copyable_v<MmsDx12FrameGravityDataV1> && sizeof(MmsDx12FrameGravityDataV1) == 48);
static_assert(MMS_DX12_FRAME_GRAVITY_WORLD == 1 && MMS_DX12_FRAME_GRAVITY_SETTINGS == 2);
#include <mms/dx12_postprocess.h>
#include <mms/dx12_material.h>
#include <mms/dx12_depth_transfer.h>
#include <mms/dx12_sampler_defaults.h>
#include <mms/dx12_export_history.h>
#include <mms/dx12_readback.h>
#include <mms/dx9_material.h>
#include <mms/dx9_export_context.h>
static_assert(std::is_standard_layout_v<MmsDx9ExportContextV1> && std::is_trivially_copyable_v<MmsDx9ExportContextV1>);
static_assert(std::is_same_v<decltype(MmsDx9ExportContextApiV1::readCurrent),
    MmsResult (MMS_CALL *)(void*, MmsDx9ExportContextV1*)>);
static_assert(std::is_standard_layout_v<MmsDx12ReadbackApiV1> && std::is_trivially_copyable_v<MmsDx12ReadbackScopeV1>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::getCapabilities),
    MmsResult (MMS_CALL *)(void*, MmsDx12ReadbackCapsV1*)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::currentRecording),
    MmsResult (MMS_CALL *)(void*, ID3D12GraphicsCommandList*, MmsDx12ReadbackScopeV1*)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::enqueueBuffer),
    MmsResult (MMS_CALL *)(void*, const MmsDx12ReadbackScopeV1*, const MmsDx12BufferReadbackV1*, MmsHandle*)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::query),
    MmsResult (MMS_CALL *)(void*, MmsHandle, MmsDx12ReadbackInfoV1*)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::copyReady),
    MmsResult (MMS_CALL *)(void*, MmsHandle, void*, uint64_t, uint64_t*)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::cancel), MmsResult (MMS_CALL *)(void*, MmsHandle)>);
static_assert(std::is_same_v<decltype(MmsDx12ReadbackApiV1::release), MmsResult (MMS_CALL *)(void*, MmsHandle)>);
static_assert(sizeof(MmsDx12ExportHistoryV1) == 16 && offsetof(MmsDx12ExportHistoryV1, previewGeneration) == 8);
static_assert(sizeof(MmsDx12ExportHistoryApiV1) == 24 && offsetof(MmsDx12ExportHistoryApiV1, readPreview) == 16);
static_assert(std::is_same_v<decltype(MmsDx12ExportHistoryApiV1::readPreview),
    MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, MmsDx12ExportHistoryV1*)>);
static_assert(std::is_same_v<decltype(MmsDx12SamplerSnapshotApiV1::readCurrent),
    MmsResult (MMS_CALL *)(void*, uint32_t, uint32_t, MmsDx12SamplerDefaultsV1*)>);
static_assert(sizeof(MmsDx12SamplerSnapshotApiV1) == 24);
static_assert(std::is_same_v<decltype(MmsDx12SamplerDefaultsApiV1::readDefaults),
    MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, uint32_t, uint32_t, MmsDx12SamplerDefaultsV1*)>);
static_assert(sizeof(MmsDx12SamplerDefaultsApiV1) == 24 && sizeof(MmsDx12SamplerDefaultsV1) == 24);
static_assert(MMS_DX12_SAMPLER_FILTER_NONE == 0 && MMS_DX12_SAMPLER_FILTER_POINT == 1 &&
    MMS_DX12_SAMPLER_FILTER_LINEAR == 2 && MMS_DX12_SAMPLER_FILTER_ANISOTROPIC == 3);
static_assert(sizeof(MmsDx12DepthTransferV1) == 32 && sizeof(MmsDx12DepthTransferApiV1) == 24 &&
    offsetof(MmsDx12DepthTransferApiV1, readPolicy) == 16);
static_assert(std::is_same_v<decltype(MmsDx12DepthTransferApiV1::readPolicy),
    MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, DXGI_FORMAT, DXGI_SAMPLE_DESC, MmsDx12DepthTransferV1*)>);
static_assert(MMS_DX12_DEPTH_TRANSFER_UNKNOWN == 0 && MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE == 1 &&
    MMS_DX12_DEPTH_TRANSFER_KEEP == 2 && MMS_DX12_DEPTH_TRANSFER_UNSUPPORTED == 3 &&
    MMS_DX12_DEPTH_TRANSFER_AVERAGE == 4 && MMS_DX12_DEPTH_TRANSFER_MIN == 5 && MMS_DX12_DEPTH_TRANSFER_MAX == 6);
static_assert(std::is_same_v<decltype(MmsDx12ViewportFrameV1::recordSceneView),
    MmsResult (MMS_CALL *)(void*, const MmsDx12SceneViewV1*, MmsDx12FrameLayerV1*)>);
static_assert(offsetof(MmsDx12ViewportFrameV1, rasterFlags) == offsetof(MmsDx12ViewportFrameV1, reserved2) &&
    sizeof(MmsDx12ViewportFrameV1::rasterFlags) == sizeof(uint32_t) &&
    MMS_DX12_RASTER_MULTISAMPLE_TARGETS == 1 && MMS_DX12_RASTER_SRGB_RESOLVE == 2 &&
    MMS_DX12_RASTER_GPU_DEPTH_CLEAR == 4 && MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE == 6 &&
    offsetof(MmsDx12ViewportFrameV1, queryData) == offsetof(MmsDx12ViewportFrameV1, frameDataContext) + sizeof(void*) &&
    std::is_same_v<decltype(MmsDx12ViewportFrameV1::queryData), MmsDx12QueryFrameDataV1> &&
    offsetof(MmsDx12FrameTemporalDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameShadowDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameRaytracingDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameGBufferDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameTextureStateV1, textureCacheRevision) == 8);
static_assert(sizeof(MmsDx9MaterialApiV1) == 40 &&
    offsetof(MmsDx9MaterialApiV1, setBackgroundRecorder) == 24 &&
    offsetof(MmsDx9MaterialApiV1, setClearRecorder) == 32);
static_assert(sizeof(MmsDx9BackgroundDrawV1) == 64 && offsetof(MmsDx9BackgroundDrawV1, indexed) == 56);
static_assert(sizeof(MmsDx9ClearV1) == 48 && offsetof(MmsDx9ClearV1, rectangles) == 16 &&
    offsetof(MmsDx9ClearV1, mainTarget) == 44);
static_assert(std::is_same_v<MmsDx9ClearRecordV1, MmsResult (MMS_CALL *)(void*, const MmsDx9ClearV1*)>);
static_assert(sizeof(MmsDx9SceneApiV1) == 64 &&
    offsetof(MmsDx9SceneApiV1, setMaterialNames) == 56);
static_assert(sizeof(MmsDx9SceneFrameV1) == 248 &&
    offsetof(MmsDx9SceneFrameV1, readMaterialName) == 240);
static_assert(std::is_same_v<decltype(MmsDx9MaterialApiV1::setBackgroundRecorder),
    MmsResult (MMS_CALL *)(void*, MmsDx9BackgroundRecordV1, void*)>);
static_assert(sizeof(MmsDx12MaterialApiV1) == 32 &&
    offsetof(MmsDx12MaterialApiV1, setSelector) == 16 &&
    offsetof(MmsDx12MaterialApiV1, requestRedraw) == 24);
static_assert(std::is_same_v<MmsDx12GeometrySubmitExtendedV1, decltype(MmsDx12GeometryGpuUniformsV1::submit)>);
static_assert(sizeof(MmsDx12ViewportMaterialShadowV1) == 4 &&
    MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW == 1 && MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW == 2);
static_assert(sizeof(MmsDx12FrameLayerV1) == 128 &&
    sizeof(MmsDx12FrameLayerListV1) == 2064 &&
    sizeof(MmsDx12ViewportApiV1) == 256 &&
    offsetof(MmsDx12ViewportApiV1, readDrawMaterialCounts) == 208 &&
    offsetof(MmsDx12ViewportApiV1, requestMainStencil) == 216 &&
    offsetof(MmsDx12ViewportApiV1, readMaterialShadows) == 224 &&
    offsetof(MmsDx12ViewportApiV1, readSceneSamples) == 232 &&
    offsetof(MmsDx12ViewportApiV1, setLayerProducer) == 240 &&
    offsetof(MmsDx12ViewportApiV1, publishLayer) == 248 &&
    std::is_same_v<decltype(MmsDx12ViewportApiV1::readMaterialShadows),
        MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*)> &&
    std::is_same_v<decltype(MmsDx12ViewportApiV1::readSceneSamples),
        MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, DXGI_SAMPLE_DESC*)> &&
    std::is_same_v<decltype(MmsDx12ViewportApiV1::setLayerProducer),
        MmsResult (MMS_CALL *)(void*, int32_t, MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void*)> &&
    std::is_same_v<decltype(MmsDx12ViewportApiV1::publishLayer),
        MmsResult (MMS_CALL *)(void*, const MmsDx12ViewportFrameV1*, const MmsDx12FrameLayerV1*)>);
static_assert(sizeof(MmsPhysicsSimulationCapsV1) == 40 && sizeof(MmsPhysicsSimulationConfigV1) == 40);
static_assert(sizeof(MmsPhysicsSimulationDriveV1) == 104 && offsetof(MmsPhysicsSimulationDriveV1, world) == 40);
static_assert(sizeof(MmsPhysicsSimulationImpulseV1) == 40 && offsetof(MmsPhysicsSimulationImpulseV1, weight) == 12);
static_assert(sizeof(MmsPhysicsSimulationTickV1) == 32 && sizeof(MmsPhysicsSimulationStateV1) == 24);
static_assert(sizeof(MmsPhysicsSimulationApiV1) == 208 &&
    offsetof(MmsPhysicsSimulationApiV1, destroy) == 80 &&
    offsetof(MmsPhysicsSimulationApiV1, createFromProject) == 88 &&
    offsetof(MmsPhysicsSimulationApiV1, tickFromFrame) == 112 &&
    offsetof(MmsPhysicsSimulationApiV1, tickFromPoseFrame) == 120 &&
    offsetof(MmsPhysicsSimulationApiV1, readBoneSeed) == 128 &&
    offsetof(MmsPhysicsSimulationApiV1, evaluatePoseFrame) == 136 &&
    offsetof(MmsPhysicsSimulationApiV1, readBakedBoneKey) == 144 &&
    offsetof(MmsPhysicsSimulationApiV1, getBakeCapabilities) == 152 &&
    offsetof(MmsPhysicsSimulationApiV1, releaseBake) == 200);
static_assert(sizeof(MmsPhysicsSimulationProjectV1) == 32 && sizeof(MmsPhysicsSimulationBindingV1) == 48);
static_assert(offsetof(MmsPhysicsSimulationBindingV1, bodyId) == 32 && offsetof(MmsPhysicsSimulationBindingV1, rigidIndex) == 40);
static_assert(sizeof(MmsPhysicsSimulationBoneSeedV1) == 104 && offsetof(MmsPhysicsSimulationBoneSeedV1, world) == 40);
static_assert(sizeof(MmsPhysicsBakeRequestV1) == 56 && sizeof(MmsPhysicsBakeTrackV1) == 56 &&
    sizeof(MmsPhysicsBakeJobInfoV1) == 48 && sizeof(MmsPhysicsBakeCapsV1) == 24);
static_assert(std::is_standard_layout_v<MmsPhysicsSimulationApiV1> && std::is_trivially_copyable_v<MmsPhysicsSimulationApiV1>);
static_assert(sizeof(MmsDx12PostprocessFrameV1) == 272 && offsetof(MmsDx12PostprocessFrameV1, commands) == 48 &&
    offsetof(MmsDx12PostprocessFrameV1, exportMode) == 88 && offsetof(MmsDx12PostprocessFrameV1, depth) == 120 &&
    offsetof(MmsDx12PostprocessFrameV1, view) == 128 && offsetof(MmsDx12PostprocessFrameV1, projection) == 192 &&
    offsetof(MmsDx12PostprocessFrameV1, frameDataContext) == 256 && offsetof(MmsDx12PostprocessFrameV1, queryData) == 264);
static_assert(sizeof(MmsDx12PostprocessApiV1) == 40 && offsetof(MmsDx12PostprocessApiV1, setPass) == 16 &&
    offsetof(MmsDx12PostprocessApiV1, setPassModes) == 24);
static_assert(sizeof(MmsDx12PostprocessModesV1) == 16);
static_assert(std::is_standard_layout_v<MmsDx12PostprocessFrameV1> && std::is_trivially_copyable_v<MmsDx12PostprocessFrameV1>);
static_assert(offsetof(MmsDx12SceneTurnContextsV1, base) == 0);
static_assert(offsetof(MmsDx12SceneTurnContextsV1, beforeGeometry) == sizeof(MmsDx12ObjectValueV1));
static_assert(offsetof(MmsDx12SceneTurnContextsV1, afterGeometry) == sizeof(MmsDx12ObjectValueV1) + sizeof(void*));
static_assert(sizeof(MmsDx12SceneTurnContextsV1) == sizeof(MmsDx12ObjectValueV1) + 2 * sizeof(void*));
#include <mms/refresh.h>
#include <mms/refresh_binding.h>
#include <mms/refresh_state.h>
#include <mms/refresh_dependency.h>
#include <mms/refresh_subscription.h>
#include <mms/property_refresh.h>
#include <mms/render_image.h>
static_assert(sizeof(MmsRenderImageCapsV1) == 56, "image capabilities");
static_assert(sizeof(MmsRenderImageDescV1) == 40, "image descriptor");
static_assert(sizeof(MmsRenderImageInfoV1) == 56, "image info");
static_assert(sizeof(MmsRenderImageMapV1) == 40, "image mapping");
static_assert(sizeof(MmsRenderImageApiV1) == 72, "image API");
static_assert(offsetof(MmsRenderImageMapV1, pixels) == 16, "image pixels offset");
static_assert(offsetof(MmsRenderImageApiV1, createCpu) == 24, "image creation offset");
static_assert(std::is_standard_layout<MmsRenderImageApiV1>::value && std::is_trivially_copyable<MmsRenderImageApiV1>::value, "image API POD");
static_assert(std::is_same<decltype(((MmsRenderImageApiV1*)nullptr)->createCpu), MmsResult (MMS_CALL *)(void*, const MmsRenderImageDescV1*, MmsBytes, MmsHandle*)>::value, "image create signature");
static_assert(offsetof(MmsUiRefreshSubscriptionDescV1, binding) == 8, "subscription binding offset");
static_assert(offsetof(MmsUiRefreshSubscriptionStateV1, lastResult) == 56, "subscription result offset");
static_assert(offsetof(MmsUiRefreshSubscriptionApiV1, unsubscribe) == 40, "subscription unsubscribe offset");
static_assert(std::is_standard_layout<MmsUiRefreshSubscriptionApiV1>::value, "subscription standard layout");
static_assert(offsetof(MmsUiRefreshDependencyDescV1, upstream) == 8, "dependency source offset");
static_assert(offsetof(MmsUiRefreshDependencyDescV1, dependent) == 40, "dependency target offset");
static_assert(offsetof(MmsUiRefreshDependencyApiV1, unregisterDependency) == 32, "dependency unregister offset");
static_assert(std::is_standard_layout<MmsUiRefreshDependencyApiV1>::value, "dependency standard layout");
static_assert(offsetof(MmsUiStateContentDescV1, prepare) == 48, "STATE callback offset");
static_assert(offsetof(MmsUiRefreshStateContentApiV1, writePrepared) == 48, "STATE write offset");
static_assert(std::is_standard_layout<MmsUiRefreshStateContentApiV1>::value, "STATE standard layout");
static_assert(offsetof(MmsUiDataBindingDescV1, prepare) == 56, "DATA callback offset");
static_assert(offsetof(MmsUiDataDisplayV1, bytes) == 56, "DATA bytes offset");
static_assert(std::is_standard_layout<MmsUiRefreshBindingApiV1>::value, "DATA standard layout");
#include <mms/edit.h>
#include <mms/layout.h>
#include <mms/layout_session.h>
static_assert(offsetof(MmsUiLayoutSessionApiV1, queryCapabilities) == 16, "session capabilities offset");
static_assert(offsetof(MmsUiLayoutSessionApiV1, release) == 80, "session release offset");
static_assert(offsetof(MmsUiLayoutSessionApiV1, queryCapabilitiesEx) == 88, "session Ex functions");
static_assert(offsetof(MmsUiLayoutSessionApiV1, queryClaimEx) == 120, "session final function");
static_assert(offsetof(MmsUiLayoutSessionValueV1, width) == 24, "session dimensions offset");
static_assert(offsetof(MmsUiLayoutSessionValueV1, parent) == 40, "session value parent");
static_assert(offsetof(MmsUiLayoutSessionTargetV1, parent) == 24, "session claim parent");
static_assert(offsetof(MmsUiLayoutSessionInfoV1, revision) == 8, "session revision offset");
static_assert(std::is_standard_layout<MmsUiLayoutSessionApiV1>::value, "session standard layout");
#include <mms/scene.h>
#include <mms/storage.h>
static_assert(sizeof(MmsSceneQueryV1) == 80 && sizeof(MmsSnapshotV1) == 40 && sizeof(MmsSceneApiV1) == 112 &&
    offsetof(MmsSceneApiV1, acquireTextureImage) == 48 && offsetof(MmsSceneApiV1, readEditorFlags) == 56 &&
    offsetof(MmsSceneApiV1, describeLiveObjects) == 64 && offsetof(MmsSceneApiV1, readLiveObjects) == 72 &&
    offsetof(MmsSceneApiV1, readAccessoryAttachment) == 80 && offsetof(MmsSceneApiV1, readName) == 88 &&
    offsetof(MmsSceneApiV1, readSourcePath) == 96 && offsetof(MmsSceneApiV1, queryRevisions) == 104 &&
    sizeof(MmsSceneRevisionsV1) == 88 && offsetof(MmsSceneRevisionsV1, observedChannels) == 8 &&
    offsetof(MmsSceneRevisionsV1, dirtyChannels) == 16 && offsetof(MmsSceneRevisionsV1, structureRevision) == 24 &&
    offsetof(MmsSceneRevisionsV1, topologyRevision) == 56 && offsetof(MmsSceneRevisionsV1, textureRevision) == 80,
    "unified scene 1.0 layout");
static_assert(sizeof(MmsSceneEditorFlagsV1) == 24 && offsetof(MmsSceneEditorFlagsV1, known) == 8 &&
    offsetof(MmsSceneEditorFlagsV1, enabled) == 16);
static_assert(sizeof(MmsSceneObjectListV1) == 24 && offsetof(MmsSceneObjectListV1, models) == 16 &&
    offsetof(MmsSceneObjectListV1, accessories) == 20, "live object list layout");
static_assert(sizeof(MmsSceneLiveObjectV1) == 40 && offsetof(MmsSceneLiveObjectV1, object) == 8 &&
    offsetof(MmsSceneLiveObjectV1, kind) == 32 && offsetof(MmsSceneLiveObjectV1, boneCount) == 36,
    "live scene object layout");
static_assert(sizeof(MmsSceneAttachmentV1) == 56 && offsetof(MmsSceneAttachmentV1, parentObject) == 8 &&
    offsetof(MmsSceneAttachmentV1, parentBone) == 32 && offsetof(MmsSceneAttachmentV1, parentBoneIndex) == 48 &&
    offsetof(MmsSceneAttachmentV1, reserved) == 52, "live attachment layout");
static_assert(sizeof(MmsSceneNameQueryV1) == 64 && offsetof(MmsSceneNameQueryV1, object) == 8 &&
    offsetof(MmsSceneNameQueryV1, expectedElement) == 32 && offsetof(MmsSceneNameQueryV1, kind) == 48 &&
    offsetof(MmsSceneNameQueryV1, index) == 52 && offsetof(MmsSceneNameQueryV1, language) == 56 &&
    offsetof(MmsSceneNameQueryV1, form) == 60, "stable name query layout");
static_assert(sizeof(MmsSceneNameInfoV1) == 32 && offsetof(MmsSceneNameInfoV1, element) == 8 &&
    offsetof(MmsSceneNameInfoV1, utf8Bytes) == 24, "stable name info layout");
static_assert(sizeof(MmsSceneSourcePathInfoV1) == 16 && offsetof(MmsSceneSourcePathInfoV1, utf8Bytes) == 8,
    "stable source path info layout");
static_assert(std::is_same_v<decltype(MmsSceneApiV1::readSourcePath),
    MmsResult (MMS_CALL *)(void*, MmsObjectRef, MmsSceneSourcePathInfoV1*, char*, uint64_t)>,
    "stable source path signature");
static_assert(sizeof(MmsAccessoryAttachmentEditV1) == 72 && offsetof(MmsAccessoryAttachmentEditV1, child) == 8 &&
    offsetof(MmsAccessoryAttachmentEditV1, parentObject) == 32 &&
    offsetof(MmsAccessoryAttachmentEditV1, parentBone) == 56, "accessory attachment edit layout");
static_assert(sizeof(MmsAccessoryAttachmentBatchEditV1) == 32 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, count) == 8 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, reserved) == 12 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, edits) == 16 &&
    offsetof(MmsAccessoryAttachmentBatchEditV1, source) == 24, "accessory attachment batch layout");
static_assert(sizeof(MmsSceneEditSourceV1) == 24 && offsetof(MmsSceneEditSourceV1, source) == 8 &&
    offsetof(MmsSceneEditSourceV1, kind) == 16 && offsetof(MmsSceneEditSourceV1, flags) == 20,
    "scene edit source layout");
static_assert(sizeof(MmsSceneEditApiV1) == 72 && offsetof(MmsSceneEditApiV1, removeAccessory) == 16 &&
    offsetof(MmsSceneEditApiV1, importAccessory) == 24 && offsetof(MmsSceneEditApiV1, removeModel) == 32 &&
    offsetof(MmsSceneEditApiV1, importModel) == 40 && offsetof(MmsSceneEditApiV1, setAccessoryAttachment) == 48 &&
    offsetof(MmsSceneEditApiV1, setAccessoryAttachments) == 56 && offsetof(MmsSceneEditApiV1, readEditSource) == 64,
    "unified scene edit 1.0 layout");
static_assert(sizeof(MmsAccessoryMeshSampleQueryV1) == 48 && sizeof(MmsAccessoryMeshFrameInfoV1) == 232 &&
    offsetof(MmsAccessoryMeshFrameInfoV1, placement) == 64);
static_assert(sizeof(MmsEditApiV1) == 112 && offsetof(MmsEditApiV1, stageBoneMotionBatch) == 88 &&
    offsetof(MmsEditApiV1, stageSignedBoneMotionBatch) == 96 && offsetof(MmsEditApiV1, stageMotionBatch) == 104, "unified edit 1.0 layout");
static_assert(sizeof(MmsMotionBatchV1) == 56 && offsetof(MmsMotionBatchV1, bones) == 8 &&
    offsetof(MmsMotionBatchV1, morphs) == 32 && sizeof(MmsMorphMotionBatchModelV1) == 48 &&
    offsetof(MmsMorphMotionBatchModelV1, range) == 8, "mixed native motion batch layout");
static_assert(offsetof(MmsObjectV1, world) == 72 && sizeof(MmsObjectV1) == 168, "scene object layout");
static_assert(offsetof(MmsBoneV1, local) == 72 && sizeof(MmsBoneV1) == 336, "scene bone layout");
static_assert(sizeof(MmsVertexV1) == 128 && offsetof(MmsVertexV1, sourceVertex) == 104, "vertex layout");
static_assert(sizeof(MmsTriangleV1) == 32 && sizeof(MmsMeshV1) == 80, "mesh layout");
static_assert(sizeof(MmsWeightV1) == 120 && sizeof(MmsBindingV1) == 104, "binding layout");
static_assert(sizeof(MmsMaterialV1) == 272 && sizeof(MmsTextureV1) == 64, "material layout");
static_assert(sizeof(MmsMorphV1) == 96 && sizeof(MmsRigidV1) == 296 && sizeof(MmsJointV1) == 336 && sizeof(MmsShapeV1) == 136, "definition layout");
static_assert(MMS_MORPH_FLIP == 9 && MMS_MORPH_IMPULSE == 10 && sizeof(MmsMorphFlipElementV1) == 24 && offsetof(MmsMorphFlipElementV1, weight) == 16 &&
    sizeof(MmsMorphImpulseElementV1) == 48 && offsetof(MmsMorphImpulseElementV1, local) == 16 &&
    offsetof(MmsMorphImpulseElementV1, velocity) == 24 && offsetof(MmsMorphImpulseElementV1, torque) == 36,
    "PMX 2.1 morph element layout");
static_assert(sizeof(MmsMorphGroupElementV1) == 24 && sizeof(MmsMorphVertexElementV1) == 32 && sizeof(MmsMorphBoneElementV1) == 48 && sizeof(MmsMorphUvElementV1) == 32 && sizeof(MmsMorphMaterialElementV1) == 136, "morph element layout");
#include <type_traits>
static_assert(std::is_standard_layout<MmsPluginApiV1>::value, "standard layout");
static_assert(std::is_trivially_copyable<MmsUiApiV1>::value, "copyable ABI");
static_assert(offsetof(MmsHostV1, queryService) == 16, "service offset");
static_assert(offsetof(MmsCommandDescV1, context) == 104, "private callbacks offset");
static_assert(offsetof(MmsUiElementV1, surfaceId) == 104, "surface offset");
int mms_abi_cpp_probe() { return 0; }

/* Property refresh ABI: x64 pack(8) binary layout. */
static_assert(sizeof(MmsUiPropertyRefV1) == 32, "property reference");
static_assert(offsetof(MmsUiPropertyRefV1, h) == 0, "property reference header offset");
static_assert(offsetof(MmsUiPropertyRefV1, property) == 8, "property reference property offset");
static_assert(offsetof(MmsUiPropertyRefV1, registrationGeneration) == 16, "property reference registration offset");
static_assert(offsetof(MmsUiPropertyRefV1, projectEpoch) == 24, "property reference epoch offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefV1>::value, "property reference standard layout");
static_assert(std::is_trivially_copyable<MmsUiPropertyRefV1>::value, "property reference copyable ABI");
static_assert(sizeof(MmsUiPropertyRefreshCapabilitiesV1) == 32, "property refresh capabilities");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, h) == 0, "property refresh capabilities header offset");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, maxSubscriptionsPerPlugin) == 8, "property refresh capabilities count offset");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, supportedKinds) == 12, "property refresh capabilities kinds offset");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, supportedFlags) == 16, "property refresh capabilities flags offset");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, flags) == 20, "property refresh capabilities feature offset");
static_assert(offsetof(MmsUiPropertyRefreshCapabilitiesV1, reserved) == 24, "property refresh capabilities reserved offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshCapabilitiesV1>::value, "property refresh capabilities standard layout");
static_assert(std::is_trivially_copyable<MmsUiPropertyRefreshCapabilitiesV1>::value, "property refresh capabilities copyable ABI");
static_assert(sizeof(MmsUiPropertyRefreshSubscriptionDescV1) == 88, "property refresh descriptor");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, h) == 0, "property refresh descriptor header offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, target) == 8, "property refresh descriptor target offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, property) == 40, "property refresh descriptor property offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, kinds) == 72, "property refresh descriptor kinds offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, flags) == 76, "property refresh descriptor flags offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionDescV1, reserved) == 80, "property refresh descriptor reserved offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshSubscriptionDescV1>::value, "property refresh descriptor standard layout");
static_assert(std::is_trivially_copyable<MmsUiPropertyRefreshSubscriptionDescV1>::value, "property refresh descriptor copyable ABI");
static_assert(sizeof(MmsUiPropertyRefreshSubscriptionStateV1) == 120, "property refresh state");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, h) == 0, "property refresh state header offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, subscription) == 8, "property refresh state subscription offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, target) == 16, "property refresh state target offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, property) == 48, "property refresh state property offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, latestSequence) == 80, "property refresh state latest offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, submittedSequence) == 88, "property refresh state submitted offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, completedSequence) == 96, "property refresh state completed offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, lastResult) == 104, "property refresh state result offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, pending) == 108, "property refresh state pending offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, waitingFor) == 112, "property refresh state waiting offset");
static_assert(offsetof(MmsUiPropertyRefreshSubscriptionStateV1, reserved) == 116, "property refresh state reserved offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshSubscriptionStateV1>::value, "property refresh state standard layout");
static_assert(std::is_trivially_copyable<MmsUiPropertyRefreshSubscriptionStateV1>::value, "property refresh state copyable ABI");
static_assert(sizeof(MmsUiPropertyRefreshApiV1) == 88, "unified property refresh API");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, h) == 0, "property refresh API header offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, context) == 8, "property refresh API context offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, getCapabilities) == 16, "property refresh API getCapabilities offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, getPropertyRef) == 24, "property refresh API getPropertyRef offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, subscribe) == 32, "property refresh API subscribe offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, notify) == 40, "property refresh API notify offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, query) == 48, "property refresh API query offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, unsubscribe) == 56, "property refresh API unsubscribe offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, getScopedCapabilities) == 64, "property refresh API getScopedCapabilities offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, subscribeScoped) == 72, "property refresh API subscribeScoped offset");
static_assert(offsetof(MmsUiPropertyRefreshApiV1, queryScoped) == 80, "property refresh API queryScoped offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshApiV1>::value, "property refresh API standard layout");
static_assert(std::is_trivially_copyable<MmsUiPropertyRefreshApiV1>::value, "property refresh API copyable ABI");

static_assert(sizeof(MmsUiRefreshScopedSubscriptionDescV1) == 80, "scoped subscription descriptor");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, binding) == 8 && offsetof(MmsUiRefreshScopedSubscriptionDescV1, seed) == 16, "scoped trigger and seed identity");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, scope) == 48 && offsetof(MmsUiRefreshScopedSubscriptionDescV1, kinds) == 52, "scoped request fields");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, flags) == 56 && offsetof(MmsUiRefreshScopedSubscriptionDescV1, reserved) == 60 && offsetof(MmsUiRefreshScopedSubscriptionDescV1, reservedTail) == 64, "scoped request reserved fields");
static_assert(sizeof(MmsUiRefreshScopedSubscriptionStateV1) == 160 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, seed) == sizeof(MmsUiRefreshSubscriptionStateV1), "scoped state append");
#define MMS_SCOPED_STATE_PREFIX(field) static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, field) == offsetof(MmsUiRefreshSubscriptionStateV1, field), "scoped state prefix " #field)
MMS_SCOPED_STATE_PREFIX(h); MMS_SCOPED_STATE_PREFIX(subscription); MMS_SCOPED_STATE_PREFIX(binding);
MMS_SCOPED_STATE_PREFIX(projectEpoch); MMS_SCOPED_STATE_PREFIX(latestRevision); MMS_SCOPED_STATE_PREFIX(submittedRevision);
MMS_SCOPED_STATE_PREFIX(completedRevision); MMS_SCOPED_STATE_PREFIX(lastResult); MMS_SCOPED_STATE_PREFIX(pending); MMS_SCOPED_STATE_PREFIX(reserved);
#undef MMS_SCOPED_STATE_PREFIX
static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, scope) == 104 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, kinds) == 108, "scoped state request fields");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, workGeneration) == 112 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, submittedWorkGeneration) == 120, "scoped work identities");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, completedWorkGeneration) == 128 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, submittedDependencyRevision) == 136, "scoped completion identities");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionStateV1, waitingFor) == 144 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, flags) == 148 && offsetof(MmsUiRefreshScopedSubscriptionStateV1, reservedTail) == 152, "scoped state status fields");
static_assert(sizeof(MmsUiRefreshSubscriptionApiV1) == 64, "unified subscription API");
static_assert(offsetof(MmsUiRefreshSubscriptionApiV1, subscribeScoped) == 48 && offsetof(MmsUiRefreshSubscriptionApiV1, queryScoped) == 56, "scoped API slots");
static_assert(std::is_standard_layout<MmsUiRefreshScopedSubscriptionDescV1>::value && std::is_trivially_copyable<MmsUiRefreshScopedSubscriptionDescV1>::value, "scoped descriptor POD");
static_assert(std::is_standard_layout<MmsUiRefreshScopedSubscriptionStateV1>::value && std::is_trivially_copyable<MmsUiRefreshScopedSubscriptionStateV1>::value, "scoped state POD");
static_assert(std::is_standard_layout<MmsUiRefreshSubscriptionApiV1>::value && std::is_trivially_copyable<MmsUiRefreshSubscriptionApiV1>::value, "subscription API POD");
static_assert(alignof(MmsUiRefreshScopedSubscriptionDescV1) == 8, "scoped descriptor natural alignment");
static_assert(alignof(MmsUiRefreshScopedSubscriptionStateV1) == 8, "scoped state natural alignment");
static_assert(alignof(MmsUiRefreshSubscriptionApiV1) == 8, "subscription API natural alignment");
static_assert(offsetof(MmsUiRefreshScopedSubscriptionDescV1, h) == 0, "scoped descriptor header offset");
static_assert(MMS_UI_REFRESH_SELF == 1u && MMS_UI_REFRESH_SUBTREE == 2u && MMS_UI_REFRESH_DEPENDENTS == 4u, "refresh scope values");
static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_GRAPH == 1u && MMS_UI_REFRESH_SUBSCRIPTION_WAIT_TARGET == 2u && MMS_UI_REFRESH_SUBSCRIPTION_WAIT_QUEUE_CAPACITY == 4u, "scoped wait bits 1-3");
static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_SOURCE == 8u && MMS_UI_REFRESH_SUBSCRIPTION_WAIT_CONSUMER == 16u && MMS_UI_REFRESH_SUBSCRIPTION_WAIT_BINDING == 32u, "scoped wait bits 4-6");
static_assert(MMS_UI_REFRESH_SUBSCRIPTION_WAIT_HOST_WAKE == 64u && MMS_UI_REFRESH_SUBSCRIPTION_WAIT_DISPLAY_CAPACITY == 128u, "scoped wait bits 7-8");
static_assert(MMS_ABI_MAJOR == 1u && MMS_ABI_MINOR == 0u, "ABI 1.0");
static_assert(std::is_same<decltype(((MmsUiRefreshSubscriptionApiV1*)nullptr)->subscribeScoped), MmsResult (MMS_CALL *)(void*, const MmsUiRefreshScopedSubscriptionDescV1*, MmsHandle*)>::value, "scoped subscribe exact signature");
static_assert(std::is_same<decltype(((MmsUiRefreshSubscriptionApiV1*)nullptr)->queryScoped), MmsResult (MMS_CALL *)(void*, MmsHandle, MmsUiRefreshScopedSubscriptionStateV1*)>::value, "scoped query exact signature");

static_assert(sizeof(MmsUiPropertyRefreshScopedCapabilitiesV1) == 40, "scoped property refresh capabilities");
static_assert(alignof(MmsUiPropertyRefreshScopedCapabilitiesV1) == 8, "scoped property refresh capabilities alignment");
static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, supportedScopes) == 32, "scoped property refresh capabilities scopes offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, reservedTail) == 36, "scoped property refresh capabilities tail offset");
#define MMS_PROPERTY_SCOPED_CAPS_PREFIX(field) static_assert(offsetof(MmsUiPropertyRefreshScopedCapabilitiesV1, field) == offsetof(MmsUiPropertyRefreshCapabilitiesV1, field), "scoped property refresh capabilities prefix " #field)
MMS_PROPERTY_SCOPED_CAPS_PREFIX(h); MMS_PROPERTY_SCOPED_CAPS_PREFIX(maxSubscriptionsPerPlugin);
MMS_PROPERTY_SCOPED_CAPS_PREFIX(supportedKinds); MMS_PROPERTY_SCOPED_CAPS_PREFIX(supportedFlags);
MMS_PROPERTY_SCOPED_CAPS_PREFIX(flags); MMS_PROPERTY_SCOPED_CAPS_PREFIX(reserved);
#undef MMS_PROPERTY_SCOPED_CAPS_PREFIX
static_assert(std::is_standard_layout<MmsUiPropertyRefreshScopedCapabilitiesV1>::value && std::is_trivially_copyable<MmsUiPropertyRefreshScopedCapabilitiesV1>::value, "scoped property refresh capabilities POD");
static_assert(sizeof(MmsUiPropertyRefreshScopedSubscriptionDescV1) == 96, "scoped property refresh descriptor");
static_assert(alignof(MmsUiPropertyRefreshScopedSubscriptionDescV1) == 8, "scoped property refresh descriptor alignment");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, h) == 0, "scoped property refresh descriptor header offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, property) == 8, "scoped property refresh descriptor property offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, seed) == 40, "scoped property refresh descriptor seed offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, scope) == 72, "scoped property refresh descriptor scope offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, kinds) == 76, "scoped property refresh descriptor kinds offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, flags) == 80, "scoped property refresh descriptor flags offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, reserved) == 84, "scoped property refresh descriptor reserved offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionDescV1, reservedTail) == 88, "scoped property refresh descriptor tail offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshScopedSubscriptionDescV1>::value && std::is_trivially_copyable<MmsUiPropertyRefreshScopedSubscriptionDescV1>::value, "scoped property refresh descriptor POD");
static_assert(sizeof(MmsUiPropertyRefreshScopedSubscriptionStateV1) == 176, "scoped property refresh state");
static_assert(alignof(MmsUiPropertyRefreshScopedSubscriptionStateV1) == 8, "scoped property refresh state alignment");
#define MMS_PROPERTY_SCOPED_STATE_PREFIX(field) static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, field) == offsetof(MmsUiPropertyRefreshSubscriptionStateV1, field), "scoped property refresh state prefix " #field)
MMS_PROPERTY_SCOPED_STATE_PREFIX(h); MMS_PROPERTY_SCOPED_STATE_PREFIX(subscription);
MMS_PROPERTY_SCOPED_STATE_PREFIX(target); MMS_PROPERTY_SCOPED_STATE_PREFIX(property);
MMS_PROPERTY_SCOPED_STATE_PREFIX(latestSequence); MMS_PROPERTY_SCOPED_STATE_PREFIX(submittedSequence);
MMS_PROPERTY_SCOPED_STATE_PREFIX(completedSequence); MMS_PROPERTY_SCOPED_STATE_PREFIX(lastResult);
MMS_PROPERTY_SCOPED_STATE_PREFIX(pending); MMS_PROPERTY_SCOPED_STATE_PREFIX(waitingFor);
MMS_PROPERTY_SCOPED_STATE_PREFIX(reserved);
#undef MMS_PROPERTY_SCOPED_STATE_PREFIX
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, scope) == 120, "scoped property refresh state scope offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, kinds) == 124, "scoped property refresh state kinds offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, flags) == 128, "scoped property refresh state flags offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, reservedTail0) == 132, "scoped property refresh state reserved tail0 offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, workGeneration) == 136, "scoped property refresh state work generation offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, submittedWorkGeneration) == 144, "scoped property refresh state submitted work generation offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, completedWorkGeneration) == 152, "scoped property refresh state completed work generation offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, submittedDependencyRevision) == 160, "scoped property refresh state dependency revision offset");
static_assert(offsetof(MmsUiPropertyRefreshScopedSubscriptionStateV1, reservedTail) == 168, "scoped property refresh state tail offset");
static_assert(std::is_standard_layout<MmsUiPropertyRefreshScopedSubscriptionStateV1>::value && std::is_trivially_copyable<MmsUiPropertyRefreshScopedSubscriptionStateV1>::value, "scoped property refresh state POD");
static_assert(alignof(MmsUiPropertyRefreshApiV1) == 8, "property refresh API alignment");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_BINDING == 1u, "property WAIT binding bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_TARGET == 2u, "property WAIT target bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_CAPACITY == 4u, "property WAIT capacity bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_CONSUMER == 8u, "property WAIT consumer bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_HOST_WAKE == 16u, "property WAIT host wake bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_GRAPH == 32u, "property WAIT graph bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_SOURCE == 64u, "property WAIT source bit");
static_assert(MMS_UI_PROPERTY_REFRESH_WAIT_DISPLAY_CAPACITY == 128u, "property WAIT display capacity bit");
static_assert(std::is_same<decltype(((MmsUiPropertyRefreshApiV1*)nullptr)->getScopedCapabilities), MmsResult (MMS_CALL *)(void*, MmsUiPropertyRefreshScopedCapabilitiesV1*)>::value, "scoped property getScopedCapabilities exact signature");
static_assert(std::is_same<decltype(((MmsUiPropertyRefreshApiV1*)nullptr)->subscribeScoped), MmsResult (MMS_CALL *)(void*, const MmsUiPropertyRefreshScopedSubscriptionDescV1*, MmsHandle*)>::value, "scoped property subscribeScoped exact signature");
static_assert(std::is_same<decltype(((MmsUiPropertyRefreshApiV1*)nullptr)->queryScoped), MmsResult (MMS_CALL *)(void*, MmsHandle, MmsUiPropertyRefreshScopedSubscriptionStateV1*)>::value, "scoped property queryScoped exact signature");

#include <mms/evaluation.h>
static_assert(sizeof(MmsEvaluationCapsV1) == 40 && std::is_standard_layout_v<MmsEvaluationCapsV1> && std::is_trivially_copyable_v<MmsEvaluationCapsV1>);
static_assert(sizeof(MmsEvaluationSourceQueryV1) == 48 && std::is_standard_layout_v<MmsEvaluationSourceQueryV1> && std::is_trivially_copyable_v<MmsEvaluationSourceQueryV1>);
static_assert(sizeof(MmsEvaluationSourceInfoV1) == 80 && offsetof(MmsEvaluationSourceInfoV1, morphCount) == 64 &&
    offsetof(MmsEvaluationSourceInfoV1, ikCount) == 72 && std::is_standard_layout_v<MmsEvaluationSourceInfoV1> && std::is_trivially_copyable_v<MmsEvaluationSourceInfoV1>);
static_assert(sizeof(MmsEvaluationBoneV1) == 32 && sizeof(MmsBoneChannelsV1) == 80);
static_assert(sizeof(MmsEvaluationMorphV1) == 32 && sizeof(MmsMorphWeightV1) == 16);
static_assert(sizeof(MmsEvaluationIkV1) == 24 && sizeof(MmsEvaluationSelectorV1) == 32 &&
    sizeof(MmsDisplayStateV1) == 16 && sizeof(MmsIkStateV1) == 16 && sizeof(MmsParentSelectionV1) == 64);
static_assert(sizeof(MmsParentStateV1) == 64 && offsetof(MmsParentStateV1, target) == 8 && offsetof(MmsParentStateV1, bone) == 32);
static_assert(sizeof(MmsEvaluationSceneCapsV1) == 72 && sizeof(MmsEvaluationSceneQueryV1) == 24 &&
    sizeof(MmsEvaluationSceneInfoV1) == 40 && sizeof(MmsEvaluationSceneModelV1) == 48 &&
    sizeof(MmsEvaluationSceneBoneV1) == 32 && sizeof(MmsEvaluationFrameQueryV1) == 56 &&
    sizeof(MmsEvaluationFrameInfoV1) == 64 && sizeof(MmsEvaluationScenePoseV1) == 296);
static_assert(sizeof(MmsEvaluationMeshCapsV1) == 24 && sizeof(MmsEvaluationMeshInfoV1) == 56 &&
    sizeof(MmsEvaluationMeshMaterialV1) == 24 && sizeof(MmsEvaluationMeshVertexV1) == 112);
static_assert(sizeof(MmsEvaluationMaterialCapsV1) == 24 && sizeof(MmsEvaluationMaterialIdV1) == 32 &&
    sizeof(MmsEvaluationMaterialV1) == 216);
static_assert(sizeof(MmsEvaluationReferenceCapsV1) == 16 && sizeof(MmsEvaluationMaterialReferencesV1) == 2184 &&
    sizeof(MmsEvaluationToonTableV1) == 1520);
static_assert(sizeof(MmsCameraMotionInfoV1) == 56 && sizeof(MmsCameraMotionKeyV1) == 152 &&
    sizeof(MmsCameraMotionReplaceV1) == 40 && sizeof(MmsCameraMotionSampleV1) == 120 &&
    sizeof(MmsPositiveCameraCurvesV1) == 64 && sizeof(MmsCameraTransformV1) == 384);
static_assert(sizeof(MmsEvaluationSignedSceneQueryV1) == 24);
static_assert(sizeof(MmsEnvironmentLightV1) == 24 && sizeof(MmsEnvironmentShadowV1) == 8 &&
    sizeof(MmsEnvironmentGravityV1) == 24 && sizeof(MmsEnvironmentValuesV1) == 24 &&
    sizeof(MmsEnvironmentMotionKeyV1) == 40 && sizeof(MmsEnvironmentMotionInfoV1) == 56 &&
    sizeof(MmsEnvironmentMotionSampleV1) == 64 && sizeof(MmsEnvironmentMotionReplaceV1) == 48);
static_assert(sizeof(MmsEnvironmentCurvePointV1) == 56 && sizeof(MmsEnvironmentCurveLaneV1) == 40 &&
    sizeof(MmsEnvironmentCurveEditV1) == 40 && sizeof(MmsEnvironmentCurveReplaceV1) == 40 &&
    sizeof(MmsPositiveEnvironmentCurvesV1) == 40 && sizeof(MmsEnvironmentTailInfoV1) == 24 &&
    sizeof(MmsEnvironmentTailEditV1) == 40);
static_assert(sizeof(MmsAccessoryMotionSourceInfoV1) == 72 && sizeof(MmsAccessoryMotionPoseV1) == 96 &&
    sizeof(MmsAccessoryMotionKeyV1) == 112 && sizeof(MmsAccessoryTransformV1) == 168 &&
    sizeof(MmsAccessoryMotionReplaceV1) == 40 && sizeof(MmsAccessoryCurveEditV1) == 64 &&
    sizeof(MmsAccessoryCurveReplaceV1) == 32 && sizeof(MmsPositiveAccessoryCurvesV1) == 64 &&
    sizeof(MmsAccessoryTailInfoV1) == 16 && sizeof(MmsAccessoryTailEditV1) == 64);
static_assert(sizeof(MmsEvaluationImpulseV1) == 44 && offsetof(MmsEvaluationImpulseV1, linearImpulse) == 20);
static_assert(sizeof(MmsEvaluationApiV1) == 848 && std::is_standard_layout_v<MmsEvaluationApiV1> &&
    std::is_trivially_copyable_v<MmsEvaluationApiV1>, "unified MmsEvaluationApiV1 layout");
static_assert(offsetof(MmsEvaluationApiV1, context) == 8 &&
    offsetof(MmsEvaluationApiV1, sampleBone) == 48 &&
    offsetof(MmsEvaluationApiV1, createSourceChannels) == 72 &&
    offsetof(MmsEvaluationApiV1, describeSourceDisplay) == 104 &&
    offsetof(MmsEvaluationApiV1, sampleParentState) == 152 &&
    offsetof(MmsEvaluationApiV1, getSceneCapabilities) == 160 &&
    offsetof(MmsEvaluationApiV1, getMeshCapabilities) == 232 &&
    offsetof(MmsEvaluationApiV1, getMaterialCapabilities) == 288 &&
    offsetof(MmsEvaluationApiV1, getReferenceCapabilities) == 320 &&
    offsetof(MmsEvaluationApiV1, createCameraMotionSource) == 448 &&
    offsetof(MmsEvaluationApiV1, createSignedSceneSource) == 520 &&
    offsetof(MmsEvaluationApiV1, createEnvironmentMotionSource) == 536 &&
    offsetof(MmsEvaluationApiV1, createAccessoryMotionSource) == 608 &&
    offsetof(MmsEvaluationApiV1, frameImpulseCount) == 688 &&
    offsetof(MmsEvaluationApiV1, replaceBoneMotionBatch) == 704 &&
    offsetof(MmsEvaluationApiV1, replaceSignedBoneMotionBatch) == 712 &&
    offsetof(MmsEvaluationApiV1, createAccessoryMeshSource) == 720 &&
    offsetof(MmsEvaluationApiV1, readAccessoryMeshMaterials) == 760 &&
    offsetof(MmsEvaluationApiV1, readBonePoses) == 768 &&
    offsetof(MmsEvaluationApiV1, sampleBones) == 776 &&
    offsetof(MmsEvaluationApiV1, sampleMorphs) == 784 &&
    offsetof(MmsEvaluationApiV1, queryData) == 792 &&
    offsetof(MmsEvaluationApiV1, sampleCapabilities) == 800 &&
    offsetof(MmsEvaluationApiV1, requestSamples) == 808 &&
    offsetof(MmsEvaluationApiV1, querySamples) == 816 &&
    offsetof(MmsEvaluationApiV1, readSample) == 824 &&
    offsetof(MmsEvaluationApiV1, cancelSamples) == 832 &&
    offsetof(MmsEvaluationApiV1, releaseSamples) == 840);
static_assert(std::is_standard_layout_v<MmsSampleRequestV1> && std::is_trivially_copyable_v<MmsSampleRequestV1> &&
    sizeof(MmsSampleRequestV1) == 88 && offsetof(MmsSampleRequestV1, channels) == 72 &&
    offsetof(MmsSampleResultV1, status) == 40 && offsetof(MmsSampleJobInfoV1, completed) == 48);
static_assert(std::is_same_v<decltype(MmsEvaluationApiV1::sampleBone),
    MmsResult (MMS_CALL *)(void*, MmsHandle, MmsId, MmsTime, MmsBoneChannelsV1*)>);
static_assert(std::is_same_v<decltype(MmsEvaluationApiV1::sampleParentState),
    MmsResult (MMS_CALL *)(void*, MmsHandle, uint32_t, MmsTime, MmsParentStateV1*)>);
static_assert(std::is_same_v<decltype(MmsEvaluationApiV1::readBonePose),
    MmsResult (MMS_CALL *)(void*, MmsHandle, uint32_t, uint32_t, MmsEvaluationScenePoseV1*)>);
static_assert(std::is_same_v<decltype(MmsEvaluationApiV1::sampleCameraTransform),
    MmsResult (MMS_CALL *)(void*, MmsHandle, MmsHandle, MmsTime, MmsCameraTransformV1*)>);
static_assert(std::is_same_v<decltype(MmsEvaluationApiV1::sampleAccessoryTransform),
    MmsResult (MMS_CALL *)(void*, MmsHandle, MmsHandle, MmsTime, MmsAccessoryTransformV1*)>);
static_assert(sizeof(MmsCameraCurvePointV1) == 56 && offsetof(MmsCameraCurvePointV1, value) == 16 &&
    sizeof(MmsCameraCurveLaneV1) == 40 && offsetof(MmsCameraCurveLaneV1, points) == 16 &&
    sizeof(MmsCameraCurveParentPointV1) == 56 && offsetof(MmsCameraCurveParentPointV1, parentModel) == 16 &&
    sizeof(MmsCameraCurveEditV1) == 64 && offsetof(MmsCameraCurveEditV1, parents) == 40 &&
    sizeof(MmsCameraCurveReplaceV1) == 32 && offsetof(MmsCameraCurveReplaceV1, edits) == 8,
    "camera curve editor record layouts");

#include <mms/settings.h>
static_assert(sizeof(MmsSettingsApiV1) == 32 && offsetof(MmsSettingsApiV1, h) == 0 &&
    offsetof(MmsSettingsApiV1, context) == 8 && offsetof(MmsSettingsApiV1, read) == 16 &&
    offsetof(MmsSettingsApiV1, compareAndMerge) == 24, "settings x64 layout");
static_assert(std::is_standard_layout_v<MmsSettingsApiV1> && std::is_trivially_copyable_v<MmsSettingsApiV1>, "settings POD");
static_assert(std::is_same_v<decltype(MmsSettingsApiV1::read), MmsResult (MMS_CALL *)(void*, char*, uint64_t, uint64_t*)>, "settings read type");
static_assert(std::is_same_v<decltype(MmsSettingsApiV1::compareAndMerge), MmsResult (MMS_CALL *)(void*, MmsString, MmsString)>, "settings merge type");

static_assert(sizeof(MmsDx12SamplerStateV1)==44);
static_assert(offsetof(MmsDx12SamplerStateV1,addressU)==16 && offsetof(MmsDx12SamplerStateV1,mipMapLodBias)==32);
static_assert(offsetof(MmsDx12SamplerStateV1,maxMipLevel)==36 && offsetof(MmsDx12SamplerStateV1,srgbTexture)==40);
static_assert(offsetof(MmsDx12SamplerStateSnapshotV1,base)==0);
static_assert(offsetof(MmsDx12SamplerStateSnapshotV1,pixelMask)==sizeof(MmsDx12ObjectValueV1));
static_assert(offsetof(MmsDx12SamplerStateSnapshotV1,vertexMask)==sizeof(MmsDx12ObjectValueV1)+4);
static_assert(offsetof(MmsDx12SamplerStateSnapshotV1,pixel)==sizeof(MmsDx12ObjectValueV1)+8);
static_assert(offsetof(MmsDx12SamplerStateSnapshotV1,vertex)==sizeof(MmsDx12ObjectValueV1)+8+16*44);
static_assert(sizeof(MmsDx12SamplerStateSnapshotV1)==sizeof(MmsDx12ObjectValueV1)+8+20*44);
static_assert(std::is_standard_layout_v<MmsDx12SamplerStateSnapshotV1> && std::is_trivially_copyable_v<MmsDx12SamplerStateSnapshotV1>);

#include <mms/dx9_validation_context.h>
static_assert(sizeof(MmsDx9ValidationRequestV1) == 24);
static_assert(sizeof(MmsDx9ValidationContextV1) == 64 && offsetof(MmsDx9ValidationContextV1, viewport) == 32);
static_assert(sizeof(MmsDx9ValidationContextApiV1) == 24);
