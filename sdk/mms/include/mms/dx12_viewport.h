#ifndef MMS_DX12_VIEWPORT_H
#define MMS_DX12_VIEWPORT_H

#include "plugin.h"
#include "dx12_export_modes.h"
#include "mme_material.h"
#include <d3d12.h>

#define MMS_DX12_VIEWPORT_SERVICE "mms.render.dx12.viewport"
#define MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES 256u
#define MMS_DX12_VIEWPORT_MATERIAL_ALPHA 1u
#define MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY 2u
#define MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW 1u
#define MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW 2u
#define MMS_DX12_RASTER_MULTISAMPLE_TARGETS 1u /* setSceneTargets and recordOffscreen accept matching MSAA attachments */
/* Geometry scripts accept CLEAR_DEPTH_VALUE. inputs[0] has format R32_FLOAT and
   references a GPU buffer on the active device in COPY_SOURCE state. Byte 0 holds
   the clear depth. The clear has the same extent and stencil behavior as CLEAR_DEPTH. */
#define MMS_DX12_RASTER_GPU_DEPTH_CLEAR 4u
#define MMS_DX12_RASTER_SRGB_RESOLVE 2u /* active legacy 8-bit color resolve uses the sRGB transfer function */

#define MMS_DX12_OFFSCREEN_TRANSPARENT 1u
#define MMS_DX12_OFFSCREEN_SCENE_TARGETS 2u
#define MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS 1u
#define MMS_DX12_OFFSCREEN_PASS_EDGE 2u
#define MMS_DX12_OFFSCREEN_PASS_SHADOW 4u
#define MMS_DX12_OFFSCREEN_PASS_CARRIER 8u
#define MMS_DX12_OFFSCREEN_PASS_CUSTOM_CAMERA 16u
#define MMS_DX12_OFFSCREEN_PASS_DEFAULT_FALLBACK 32u /* requires MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS */

#define MMS_DX12_GEOMETRY_OBJECT 0u
#define MMS_DX12_GEOMETRY_OBJECT_SS 1u
#define MMS_DX12_GEOMETRY_SHADOW 2u
#define MMS_DX12_GEOMETRY_EDGE 3u
#define MMS_DX12_GEOMETRY_ZPLOT 4u
#define MMS_DX12_GEOMETRY_USE_TEXTURE MMS_MME_USE_TEXTURE
#define MMS_DX12_GEOMETRY_USE_SPHERE_MAP MMS_MME_USE_SPHERE_MAP
#define MMS_DX12_GEOMETRY_USE_TOON MMS_MME_USE_TOON
#define MMS_DX12_GEOMETRY_USE_SUBTEXTURE MMS_MME_USE_SUBTEXTURE
#define MMS_DX12_GEOMETRY_SPHERE_MAP_ADD MMS_MME_SPHERE_MAP_ADD
#define MMS_DX12_GEOMETRY_ADDITIVE MMS_MME_ADDITIVE
#define MMS_DX12_GEOMETRY_CHARACTER_TRANSPARENT MMS_MME_CHARACTER_TRANSPARENT
#define MMS_DX12_GEOMETRY_SHADOW_PARTIAL MMS_MME_SHADOW_PARTIAL

#define MMS_DX12_OBJECT_MODEL 1u
#define MMS_DX12_OBJECT_ACCESSORY 2u
#define MMS_DX12_OBJECT_LIGHT 3u
#define MMS_DX12_OBJECT_SCENE_FIXED_STATE 4u
#define MMS_DX12_OBJECT_SCENE_TURN_CONTEXTS 5u
#define MMS_DX12_OBJECT_MME_LIGHT_CAPTURE 6u
#define MMS_DX12_OBJECT_SCENE_BLEND 7u
#define MMS_DX12_OBJECT_SCENE_SAMPLER_STATE 8u
#define MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE 9u
/* SCENE_SAMPLER_STATE uses the frame object index.
   MATERIAL_SAMPLER_STATE uses slot 0 within the current material selection.
   Both require item=NULL, bone=-1 and MmsDx12SamplerStateSnapshotV1 output.
   Existing V1 payload sizes stay fixed. */
/* readObject(SCENE_BLEND, frame object index, NULL, -1) fills ObjectValue.flags.
   The carrier's host draw uses SRC_ALPHA and either INV_SRC_ALPHA or ONE for RGB.
   Separate alpha uses MAX; coverage capture uses ADD with ONE and INV_SRC_ALPHA. */
#define MMS_DX12_SCENE_BLEND_ENABLED 1u
#define MMS_DX12_SCENE_BLEND_DEST_ONE 2u
#define MMS_DX12_SCENE_BLEND_COVERAGE_ALPHA 4u
#define MMS_DX12_OBJECT_VISIBLE 1u
#define MMS_DX12_OBJECT_MATRIX 1u
#define MMS_DX12_OBJECT_MME_MATERIAL 2u
#define MMS_DX12_OBJECT_MME_COLORS 4u
#define MMS_DX12_OBJECT_MME_FLAGS 8u

#define MMS_DX12_GEOMETRY_SCRIPT_WORDS 16u
#define MMS_DX12_GEOMETRY_SCRIPT_INPUTS 8u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW 0u
#define MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR 1u
#define MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH 2u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER 3u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BLEND_FACTOR 4u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR 5u
#define MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE 6u
#define MMS_DX12_GEOMETRY_SCRIPT_OP_MASK 0xffu
#define MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT 8u
#define MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK (0x0fu << MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT)
#define MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER (1u << 12)

#define MMS_DX12_GEOMETRY_UNIFORM_BYTES 16384u
#define MMS_DX12_GEOMETRY_EXTENDED_INPUTS 32u
#define MMS_DX12_GEOMETRY_SAMPLERS 16u
#define MMS_DX12_GEOMETRY_EXTRA_INPUTS (MMS_DX12_GEOMETRY_EXTENDED_INPUTS - MMS_DX12_GEOMETRY_SCRIPT_INPUTS)

#define MMS_DX12_TEXTURE_ADD MMS_MME_TEXTURE_ADD
#define MMS_DX12_TEXTURE_MULTIPLY MMS_MME_TEXTURE_MULTIPLY
#define MMS_DX12_SPHERE_TEXTURE_ADD MMS_MME_SPHERE_TEXTURE_ADD
#define MMS_DX12_SPHERE_TEXTURE_MULTIPLY MMS_MME_SPHERE_TEXTURE_MULTIPLY

#define MMS_DX12_CARRIER_CONSUME 1u
#define MMS_DX12_CARRIER_KEEP_GEOMETRY 2u

/* Extensible on-demand frame data IDs (query via MmsDx12ViewportFrameV1::queryData).
 * Third-party or alternative renderers may define additional reverse-DNS IDs without
 * modifying MmsDx12ViewportFrameV1. Calling queryData with outStruct == NULL and
 * outSize == 0 probes availability (MMS_OK if available, MMS_E_UNSUPPORTED otherwise). */
#define MMS_DX12_FRAME_DATA_TEMPORAL   "mms.dx12.frame.temporal"
#define MMS_DX12_FRAME_DATA_SHADOW     "mms.dx12.frame.shadow"
#define MMS_DX12_FRAME_DATA_RAYTRACING "mms.dx12.frame.raytracing"
#define MMS_DX12_FRAME_DATA_GBUFFER    "mms.dx12.frame.gbuffer"
#define MMS_DX12_FRAME_DATA_TEXTURES   "mms.dx12.frame.textures"
#define MMS_DX12_FRAME_DATA_GRAVITY    "mms.dx12.frame.gravity"
#define MMS_DX12_FRAME_DATA_LAYER      "mms.dx12.frame.layer"
#define MMS_DX12_FRAME_DATA_LAYERS     "mms.dx12.frame.layers"

#define MMS_DX12_FRAME_LAYER_NAME_MAX  64u
#define MMS_DX12_FRAME_LAYER_MAX       16u

#define MMS_DX12_LAYER_BLEND_NONE            0u
#define MMS_DX12_LAYER_BLEND_NORMAL          1u
#define MMS_DX12_LAYER_BLEND_ADD             2u
#define MMS_DX12_LAYER_BLEND_MULTIPLY        3u
#define MMS_DX12_LAYER_BLEND_SCREEN          4u
#define MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE 5u

#define MMS_DX12_LAYER_FLAG_HAS_ALPHA        (1u << 0)
#define MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE   (1u << 1)
#define MMS_DX12_LAYER_FLAG_LINEAR_COLOR     (1u << 2)

#define MMS_DX12_FRAME_GRAVITY_WORLD    (1u << 0)
#define MMS_DX12_FRAME_GRAVITY_SETTINGS (1u << 1)

#define MMS_DX12_FRAME_TEMPORAL_MOTION_VECTORS    (1u << 0)
#define MMS_DX12_FRAME_TEMPORAL_HISTORY_COLOR     (1u << 1)
#define MMS_DX12_FRAME_TEMPORAL_HISTORY_DEPTH     (1u << 2)
#define MMS_DX12_FRAME_TEMPORAL_PREVIOUS_VERTICES (1u << 3)
#define MMS_DX12_FRAME_TEMPORAL_PREVIOUS_MATRICES (1u << 4)
#define MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY     (1u << 5)

#define MMS_DX12_FRAME_SHADOW_SELF_MAP            (1u << 0)
#define MMS_DX12_FRAME_SHADOW_MATRIX              (1u << 1)
#define MMS_DX12_FRAME_SHADOW_GROUND              (1u << 2)

#define MMS_DX12_FRAME_RT_INLINE                  (1u << 0)
#define MMS_DX12_FRAME_RT_TLAS                    (1u << 1)

#define MMS_DX12_FRAME_GBUFFER_ALBEDO             (1u << 0)
#define MMS_DX12_FRAME_GBUFFER_NORMAL             (1u << 1)
#define MMS_DX12_FRAME_GBUFFER_ROUGHNESS_METALLIC (1u << 2)
#define MMS_DX12_FRAME_GBUFFER_EMISSIVE           (1u << 3)
#define MMS_DX12_FRAME_GBUFFER_LINEAR_DEPTH       (1u << 4)

#pragma pack(push, 8)
typedef struct MmsDx12ViewportMaterialV1 {
    uint32_t firstIndex, indexCount, flags, reserved;
    float diffuse[4];
    ID3D12Resource* diffuseTexture;
} MmsDx12ViewportMaterialV1;

typedef struct MmsDx12ViewportMaterialIdentityV1 {
    const wchar_t* modelPath;
    const wchar_t* materialName;
    uint32_t modelSlot, materialIndex;
} MmsDx12ViewportMaterialIdentityV1;

typedef struct MmsDx12ViewportMaterialStyleV1 {
    ID3D12Resource* toonRamp;
    ID3D12Resource* sphereMap;
    uint32_t sphereMode; /* 0 disabled, 1 multiply, 2 add, 3 multiply using UV2. */
    uint32_t uv2Offset;
} MmsDx12ViewportMaterialStyleV1;

typedef struct MmsDx12ViewportMaterialShadowV1 {
    uint32_t flags;
} MmsDx12ViewportMaterialShadowV1;

typedef struct MmsDx12TextureModulationV1 {
    float values[4][4];
} MmsDx12TextureModulationV1;

typedef struct MmsDx12MmeTextureModulationV1 {
    MmsDx12TextureModulationV1 retained;
    uint32_t useModelShaderModulation;
} MmsDx12MmeTextureModulationV1;

typedef struct MmsDx12SceneObjectV1 {
    const wchar_t* sourcePath;
    uint32_t kind, slot;
    int32_t order, parentModel, parentBone;
    uint32_t flags;
} MmsDx12SceneObjectV1;

/* Unified V1.0 object query result. */
typedef struct MmsDx12ObjectValueV1 {
    MmsHeader h;
    float values[16];
    uint32_t flags, reserved;
    MmsMmeDrawCountsV1 counts;
    MmsDx12MmeTextureModulationV1 modulation;
    MmsMmeMaterialColorsV1 mmeColors;
    uint32_t mmeFlags;
} MmsDx12ObjectValueV1;

typedef struct MmsDx12MmeLightCaptureV1 {
    MmsDx12ObjectValueV1 base;
    float beginWorld[16], cameraView[16], lightDirection[4];
} MmsDx12MmeLightCaptureV1;

typedef struct MmsDx12SceneFixedStateV1 {
    MmsDx12ObjectValueV1 base;
    float lightAmbient[4];
    float world[16];
} MmsDx12SceneFixedStateV1;

typedef struct MmsDx12SamplerStateV1 {
    uint32_t minFilter, magFilter, mipFilter, maxAnisotropy;
    uint32_t addressU, addressV, addressW, borderColor;
    float mipMapLodBias;
    uint32_t maxMipLevel, srgbTexture;
} MmsDx12SamplerStateV1;

typedef struct MmsDx12SamplerStateSnapshotV1 {
    MmsDx12ObjectValueV1 base;
    uint32_t pixelMask, vertexMask;
    MmsDx12SamplerStateV1 pixel[16], vertex[4];
} MmsDx12SamplerStateSnapshotV1;

typedef struct MmsDx12SceneTurnContextsV1 {
    MmsDx12ObjectValueV1 base;
    void* beforeGeometry;
    void* afterGeometry;
} MmsDx12SceneTurnContextsV1;

typedef MmsResult (MMS_CALL *MmsDx12ReadObjectV1)(
    void*, uint32_t kind, uint32_t slot, const wchar_t* item, int32_t bone, MmsDx12ObjectValueV1*);

typedef struct MmsDx12GeometrySurfaceV1 {
    ID3D12Resource* resource;
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE view;
    DXGI_FORMAT format;
    uint32_t width, height;
    DXGI_SAMPLE_DESC samples;
} MmsDx12GeometrySurfaceV1;

typedef struct MmsDx12GeometryInputV1 {
    ID3D12Resource* resource;
    DXGI_FORMAT format;
    uint32_t componentMapping;
} MmsDx12GeometryInputV1;

typedef struct MmsDx12GeometryCommandV1 {
    uint32_t op, colorCount;
    MmsDx12GeometrySurfaceV1 colors[4], depth;
    ID3D12PipelineState* pipeline;
    uint32_t constants[MMS_DX12_GEOMETRY_SCRIPT_WORDS];
    MmsDx12GeometryInputV1 inputs[MMS_DX12_GEOMETRY_SCRIPT_INPUTS];
    float color[4], clearDepth;
    uint32_t stencilRef;
} MmsDx12GeometryCommandV1;

struct MmsDx12ViewportFrameV1;

typedef struct MmsDx12GeometryProgramV1 {
    uint32_t mode, materialFlags;
    void* context;
    MmsResult (MMS_CALL *submit)(void*, ID3D12PipelineState* const*, uint32_t);
} MmsDx12GeometryProgramV1;

typedef struct MmsDx12GeometryScriptV1 {
    MmsDx12GeometrySurfaceV1 colors[4], depth;
    float clearColor[4], clearDepth;
    const struct MmsDx12ViewportFrameV1* scene;
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*, uint32_t);
} MmsDx12GeometryScriptV1;

typedef struct MmsDx12GeometryUniformDataV1 {
    const void* vertex;
    const void* pixel;
    uint32_t vertexBytes, pixelBytes;
    const MmsDx12GeometryInputV1* extraInputs;
    uint32_t extraInputCount;
    uint32_t register0Stages;
    const D3D12_SAMPLER_DESC* samplers[2];
    uint32_t samplerMasks[2];
} MmsDx12GeometryUniformDataV1;

typedef struct MmsDx12GeometryUniformsV1 {
    float clocks[4];
    float lightViewProjection[16];
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*,
        const MmsDx12GeometryUniformDataV1*, uint32_t);
    MmsResult (MMS_CALL *uploadTexture)(void*, ID3D12Resource* destination, ID3D12Resource* upload);
} MmsDx12GeometryUniformsV1;

typedef struct MmsDx12GeometryUniformPatchV1 {
    ID3D12Resource* source;
    uint64_t sourceOffset;
    uint32_t destinationOffset, bytes;
} MmsDx12GeometryUniformPatchV1;

typedef struct MmsDx12GeometryUniformPatchesV1 {
    const MmsDx12GeometryUniformPatchV1* stages[2];
    uint32_t counts[2];
} MmsDx12GeometryUniformPatchesV1;

typedef struct MmsDx12GeometryAssetCommandsV1 {
    ID3D12GraphicsCommandList* commands;
    void* lifetime;
    MmsResult (MMS_CALL *retain)(void*, IUnknown*);
    uint64_t frameSerial;
} MmsDx12GeometryAssetCommandsV1;

typedef struct MmsDx12GeometryGpuUniformsV1 {
    MmsResult (MMS_CALL *assetCommands)(void*, MmsDx12GeometryAssetCommandsV1*);
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*,
        const MmsDx12GeometryUniformDataV1*, const MmsDx12GeometryUniformPatchesV1*, uint32_t);
    MmsDx12GeometryInputV1 materialTextures[3];
    uint64_t frameSerial;
} MmsDx12GeometryGpuUniformsV1;

typedef MmsResult (MMS_CALL *MmsDx12GeometrySubmitExtendedV1)(void*, const MmsDx12GeometryCommandV1*,
    const MmsDx12GeometryUniformDataV1*, const MmsDx12GeometryUniformPatchesV1*, uint32_t);

typedef struct MmsDx12GeometryDrawStateV1 {
    float worldSuffix[16];
    uint32_t stencilRef;
} MmsDx12GeometryDrawStateV1;

typedef struct MmsDx12SceneTargetsV1 {
    MmsHeader h;
    uint32_t colorCount;
    MmsDx12GeometrySurfaceV1 colors[4], depth;
} MmsDx12SceneTargetsV1;

typedef struct MmsDx12SceneStateV1 {
    MmsDx12GeometrySurfaceV1 color, depth;
    float clearColor[4], clearDepth;
} MmsDx12SceneStateV1;

/* Unified V1.0 offscreen draw callback payload. */
typedef struct MmsDx12OffscreenDrawV1 {
    MmsHeader h;
    MmsDx12ViewportMaterialIdentityV1 identity;
    MmsDx12ViewportMaterialV1 material;
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC* pipeline;
    uint32_t flags, reserved;
    MmsDx12GeometryProgramV1 program;
    MmsDx12GeometryScriptV1 script;
    MmsDx12GeometryUniformsV1 uniforms;
    MmsDx12GeometryDrawStateV1 state;
    MmsDx12GeometryGpuUniformsV1 gpu;
    MmsDx12TextureModulationV1 modulation;
    float edgeColor[4];
    float groundShadowColor[4];
    MmsMmeMaterialColorsV1 mmeColors;
    MmsMmeDrawCountsV1 counts;
    MmsDx12MmeTextureModulationV1 mmeModulation;
    MmsDx12GeometrySubmitExtendedV1 submitExtended;
} MmsDx12OffscreenDrawV1;

typedef MmsResult (MMS_CALL *MmsDx12OffscreenSelectV1)(
    void*, const MmsDx12OffscreenDrawV1*, ID3D12PipelineState**);

#define MMS_DX12_SCENE_VIEW_MAX 16u
#define MMS_DX12_SCENE_VIEW_EXCLUDE_MAX 512u
typedef struct MmsDx12SceneViewExcludeV1 {
    uint32_t objectKind, objectSlot;
} MmsDx12SceneViewExcludeV1;

/* Unified V1.0 offscreen replay pass request. */
typedef struct MmsDx12OffscreenPassV1 {
    MmsHeader h;
    uint32_t width, height;
    DXGI_FORMAT colorFormat, depthFormat;
    D3D12_CPU_DESCRIPTOR_HANDLE color, depth;
    MmsDx12OffscreenSelectV1 select;
    void* user;
    uint32_t flags, reserved; /* MMS_DX12_OFFSCREEN_PASS_* */
    MmsDx12SceneTargetsV1 targets;
    float clearColor[4], clearDepth;
    uint32_t objectKind, objectSlot, cameraReserved;
    float view[16], projection[16];
    const MmsDx12SceneViewExcludeV1* exclude;
    uint32_t excludeCount, excludeReserved;
} MmsDx12OffscreenPassV1;

typedef MmsResult (MMS_CALL *MmsDx12QueryFrameDataV1)(
    void* frameDataContext, const char* dataId, void* outStruct, uint32_t outSize);

/* Live gravity at the render callback. gravity is world-space acceleration in
 * model units / second squared, including the current physics world's wind.
 * WORLD means gravity was read from that world. Otherwise it is derived from
 * the live settings as normalize(direction) * magnitude * 10; a zero direction
 * uses the host's +Y fallback. SETTINGS means the remaining fields are valid.
 * This query never advances physics or its random wind generator. */
typedef struct MmsDx12FrameGravityDataV1 {
    MmsHeader h;
    uint32_t flags, noiseEnabled;
    float gravity[3], magnitude;
    float direction[3];
    int32_t noise;
} MmsDx12FrameGravityDataV1;

typedef struct MmsDx12FrameTemporalDataV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    ID3D12Resource* motionVectors;
    DXGI_FORMAT motionFormat;
    D3D12_RESOURCE_STATES motionState;
    ID3D12Resource* historyColor;
    DXGI_FORMAT historyColorFormat;
    D3D12_RESOURCE_STATES historyColorState;
    ID3D12Resource* historyDepth;
    DXGI_FORMAT historyDepthFormat;
    D3D12_RESOURCE_STATES historyDepthState;
    ID3D12Resource* previousVertices;
    uint32_t previousVertexCount, previousVertexStride;
    float previousWorldViewProjection[16];
    float previousView[16];
    float jitterOffset[2];
    float previousJitterOffset[2];
} MmsDx12FrameTemporalDataV1;

typedef struct MmsDx12FrameShadowDataV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    ID3D12Resource* selfShadowMap;
    DXGI_FORMAT shadowMapFormat;
    D3D12_RESOURCE_STATES shadowMapState;
    uint32_t shadowWidth, shadowHeight;
    float shadowViewProjection[16];
    float groundShadowColor[4];
} MmsDx12FrameShadowDataV1;

typedef struct MmsDx12FrameRaytracingDataV1 {
    MmsHeader h;
    uint32_t flags, raytracingTier;
    ID3D12Resource* tlas;
    D3D12_GPU_VIRTUAL_ADDRESS tlasGpuAddress;
    uint32_t instanceCount, reserved;
} MmsDx12FrameRaytracingDataV1;

typedef struct MmsDx12FrameGBufferDataV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    ID3D12Resource* albedo;
    DXGI_FORMAT albedoFormat;
    D3D12_RESOURCE_STATES albedoState;
    ID3D12Resource* normal;
    DXGI_FORMAT normalFormat;
    D3D12_RESOURCE_STATES normalState;
    ID3D12Resource* roughnessMetallic;
    DXGI_FORMAT roughnessMetallicFormat;
    D3D12_RESOURCE_STATES roughnessMetallicState;
    ID3D12Resource* emissive;
    DXGI_FORMAT emissiveFormat;
    D3D12_RESOURCE_STATES emissiveState;
    ID3D12Resource* linearDepth;
    DXGI_FORMAT linearDepthFormat;
    D3D12_RESOURCE_STATES linearDepthState;
} MmsDx12FrameGBufferDataV1;

typedef struct MmsDx12FrameTextureStateV1 {
    MmsHeader h;
    uint64_t textureCacheRevision;
    uint32_t sharedToonCount, reserved;
    ID3D12Resource* sharedToons[10];
} MmsDx12FrameTextureStateV1;

/* Cross-plugin named frame layer (published by layer producers, queried via queryData). */
typedef struct MmsDx12FrameLayerV1 {
    MmsHeader h;
    char name[MMS_DX12_FRAME_LAYER_NAME_MAX];
    ID3D12Resource* color;
    DXGI_FORMAT colorFormat;
    D3D12_RESOURCE_STATES colorState;
    ID3D12Resource* depth;
    DXGI_FORMAT depthFormat;
    D3D12_RESOURCE_STATES depthState;
    uint32_t width, height;
    uint32_t blendMode, flags;
    float opacity;
    int32_t order;
} MmsDx12FrameLayerV1;

typedef struct MmsDx12FrameLayerListV1 {
    MmsHeader h;
    uint32_t count, reserved;
    MmsDx12FrameLayerV1 layers[MMS_DX12_FRAME_LAYER_MAX];
} MmsDx12FrameLayerListV1;

/* Same-frame stock scene rendering on the current command list. Matrices use
   row vectors and the frame's world transform. No recursive plugin dispatch.
   Exclusions identify model/accessory slots in this frame's object table. */
typedef struct MmsDx12SceneViewV1 {
    MmsHeader h;
    uint32_t width, height, samples, flags; /* 1/2/4/8 samples, flags = 0 */
    float view[16], projection[16], clearColor[4];
    const MmsDx12SceneViewExcludeV1* exclude;
    uint32_t excludeCount, reserved;
} MmsDx12SceneViewV1;

/* Pass frame.offscreen and initialize out->h. On success the unnamed, resolved
   BGRA8 color is borrowed for this frame in PIXEL | NON_PIXEL_SHADER_RESOURCE.
   Restore command bindings before continuing. No implicit layer publication. */
typedef MmsResult (MMS_CALL *MmsDx12RecordSceneViewV1)(
    void* offscreen, const MmsDx12SceneViewV1* request, MmsDx12FrameLayerV1* out);

/* Unified V1.0 viewport frame payload (preview, preprocess, frame prepare & video export). */
typedef struct MmsDx12ViewportFrameV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    uint32_t slot, width, height;
    ID3D12Device* device;
    ID3D12GraphicsCommandList* commands;
    ID3D12Resource* color;
    ID3D12Resource* depth;
    D3D12_CPU_DESCRIPTOR_HANDLE colorRtv;
    ID3D12Resource* vertices;
    ID3D12Resource* indices;
    uint32_t vertexCount, vertexStride, indexCount;
    float worldViewProjection[16], lightDirection[3];
    const wchar_t* projectPath;
    void* lifetime;
    MmsResult (MMS_CALL *retain)(void* lifetime, IUnknown* object);
    const MmsDx12ViewportMaterialV1* materials;
    uint32_t materialCount, normalOffset, uvOffset, reserved;
    float lightColor[3];
    union {
        uint32_t rasterFlags;
        uint32_t reserved2;
    };
    float unjitteredWorldViewProjection[16];
    uint64_t sceneRevision;
    uint32_t* requestNextFrame;
    const MmsDx12ViewportMaterialIdentityV1* materialIdentities;
    void* offscreen;
    MmsResult (MMS_CALL *recordOffscreen)(void*, const MmsDx12OffscreenPassV1*);
    const MmsDx12SceneObjectV1* objects;
    uint32_t objectCount, isVideoExport;
    MmsDx12ReadObjectV1 readObject;
    float world[16], view[16], projection[16];
    uint64_t outputFrame;
    uint32_t sampleIndex;
    int32_t timelineFrame;
    double timelineSeconds;
    void* frameDataContext;
    MmsDx12QueryFrameDataV1 queryData;
    MmsDx12RecordSceneViewV1 recordSceneView;
} MmsDx12ViewportFrameV1;

typedef MmsResult (MMS_CALL *MmsDx12ViewportRecordV1)(void*, const MmsDx12ViewportFrameV1*);
typedef void (MMS_CALL *MmsDx12ViewportRetireV1)(void*, uint64_t deviceGeneration);
typedef MmsResult (MMS_CALL *MmsDx12ViewportCarrierV1)(
    void*, const wchar_t* projectPath, const wchar_t* sourcePath);
typedef MmsResult (MMS_CALL *MmsDx12ViewportObjectCarriersV1)(
    void*, const wchar_t* projectPath, const MmsDx12SceneObjectV1*, uint32_t count, uint8_t* consumed);

typedef struct MmsDx12EffectClocksV1 {
    float values[4];
} MmsDx12EffectClocksV1;

typedef struct MmsDx12PostprocessImageV1 {
    ID3D12Resource* resource;
    DXGI_FORMAT format;
} MmsDx12PostprocessImageV1;

typedef struct MmsDx12VideoSampleInfoV1 {
    uint64_t sceneRevision;
    uint64_t outputFrame;
    uint32_t sampleIndex;
    int32_t timelineFrame;
    double timelineSeconds;
} MmsDx12VideoSampleInfoV1;

typedef struct MmsDx12VideoExportModesV1 {
    uint32_t supported, enabled;
} MmsDx12VideoExportModesV1;

/* Unified V1.0 DX12 viewport service table. */
typedef struct MmsDx12ViewportApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setCallbacks)(void*, MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void*);
    MmsResult (MMS_CALL *projectChanged)(void* context);
    MmsResult (MMS_CALL *requestRedraw)(void* context);
    MmsResult (MMS_CALL *setEditorWindow)(void* context, HWND window);
    MmsResult (MMS_CALL *setPreviewCallbacks)(void*, MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void*);
    MmsResult (MMS_CALL *setCarrierFilter)(void*, MmsDx12ViewportCarrierV1, void*);
    MmsResult (MMS_CALL *setVideoExportEnabled)(void* context, uint32_t enabled);
    MmsResult (MMS_CALL *setPreprocess)(void* context, MmsDx12ViewportRecordV1, void* user);
    MmsResult (MMS_CALL *readEffectClocks)(void*, const MmsDx12ViewportFrameV1*, MmsDx12EffectClocksV1*);
    MmsResult (MMS_CALL *setSceneTargets)(void*, const MmsDx12ViewportFrameV1*, const MmsDx12SceneTargetsV1*);
    MmsResult (MMS_CALL *readMaterialStyles)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *readSceneState)(void*, const MmsDx12ViewportFrameV1*, MmsDx12SceneStateV1*);
    MmsResult (MMS_CALL *readSceneOutputs)(void*, const MmsDx12ViewportFrameV1*, MmsDx12SceneTargetsV1*);
    MmsResult (MMS_CALL *setObjectCarrierFilter)(void*, MmsDx12ViewportObjectCarriersV1, void*);
    MmsResult (MMS_CALL *setPostprocessImages)(void*, const MmsDx12ViewportFrameV1*,
        const MmsDx12PostprocessImageV1*, uint32_t count);
    MmsResult (MMS_CALL *readPostprocessImages)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *readAssetCommands)(void*, const MmsDx12ViewportFrameV1*,
        MmsDx12GeometryAssetCommandsV1*);
    MmsResult (MMS_CALL *readAssignmentMaterialCounts)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *readVideoSampleInfo)(void*, const MmsDx12ViewportFrameV1*,
        MmsDx12VideoSampleInfoV1*);
    MmsResult (MMS_CALL *setFramePrepare)(void*, MmsDx12ViewportRecordV1, void*);
    MmsResult (MMS_CALL *readCarrierTextureModulations)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *setVideoExportModes)(void*, uint32_t modes);
    MmsResult (MMS_CALL *readVideoExportMode)(void*, const MmsDx12ViewportFrameV1*, uint32_t* mode);
    MmsResult (MMS_CALL *getVideoExportModes)(void*, MmsDx12VideoExportModesV1*);
    MmsResult (MMS_CALL *readDrawMaterialCounts)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *requestMainStencil)(void*, const MmsDx12ViewportFrameV1*);
    MmsResult (MMS_CALL *readMaterialShadows)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
    MmsResult (MMS_CALL *readSceneSamples)(void*, const MmsDx12ViewportFrameV1*, DXGI_SAMPLE_DESC*);
    MmsResult (MMS_CALL *setLayerProducer)(void*, int32_t order,
        MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void* user);
    MmsResult (MMS_CALL *publishLayer)(void*, const MmsDx12ViewportFrameV1*,
        const MmsDx12FrameLayerV1*);
} MmsDx12ViewportApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsDx12FrameGravityDataV1) == 48 &&
    offsetof(MmsDx12FrameGravityDataV1, flags) == 8 &&
    offsetof(MmsDx12FrameGravityDataV1, noiseEnabled) == 12 &&
    offsetof(MmsDx12FrameGravityDataV1, gravity) == 16 &&
    offsetof(MmsDx12FrameGravityDataV1, magnitude) == 28 &&
    offsetof(MmsDx12FrameGravityDataV1, direction) == 32 &&
    offsetof(MmsDx12FrameGravityDataV1, noise) == 44, "DX12 gravity query layout");
static_assert(sizeof(MmsDx12FrameLayerV1) == 128 &&
    offsetof(MmsDx12FrameLayerV1, name) == 8 &&
    offsetof(MmsDx12FrameLayerV1, color) == 72 &&
    offsetof(MmsDx12FrameLayerV1, depth) == 88 &&
    offsetof(MmsDx12FrameLayerV1, width) == 104 &&
    offsetof(MmsDx12FrameLayerV1, blendMode) == 112 &&
    offsetof(MmsDx12FrameLayerV1, opacity) == 120 &&
    offsetof(MmsDx12FrameLayerV1, order) == 124, "DX12 frame layer layout");
static_assert(sizeof(MmsDx12FrameLayerListV1) == 2064 &&
    offsetof(MmsDx12FrameLayerListV1, layers) == 16, "DX12 frame layer list layout");
static_assert(sizeof(MmsDx12SceneViewExcludeV1) == 8 && sizeof(MmsDx12SceneViewV1) == 184 &&
    offsetof(MmsDx12SceneViewV1, view) == 24 && offsetof(MmsDx12SceneViewV1, projection) == 88 &&
    offsetof(MmsDx12SceneViewV1, clearColor) == 152 && offsetof(MmsDx12SceneViewV1, exclude) == 168 &&
    offsetof(MmsDx12SceneViewV1, excludeCount) == 176 &&
    offsetof(MmsDx12ViewportFrameV1, recordSceneView) == offsetof(MmsDx12ViewportFrameV1, queryData) + sizeof(void*) &&
    sizeof(MmsDx12ViewportFrameV1) == offsetof(MmsDx12ViewportFrameV1, recordSceneView) + sizeof(void*),
    "DX12 scene view layout");
static_assert(offsetof(MmsDx12OffscreenPassV1, view) == offsetof(MmsDx12OffscreenPassV1, objectSlot) + 8 &&
    offsetof(MmsDx12OffscreenPassV1, projection) == offsetof(MmsDx12OffscreenPassV1, view) + 64 &&
    offsetof(MmsDx12OffscreenPassV1, exclude) == offsetof(MmsDx12OffscreenPassV1, projection) + 64 &&
    offsetof(MmsDx12OffscreenPassV1, excludeCount) == offsetof(MmsDx12OffscreenPassV1, exclude) + sizeof(void*) &&
    sizeof(MmsDx12OffscreenPassV1) == offsetof(MmsDx12OffscreenPassV1, excludeCount) + 8,
    "DX12 offscreen pass layout");
#endif

#endif
