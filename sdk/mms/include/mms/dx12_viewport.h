#ifndef MMS_DX12_VIEWPORT_H
#define MMS_DX12_VIEWPORT_H

#include "plugin.h"
#include "dx12_export_modes.h"
#include "mme_material.h"
#include <d3d12.h>

#define MMS_DX12_VIEWPORT_SERVICE "mms.render.dx12.viewport"
#define MMS_DX12_VIEWPORT_MATERIALS_MINOR 1u
#define MMS_DX12_VIEWPORT_LIGHT_COLOR_MINOR 2u
#define MMS_DX12_VIEWPORT_ACCUMULATION_MINOR 3u
#define MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR 4u
#define MMS_DX12_VIEWPORT_LIVE_PREVIEW_MINOR 5u
#define MMS_DX12_VIEWPORT_PRIORITY_PREVIEW_MINOR 6u
#define MMS_DX12_VIEWPORT_OFFSCREEN_MINOR 7u
#define MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR 8u
#define MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR 9u
#define MMS_DX12_VIEWPORT_PREPROCESS_MINOR 10u
#define MMS_DX12_VIEWPORT_EFFECT_CLOCKS_MINOR 11u
#define MMS_DX12_VIEWPORT_SCENE_TARGETS_MINOR 12u
#define MMS_DX12_VIEWPORT_MATERIAL_STYLES_MINOR 13u
#define MMS_DX12_VIEWPORT_SCENE_STATE_MINOR 14u
#define MMS_DX12_VIEWPORT_OFFSCREEN_TARGETS_MINOR 15u
#define MMS_DX12_VIEWPORT_SCENE_OUTPUTS_MINOR 16u
#define MMS_DX12_VIEWPORT_OBJECT_CARRIERS_MINOR 17u
#define MMS_DX12_VIEWPORT_POSTPROCESS_IMAGES_MINOR 18u
#define MMS_DX12_VIEWPORT_ASSET_COMMANDS_MINOR 19u
#define MMS_DX12_VIEWPORT_ASSIGNMENT_MATERIALS_MINOR 20u
#define MMS_DX12_VIEWPORT_VIDEO_SAMPLE_INFO_MINOR 21u
#define MMS_DX12_VIEWPORT_FRAME_PREPARE_MINOR 22u
#define MMS_DX12_VIEWPORT_TEXTURE_MODULATION_MINOR 23u
#define MMS_DX12_VIEWPORT_VIDEO_MODES_MINOR 24u
#define MMS_DX12_VIEWPORT_IMAGE_SEQUENCE_MINOR 25u
#define MMS_DX12_VIEWPORT_DRAW_MATERIALS_MINOR 26u
/* Uses the 1.26 table with offscreen replay minor 12 for EDGECOLOR. */
#define MMS_DX12_VIEWPORT_EDGE_COLOR_MINOR 27u
/* Uses the 1.26 table with offscreen replay minor 13 for GROUNDSHADOWCOLOR. */
#define MMS_DX12_VIEWPORT_GROUND_SHADOW_COLOR_MINOR 28u
#define MMS_DX12_VIEWPORT_MME_COLORS_MINOR 29u
#define MMS_DX12_VIEWPORT_MME_COUNTS_MINOR 30u
#define MMS_DX12_VIEWPORT_MME_MODULATION_MINOR 31u
#define MMS_DX12_VIEWPORT_MAIN_STENCIL_MINOR 32u
/* Uses the 1.32 table and adds the fixed state readObject query. */
#define MMS_DX12_VIEWPORT_FIXED_STATE_MINOR 33u
#define MMS_DX12_VIEWPORT_EXTENDED_SCRIPT_MINOR 34u
/* Uses the 1.32 table and adds borrowed scene-turn contexts to readObject. */
#define MMS_DX12_VIEWPORT_SCENE_TURN_MINOR 35u
/* Adds the device-space light direction and the current shadow map transform to readObject. */
#define MMS_DX12_VIEWPORT_LIGHT_MATRICES_MINOR 36u
#define MMS_DX12_VIEWPORT_MME_LIGHT_CAPTURE_MINOR 37u
/* Adds MmsDx12ViewportApiV1_38::readMaterialShadows: the MMD self-shadow flags
   of every frame material, so a renderer can match the model's own shadow
   participation instead of shadowing every material. */
#define MMS_DX12_VIEWPORT_MATERIAL_SHADOWS_MINOR 38u
#define MMS_DX12_VIEWPORT_SCENE_SAMPLES_MINOR 39u
#define MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES 256u
#define MMS_DX12_VIEWPORT_MATERIAL_ALPHA 1u
/* For an accessory, the material identity's modelSlot is the accessory slot. */
#define MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY 2u
/* MmsDx12ViewportMaterialShadowV1 flags. MMD materials carry a per-material
   self-shadow pair; PMD materials and accessories report both bits. */
#define MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW 1u
#define MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW 2u

#pragma pack(push, 8)
typedef struct MmsDx12ViewportFrameV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    /* width and height describe the render target in pixels. During video
       export, encoder-specific padding is applied after rendering. */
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
} MmsDx12ViewportFrameV1;

typedef struct MmsDx12ViewportMaterialV1 {
    uint32_t firstIndex, indexCount, flags, reserved;
    float diffuse[4];
    ID3D12Resource* diffuseTexture;
} MmsDx12ViewportMaterialV1;

/* A 1.1 frame extends the 1.0 prefix. All material pointers are borrowed. */
typedef struct MmsDx12ViewportFrameV1_1 {
    MmsDx12ViewportFrameV1 base;
    const MmsDx12ViewportMaterialV1* materials;
    uint32_t materialCount, normalOffset, uvOffset, reserved;
} MmsDx12ViewportFrameV1_1;

typedef struct MmsDx12ViewportFrameV1_2 {
    MmsDx12ViewportFrameV1_1 geometry;
    float lightColor[3];
    uint32_t reserved;
} MmsDx12ViewportFrameV1_2;

typedef struct MmsDx12ViewportFrameV1_3 {
    MmsDx12ViewportFrameV1_2 lighting;
    float unjitteredWorldViewProjection[16];
    uint64_t sceneRevision;
    uint32_t* requestNextFrame;
} MmsDx12ViewportFrameV1_3;

typedef struct MmsDx12ViewportMaterialIdentityV1 {
    const wchar_t* modelPath;
    const wchar_t* materialName;
    uint32_t modelSlot, materialIndex;
} MmsDx12ViewportMaterialIdentityV1;

/* Borrowed array parallel to lighting.geometry.materials. */
typedef struct MmsDx12ViewportFrameV1_4 {
    MmsDx12ViewportFrameV1_3 accumulation;
    const MmsDx12ViewportMaterialIdentityV1* materialIdentities;
} MmsDx12ViewportFrameV1_4;

typedef MmsResult (MMS_CALL *MmsDx12ViewportRecordV1)(void*, const MmsDx12ViewportFrameV1*);
typedef void (MMS_CALL *MmsDx12ViewportRetireV1)(void*, uint64_t deviceGeneration);

typedef struct MmsDx12ViewportApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setCallbacks)(void*, MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void*);
} MmsDx12ViewportApiV1;

typedef struct MmsDx12ViewportApiV1_4 {
    MmsDx12ViewportApiV1 base;
    /* UI thread; mark serialized project state dirty and queue a viewport redraw. */
    MmsResult (MMS_CALL *projectChanged)(void* context);
} MmsDx12ViewportApiV1_4;

typedef struct MmsDx12ViewportApiV1_5 {
    MmsDx12ViewportApiV1_4 project;
    MmsResult (MMS_CALL *requestRedraw)(void* context);
    MmsResult (MMS_CALL *setEditorWindow)(void* context, HWND window);
} MmsDx12ViewportApiV1_5;

typedef struct MmsDx12ViewportApiV1_6 {
    MmsDx12ViewportApiV1_5 live;
    /* While active, the preview records instead of the standard viewport pass. */
    MmsResult (MMS_CALL *setPreviewCallbacks)(void*, MmsDx12ViewportRecordV1, MmsDx12ViewportRetireV1, void*);
} MmsDx12ViewportApiV1_6;
/* Single-sample offscreen model replay. The output resources must be in
   RENDER_TARGET and DEPTH_WRITE; the caller owns clears and transitions. */
typedef struct MmsDx12OffscreenDrawV1 {
    MmsHeader h;
    MmsDx12ViewportMaterialIdentityV1 identity;
    MmsDx12ViewportMaterialV1 material;
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC* pipeline;
    uint32_t flags, reserved;
} MmsDx12OffscreenDrawV1;
#define MMS_DX12_OFFSCREEN_TRANSPARENT 1u
#define MMS_DX12_OFFSCREEN_SCENE_TARGETS 2u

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

/* Borrows one reference per supplied PSO and records it with the host
   geometry. A count of zero consumes the draw without submitting geometry.
   Submit at most once and return MMS_OK with a null legacy replacement. */
typedef struct MmsDx12GeometryProgramV1 {
    uint32_t mode, materialFlags;
    void* context;
    MmsResult (MMS_CALL *submit)(void*, ID3D12PipelineState* const*, uint32_t);
} MmsDx12GeometryProgramV1;

typedef struct MmsDx12OffscreenDrawV1_1 {
    MmsDx12OffscreenDrawV1 base;
    MmsDx12GeometryProgramV1 program;
} MmsDx12OffscreenDrawV1_1;

/* MMS_OK transfers one reference to a compatible PSO. MMS_E_NOT_FOUND
   skips this draw. The borrowed description and identity expire on return. */
typedef MmsResult (MMS_CALL *MmsDx12OffscreenSelectV1)(
    void*, const MmsDx12OffscreenDrawV1*, ID3D12PipelineState**);

typedef struct MmsDx12OffscreenPassV1 {
    MmsHeader h;
    uint32_t width, height;
    DXGI_FORMAT colorFormat, depthFormat;
    D3D12_CPU_DESCRIPTOR_HANDLE color, depth;
    MmsDx12OffscreenSelectV1 select;
    void* user;
} MmsDx12OffscreenPassV1;

typedef struct MmsDx12ViewportFrameV1_7 {
    MmsDx12ViewportFrameV1_4 preview;
    void* offscreen;
    /* Records into preview.accumulation.lighting.geometry.base.commands.
       Context is borrowed only for the enclosing viewport callback. */
    MmsResult (MMS_CALL *recordOffscreen)(void*, const MmsDx12OffscreenPassV1*);
} MmsDx12ViewportFrameV1_7;

#define MMS_DX12_OBJECT_MODEL 1u
#define MMS_DX12_OBJECT_ACCESSORY 2u
/* Light queries use slot 0 and bone -1. Diffuse, Ambient and Specular return
   RGBA. Direction returns the direction installed for the frame's geometry in
   values[0..2]. ShadowViewProjection returns a row-major transform from scene
   coordinates to the native shadow map clip space (zero when disabled). */
#define MMS_DX12_OBJECT_LIGHT 3u
/* Scene object array index, null item, bone -1, and a MmsDx12SceneFixedStateV1. */
#define MMS_DX12_OBJECT_SCENE_FIXED_STATE 4u
/* Slot 0, null item, bone -1, and a MmsDx12SceneTurnContextsV1. */
#define MMS_DX12_OBJECT_SCENE_TURN_CONTEXTS 5u
/* Slot 0, null item, bone -1, and a MmsDx12MmeLightCaptureV1. */
#define MMS_DX12_OBJECT_MME_LIGHT_CAPTURE 6u
#define MMS_DX12_OBJECT_VISIBLE 1u
#define MMS_DX12_OBJECT_MATRIX 1u
#define MMS_DX12_OBJECT_MME_MATERIAL 2u
#define MMS_DX12_OBJECT_MME_MATERIAL_MINOR 1u
#define MMS_DX12_OBJECT_MME_COLORS 4u
#define MMS_DX12_OBJECT_MME_COLORS_MINOR 2u
#define MMS_DX12_OBJECT_MME_FLAGS 8u
#define MMS_DX12_OBJECT_MME_FLAGS_MINOR 3u

/* Native slot indices and strings are borrowed for the viewport callback. */
typedef struct MmsDx12SceneObjectV1 {
    const wchar_t* sourcePath;
    uint32_t kind, slot;
    int32_t order, parentModel, parentBone;
    uint32_t flags;
} MmsDx12SceneObjectV1;

typedef struct MmsDx12ObjectValueV1 {
    MmsHeader h;
    float values[16];
    uint32_t flags, reserved;
} MmsDx12ObjectValueV1;

/* Inputs captured by MME's first tracked indexed draw. base.values is the
   stock effect's row-major light view-projection after its draw-specific
   accessory transform. The ZPlot accessory path cancels that transform.
   base.flags has MMS_DX12_OBJECT_MATRIX when a capture is available. */
typedef struct MmsDx12MmeLightCaptureV1 {
    MmsDx12ObjectValueV1 base;
    float beginWorld[16], cameraView[16], lightDirection[4];
} MmsDx12MmeLightCaptureV1;

/* Fixed-function state at the carrier's first eligible geometry draw.
   base.values holds diffuse, ambient, specular, and emissive RGBA.
   world is the row-major device WORLD transform. */
typedef struct MmsDx12SceneFixedStateV1 {
    MmsDx12ObjectValueV1 base;
    float lightAmbient[4];
    float world[16];
} MmsDx12SceneFixedStateV1;

/* Offscreen scene scripts run their own preprocess, geometry and postprocess
   inside the calling viewport callback. Pass these contexts to recordOffscreen
   and readObject on copies of the frame, only within that callback. */
typedef struct MmsDx12SceneTurnContextsV1 {
    MmsDx12ObjectValueV1 base;
    void* beforeGeometry;
    void* afterGeometry;
} MmsDx12SceneTurnContextsV1;

/* Null or empty item requests the object transform. A nonnegative bone
   overrides item and addresses a native model bone directly. Matrix values
   are row-major. Scalars and vectors start at values[12]. A null-item query
   for a model or accessory with an MmsDx12ObjectValueV1_1 also requests its
   scene-carrier material snapshot. Check MMS_DX12_OBJECT_MME_MATERIAL.
   MmsDx12ObjectValueV1_2 adds colors from its first eligible draw when
   MMS_DX12_OBJECT_MME_COLORS is set. MmsDx12ObjectValueV1_3 also requests
   legacy material flags. Check MMS_DX12_OBJECT_MME_FLAGS. */
typedef MmsResult (MMS_CALL *MmsDx12ReadObjectV1)(
    void*, uint32_t kind, uint32_t slot, const wchar_t* item, int32_t bone, MmsDx12ObjectValueV1*);

typedef struct MmsDx12ViewportFrameV1_8 {
    MmsDx12ViewportFrameV1_7 replay;
    const MmsDx12SceneObjectV1* objects;
    uint32_t objectCount, reserved;
    MmsDx12ReadObjectV1 readObject;
    float world[16], view[16], projection[16];
} MmsDx12ViewportFrameV1_8;

#define MMS_DX12_GEOMETRY_SCRIPT_WORDS 16u
#define MMS_DX12_GEOMETRY_SCRIPT_INPUTS 8u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW 0u
#define MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR 1u
#define MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH 2u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER 3u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BLEND_FACTOR 4u
#define MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR 5u
#define MMS_DX12_GEOMETRY_SCRIPT_OP_MASK 0xffu
#define MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT 8u
#define MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK (0x0fu << MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT)
#define MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER (1u << 12)

/* If resource is null, view must be one of the host surfaces from the
   enclosing script request. Private colors rest in PIXEL_SHADER_RESOURCE |
   NON_PIXEL_SHADER_RESOURCE. A zero view in a secondary color slot is unbound;
   private depth stays in DEPTH_WRITE. All views address one 2D subresource.
   For a flat color texture, the view addresses mip level zero.
   A cube geometry color attachment uses a dedicated RTV heap with six
   level-0 face descriptors in +X, -X, +Y, -Y, +Z, -Z order.
   An alternate sRGB color view of an already bound resource keeps that
   resource in its existing state during the geometry script. */
typedef struct MmsDx12GeometrySurfaceV1 {
    ID3D12Resource* resource;
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE view;
    DXGI_FORMAT format;
    uint32_t width, height;
    DXGI_SAMPLE_DESC samples;
} MmsDx12GeometrySurfaceV1;

typedef struct MmsDx12GeometryInputV1 {
    /* Color inputs may be a single 2D texture, a 3D texture, or a cube.
       A cube is a square 2D resource with six array slices in DDS face order. */
    ID3D12Resource* resource;
    /* Depth inputs use a typed depth-plane SRV on a matching typeless
       DEPTH_WRITE resource. The host restores that state after sampling. */
    DXGI_FORMAT format;
    uint32_t componentMapping;
} MmsDx12GeometryInputV1;

typedef struct MmsDx12GeometryCommandV1 {
    /* Material service 1.13 accepts AUTO_MIPS bits in op. Set bit 8 + slot
       to regenerate a private flat color attachment's lower mips after the
       draw or clear, before the next script command. The texture must have
       more than one mip and support shader sampling and rendering.
       Material service 1.14 accepts LEGACY_PIXEL_CENTER on DRAW_BUFFER
       operations. Material service 1.19 also accepts it on DRAW and
       DRAW_BLEND_FACTOR. The flag adds (0.5, 0.5) to the viewport origin and
       preserves the attachment-sized scissor. */
    uint32_t op, colorCount;
    MmsDx12GeometrySurfaceV1 colors[4], depth;
    ID3D12PipelineState* pipeline;
    uint32_t constants[MMS_DX12_GEOMETRY_SCRIPT_WORDS];
    MmsDx12GeometryInputV1 inputs[MMS_DX12_GEOMETRY_SCRIPT_INPUTS];
    /* For CLEAR_COLOR this is the clear value. For the two BLEND_FACTOR
       draw operations it is the normalized RGBA output-merger blend factor.
       Other draws keep the default factor (1, 1, 1, 1). Hosts that predate
       the two operations reject their submission without recording a draw. */
    float color[4], clearDepth;
    uint32_t stencilRef;
} MmsDx12GeometryCommandV1;

/* Same submission contract as GeometryProgram, but takes up to 256
   commands. Scripts use b2 for words and t7..t14 for input textures. */
typedef struct MmsDx12GeometryScriptV1 {
    MmsDx12GeometrySurfaceV1 colors[4], depth;
    float clearColor[4], clearDepth;
    const MmsDx12ViewportFrameV1_8* scene;
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*, uint32_t);
} MmsDx12GeometryScriptV1;

typedef struct MmsDx12OffscreenDrawV1_2 {
    MmsDx12OffscreenDrawV1_1 program;
    MmsDx12GeometryScriptV1 script;
} MmsDx12OffscreenDrawV1_2;

#define MMS_DX12_GEOMETRY_UNIFORM_BYTES 16384u
#define MMS_DX12_GEOMETRY_EXTENDED_INPUTS 32u
#define MMS_DX12_GEOMETRY_SAMPLERS 16u
#define MMS_DX12_GEOMETRY_EXTRA_INPUTS (MMS_DX12_GEOMETRY_EXTENDED_INPUTS - MMS_DX12_GEOMETRY_SCRIPT_INPUTS)

typedef struct MmsDx12GeometryUniformDataV1 {
    const void* vertex;
    const void* pixel;
    uint32_t vertexBytes, pixelBytes;
    /* Optional views for t15 onward. Unspecified slots are null. */
    const MmsDx12GeometryInputV1* extraInputs;
    uint32_t extraInputCount;
    /* Bit 0 for vertex or bit 1 for pixel selects b0 in that stage instead of
       b1. Select b0 only if that shader does not use the host's draw block. */
    uint32_t register0Stages;
    /* Optional arrays of 16 samplers, one per stage. Each mask selects the
       entries to override. Other entries use the host's default states. */
    const D3D12_SAMPLER_DESC* samplers[2];
    uint32_t samplerMasks[2];
} MmsDx12GeometryUniformDataV1;

/* One optional block per shader stage and command. The host copies the blocks
   during submit. Clocks follow TIME, ELAPSEDTIME, TIME2, ELAPSEDTIME2. */
typedef struct MmsDx12GeometryUniformsV1 {
    float clocks[4];
    float lightViewProjection[16];
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*,
        const MmsDx12GeometryUniformDataV1*, uint32_t);
    /* Queue a file texture before this frame's draws. Destination starts in
       COPY_DEST. Upload is a GENERIC_READ buffer containing the device's
       GetCopyableFootprints layout for all subresources. The host retains both resources. */
    MmsResult (MMS_CALL *uploadTexture)(void*, ID3D12Resource* destination, ID3D12Resource* upload);
} MmsDx12GeometryUniformsV1;

/* A GPU-produced byte range to overlay on the stage's CPU uniform block.
   The source belongs to this device, stays in COPY_SOURCE and is retained
   to the frame fence. Offsets and size are multiples of 16. */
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
    /* Record GPU asset preparation on the same queue, before scene drawing.
       Allowed only during the current selector. Borrowed commands must not
       be closed, reset or submitted by the caller. Retain all borrowed GPU
       objects used in that list and restore the states of host resources. */
    MmsResult (MMS_CALL *assetCommands)(void*, MmsDx12GeometryAssetCommandsV1*);
    /* Copies CPU blocks and patch metadata before returning. Patches within
       a stage must be disjoint. Both arrays have one entry per command. */
    MmsResult (MMS_CALL *submit)(void*, const MmsDx12GeometryCommandV1*,
        const MmsDx12GeometryUniformDataV1*, const MmsDx12GeometryUniformPatchesV1*, uint32_t);
    /* MATERIALTEXTURE, MATERIALSPHEREMAP and MATERIALTOONTEXTURE in that order.
       Read-only 2D resources in PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE. */
    MmsDx12GeometryInputV1 materialTextures[3];
    uint64_t frameSerial;
} MmsDx12GeometryGpuUniformsV1;

/* Same data and single successful submission contract as gpu.submit.
   This entry accepts scripts beyond the legacy 256-command limit. The host
   validates the entire sequence before drawing. Uniforms and patches may
   be null; patches require uniforms. Use the geometry program context. */
typedef MmsResult (MMS_CALL *MmsDx12GeometrySubmitExtendedV1)(void*, const MmsDx12GeometryCommandV1*,
    const MmsDx12GeometryUniformDataV1*, const MmsDx12GeometryUniformPatchesV1*, uint32_t);

typedef struct MmsDx12OffscreenDrawV1_3 {
    MmsDx12OffscreenDrawV1_2 script;
    MmsDx12GeometryUniformsV1 uniforms;
} MmsDx12OffscreenDrawV1_3;

/* Material draw state for projected ground shadows. Multiply the object's
   world matrix by worldSuffix before applying the unchanged camera matrices. */
typedef struct MmsDx12GeometryDrawStateV1 {
    float worldSuffix[16];
    uint32_t stencilRef;
} MmsDx12GeometryDrawStateV1;

typedef struct MmsDx12OffscreenDrawV1_4 {
    MmsDx12OffscreenDrawV1_3 uniforms;
    MmsDx12GeometryDrawStateV1 state;
} MmsDx12OffscreenDrawV1_4;

typedef struct MmsDx12OffscreenDrawV1_6 {
    MmsDx12OffscreenDrawV1_4 drawState;
    MmsDx12GeometryGpuUniformsV1 gpu;
} MmsDx12OffscreenDrawV1_6;

/* Evaluated RGBA material morph factors. Additive values default to zero,
   multiplicative values default to one. */
#define MMS_DX12_TEXTURE_ADD MMS_MME_TEXTURE_ADD
#define MMS_DX12_TEXTURE_MULTIPLY MMS_MME_TEXTURE_MULTIPLY
#define MMS_DX12_SPHERE_TEXTURE_ADD MMS_MME_SPHERE_TEXTURE_ADD
#define MMS_DX12_SPHERE_TEXTURE_MULTIPLY MMS_MME_SPHERE_TEXTURE_MULTIPLY
typedef struct MmsDx12TextureModulationV1 {
    float values[4][4]; /* Indexed by the four constants above. */
} MmsDx12TextureModulationV1;

typedef struct MmsDx12MmeTextureModulationV1 {
    MmsDx12TextureModulationV1 retained; /* The last host shader values captured for the object. */
    uint32_t useModelShaderModulation; /* The modulation semantics use retained only when set. */
} MmsDx12MmeTextureModulationV1;

typedef struct MmsDx12ObjectValueV1_1 {
    MmsDx12ObjectValueV1 base;
    MmsMmeDrawCountsV1 counts;
    MmsDx12MmeTextureModulationV1 modulation;
} MmsDx12ObjectValueV1_1;

typedef struct MmsDx12ObjectValueV1_2 {
    MmsDx12ObjectValueV1_1 material;
    MmsMmeMaterialColorsV1 mmeColors;
} MmsDx12ObjectValueV1_2;

typedef struct MmsDx12ObjectValueV1_3 {
    MmsDx12ObjectValueV1_2 colors;
    uint32_t mmeFlags; /* Bits defined by mms/mme_material.h. */
} MmsDx12ObjectValueV1_3;

typedef struct MmsDx12OffscreenDrawV1_7 {
    MmsDx12OffscreenDrawV1_6 geometry;
    MmsDx12TextureModulationV1 modulation;
} MmsDx12OffscreenDrawV1_7;

typedef struct MmsDx12OffscreenDrawV1_8 {
    MmsDx12OffscreenDrawV1_7 material;
    float edgeColor[4]; /* Host edge color, valid only in mode EDGE. */
} MmsDx12OffscreenDrawV1_8;

typedef struct MmsDx12OffscreenDrawV1_9 {
    MmsDx12OffscreenDrawV1_8 outline;
    float groundShadowColor[4]; /* Host MME color, valid only in mode SHADOW. */
} MmsDx12OffscreenDrawV1_9;

typedef struct MmsDx12OffscreenDrawV1_10 {
    MmsDx12OffscreenDrawV1_9 ground;
    MmsMmeMaterialColorsV1 mmeColors;
} MmsDx12OffscreenDrawV1_10;

typedef struct MmsDx12OffscreenDrawV1_11 {
    MmsDx12OffscreenDrawV1_10 colors;
    MmsMmeDrawCountsV1 counts;
} MmsDx12OffscreenDrawV1_11;

typedef struct MmsDx12OffscreenDrawV1_12 {
    MmsDx12OffscreenDrawV1_11 counts;
    MmsDx12MmeTextureModulationV1 mmeModulation;
} MmsDx12OffscreenDrawV1_12;

typedef struct MmsDx12OffscreenDrawV1_20 {
    MmsDx12OffscreenDrawV1_12 modulation;
    MmsDx12GeometrySubmitExtendedV1 submitExtended;
} MmsDx12OffscreenDrawV1_20;

/* On an opted-in video callback all samples with the same outputFrame
   address one evaluated scene. outputFrame and sampleIndex start at zero.
   Set requestNextFrame to request another sample before encoding. */
typedef struct MmsDx12ViewportFrameV1_9 {
    MmsDx12ViewportFrameV1_8 scene;
    uint64_t outputFrame;
    uint32_t sampleIndex;
    int32_t timelineFrame;
    double timelineSeconds;
} MmsDx12ViewportFrameV1_9;

/* Return MMS_OK for an effect carrier handled by the registered pass.
   Other accessories keep the normal eligibility rules. */
typedef MmsResult (MMS_CALL *MmsDx12ViewportCarrierV1)(
    void*, const wchar_t* projectPath, const wchar_t* sourcePath);

typedef struct MmsDx12ViewportApiV1_7 {
    MmsDx12ViewportApiV1_6 preview;
    MmsResult (MMS_CALL *setCarrierFilter)(void*, MmsDx12ViewportCarrierV1, void*);
} MmsDx12ViewportApiV1_7;

typedef struct MmsDx12ViewportApiV1_9 {
    MmsDx12ViewportApiV1_7 viewport;
    /* UI thread. 0 opts out of opaque mono video, 1 opts in. The active
       record owner receives MMS_E_BUSY until its export generation retires. */
    MmsResult (MMS_CALL *setVideoExportEnabled)(void* context, uint32_t enabled);
} MmsDx12ViewportApiV1_9;

typedef struct MmsDx12ViewportApiV1_10 {
    MmsDx12ViewportApiV1_9 preview;
    /* Runs on the native graphics list after the initial clear and before geometry.
       Only the active viewport pass is called. The frame uses the scene-objects prefix. */
    MmsResult (MMS_CALL *setPreprocess)(void* context, MmsDx12ViewportRecordV1, void* user);
} MmsDx12ViewportApiV1_10;

typedef struct MmsDx12EffectClocksV1 {
    /* TIME, ELAPSEDTIME, TIME2, ELAPSEDTIME2 in seconds.
       TIME2 is a signed position. ELAPSEDTIME2 is negative on backward seeks. */
    float values[4];
} MmsDx12EffectClocksV1;

typedef struct MmsDx12ViewportApiV1_11 {
    MmsDx12ViewportApiV1_10 preprocess;
    /* Read the current recording callback's clocks. Preprocess, geometry,
       offscreen replay and postprocess use the same logical frame snapshot. */
    MmsResult (MMS_CALL *readEffectClocks)(void*, const MmsDx12ViewportFrameV1*, MmsDx12EffectClocksV1*);
} MmsDx12ViewportApiV1_11;

/* The scene's geometry writes up to four single-sample color surfaces.
   An empty color 0 or depth retains the host surface. An empty auxiliary
   slot is unbound. Color attachments can address distinct faces of a cube
   using the face descriptors described by MmsDx12GeometrySurfaceV1.
   All colors must have the same extent, and depth must cover it.
   Supply color resources in PIXEL_SHADER_RESOURCE |
   NON_PIXEL_SHADER_RESOURCE and depth in DEPTH_WRITE. The host retains
   the resources and heaps and restores those states before postprocess.
   Effects can clear the supplied surfaces while recording preprocess. */
typedef struct MmsDx12SceneTargetsV1 {
    MmsHeader h;
    uint32_t colorCount;
    MmsDx12GeometrySurfaceV1 colors[4], depth;
} MmsDx12SceneTargetsV1;

#define MMS_DX12_OFFSCREEN_PASS_TARGETS_MINOR 4u
#define MMS_DX12_OFFSCREEN_PASS_EDGE_MINOR 5u
#define MMS_DX12_OFFSCREEN_PASS_SHADOW_MINOR 6u
#define MMS_DX12_OFFSCREEN_PASS_CARRIER_MINOR 7u
#define MMS_DX12_OFFSCREEN_PASS_GPU_UNIFORMS_MINOR 8u
#define MMS_DX12_OFFSCREEN_PASS_GPU_CARRIER_MINOR 9u
#define MMS_DX12_OFFSCREEN_PASS_TEXTURE_MODULATION_MINOR 10u
#define MMS_DX12_OFFSCREEN_PASS_TEXTURE_MODULATION_CARRIER_MINOR 11u
#define MMS_DX12_OFFSCREEN_PASS_EDGE_COLOR_MINOR 12u
#define MMS_DX12_OFFSCREEN_PASS_GROUND_SHADOW_COLOR_MINOR 13u
#define MMS_DX12_OFFSCREEN_PASS_MME_COLORS_MINOR 14u
#define MMS_DX12_OFFSCREEN_PASS_MME_COUNTS_MINOR 15u
#define MMS_DX12_OFFSCREEN_PASS_MME_COUNTS_CARRIER_MINOR 16u
#define MMS_DX12_OFFSCREEN_PASS_MME_MODULATION_MINOR 17u
#define MMS_DX12_OFFSCREEN_PASS_MME_MODULATION_CARRIER_MINOR 18u
#define MMS_DX12_OFFSCREEN_PASS_EXTENDED_SCRIPT_MINOR 19u
#define MMS_DX12_OFFSCREEN_PASS_EXTENDED_SCRIPT_CARRIER_MINOR 20u
/* Fully resolved attachments for an offscreen geometry replay. Slot 0 and
   depth must be present and match the base fields. The caller owns the clear
   and transitions to RENDER_TARGET and DEPTH_WRITE, including auxiliary slots.
   Minor 5 also sends eligible outline draws with program.mode set to EDGE
   after the body draws. Minor 6 also sends eligible projected ground shadow
   draws with mode SHADOW and MmsDx12OffscreenDrawV1_4 before model bodies.
   Minor 8 uses the same request and appends GPU uniform support to draws.
   Minor 10 appends the selected material's texture modulation.
   Minor 12 appends the outline color in MmsDx12OffscreenDrawV1_8.
   Minor 13 appends the projected ground shadow color in MmsDx12OffscreenDrawV1_9.
   Minor 14 appends the legacy MME color parameters in MmsDx12OffscreenDrawV1_10.
   ZPLOT is omitted in offscreen replays. */
typedef struct MmsDx12OffscreenPassV1_4 {
    MmsDx12OffscreenPassV1 base;
    MmsDx12SceneTargetsV1 targets;
    float clearColor[4], clearDepth;
} MmsDx12OffscreenPassV1_4;

/* Replay the first available geometry record of one consumed object.
   The object must have requested MMS_DX12_CARRIER_KEEP_GEOMETRY. The usual
   scene replay excludes those records. Minor 9 uses the same carrier request
   and appends GPU uniform support to the draw. Minor 11 also appends the
   selected material's texture modulation. Attachments are already bound in
   RENDER_TARGET and DEPTH_WRITE by the caller's resource transitions. */
typedef struct MmsDx12OffscreenPassV1_7 {
    MmsDx12OffscreenPassV1_4 attachments;
    uint32_t objectKind, objectSlot;
} MmsDx12OffscreenPassV1_7;

typedef struct MmsDx12ViewportApiV1_12 {
    MmsDx12ViewportApiV1_11 timing;
    /* Available only during preprocess. The last accepted target set is
       used for the scene draw after this callback returns successfully. */
    MmsResult (MMS_CALL *setSceneTargets)(void*, const MmsDx12ViewportFrameV1*, const MmsDx12SceneTargetsV1*);
} MmsDx12ViewportApiV1_12;

typedef struct MmsDx12ViewportMaterialStyleV1 {
    ID3D12Resource* toonRamp;
    ID3D12Resource* sphereMap;
    uint32_t sphereMode; /* 0 disabled, 1 multiply, 2 add, 3 multiply using UV2. */
    uint32_t uv2Offset; /* Byte offset of UV2.xy in the frame vertex stride. */
} MmsDx12ViewportMaterialStyleV1;

typedef struct MmsDx12ViewportApiV1_13 {
    MmsDx12ViewportApiV1_12 targets;
    /* During the viewport record callback, returns borrowed, read-only
       MmsDx12ViewportMaterialStyleV1 entries parallel to the frame materials.
       The host leaves both textures in shader-resource state. Null maps
       indicate an unavailable texture. The span is valid during this call. */
    MmsResult (MMS_CALL *readMaterialStyles)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_13;

/* Borrowed initial attachments and clear values for the preprocess callback.
   Color is in RENDER_TARGET and depth is in DEPTH_WRITE. */
typedef struct MmsDx12SceneStateV1 {
    MmsDx12GeometrySurfaceV1 color, depth;
    float clearColor[4], clearDepth;
} MmsDx12SceneStateV1;

typedef struct MmsDx12ViewportApiV1_14 {
    MmsDx12ViewportApiV1_13 styles;
    MmsResult (MMS_CALL *readSceneState)(void*, const MmsDx12ViewportFrameV1*, MmsDx12SceneStateV1*);
} MmsDx12ViewportApiV1_14;

typedef struct MmsDx12ViewportApiV1_15 {
    MmsDx12ViewportApiV1_14 state;
    uint32_t offscreenPassMinor;
} MmsDx12ViewportApiV1_15;

typedef struct MmsDx12ViewportApiV1_16 {
    MmsDx12ViewportApiV1_15 offscreen;
    /* During postprocess, returns the resolved attachments of the scene draw.
       Host color is in RENDER_TARGET, custom colors in PIXEL_SHADER_RESOURCE |
       NON_PIXEL_SHADER_RESOURCE and depth in DEPTH_WRITE. Empty auxiliary
       slots are preserved. Borrowed views are valid for the current callback. */
    MmsResult (MMS_CALL *readSceneOutputs)(void*, const MmsDx12ViewportFrameV1*, MmsDx12SceneTargetsV1*);
} MmsDx12ViewportApiV1_16;

#define MMS_DX12_CARRIER_CONSUME 1u
#define MMS_DX12_CARRIER_KEEP_GEOMETRY 2u
/* Before geometry preparation, the active viewport client receives every
   scene object, including hidden objects. Set MMS_DX12_CARRIER_CONSUME to
   consume a visible object. Also set MMS_DX12_CARRIER_KEEP_GEOMETRY when
   offscreenPassMinor advertises carrier replay and the effect needs it.
   Output is initially zero; errors discard all requests. Use (kind, slot)
   to distinguish same-path instances. All arguments are borrowed. */
typedef MmsResult (MMS_CALL *MmsDx12ViewportObjectCarriersV1)(
    void*, const wchar_t* projectPath, const MmsDx12SceneObjectV1*, uint32_t count, uint8_t* consumed);

typedef struct MmsDx12ViewportApiV1_17 {
    MmsDx12ViewportApiV1_16 outputs;
    /* Replaces the per-path carrier filter while installed. */
    MmsResult (MMS_CALL *setObjectCarrierFilter)(void*, MmsDx12ViewportObjectCarriersV1, void*);
} MmsDx12ViewportApiV1_17;

/* An additional single-sample 2D image with a typed shader-resource format.
   The resource must be in PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE
   at the end of preprocess and must not alias a main scene attachment. */
typedef struct MmsDx12PostprocessImageV1 {
    ID3D12Resource* resource;
    DXGI_FORMAT format;
} MmsDx12PostprocessImageV1;

typedef struct MmsDx12ViewportApiV1_18 {
    MmsDx12ViewportApiV1_17 carriers;
    /* In preprocess, copy and retain this ordered batch until the frame fence.
       A successful call replaces the previous batch. Zero count clears it.
       A failed preprocess callback discards the batch for this frame. */
    MmsResult (MMS_CALL *setPostprocessImages)(void*, const MmsDx12ViewportFrameV1*,
        const MmsDx12PostprocessImageV1*, uint32_t count);
    /* In postprocess, read the accepted batch as a borrowed span of
       MmsDx12PostprocessImageV1. The images remain shader-readable. */
    MmsResult (MMS_CALL *readPostprocessImages)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_18;

typedef struct MmsDx12ViewportApiV1_19 {
    MmsDx12ViewportApiV1_18 postprocess;
    /* Frame prepare or preprocess. Assets on this list execute before shadow,
       offscreen and main geometry. Preserve resource states and retain objects
       through the frame fence. The host owns close and submission. */
    MmsResult (MMS_CALL *readAssetCommands)(void*, const MmsDx12ViewportFrameV1*,
        MmsDx12GeometryAssetCommandsV1*);
} MmsDx12ViewportApiV1_19;

typedef struct MmsDx12ViewportApiV1_20 {
    MmsDx12ViewportApiV1_19 assets;
    /* Frame prepare or preprocess. One uint32_t per scene object in objects order,
       including hidden objects and materials with no submitted draw.
       Accessories have no individually assigned materials and return zero.
       The span has recordVersion 1 and is borrowed for this callback. */
    MmsResult (MMS_CALL *readAssignmentMaterialCounts)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_20;

typedef struct MmsDx12VideoSampleInfoV1 {
    uint64_t sceneRevision;
    uint64_t outputFrame;
    uint32_t sampleIndex;
    int32_t timelineFrame;
    double timelineSeconds;
} MmsDx12VideoSampleInfoV1;

typedef struct MmsDx12ViewportApiV1_21 {
    MmsDx12ViewportApiV1_20 assignments;
    /* UI thread, during the caller's frame prepare, preprocess or record callback. Copies
       the current video sample metadata. An editor preview returns
       MMS_E_NOT_FOUND. On failure the output is left untouched. Only the
       record callback can set requestNextFrame. */
    MmsResult (MMS_CALL *readVideoSampleInfo)(void*, const MmsDx12ViewportFrameV1*,
        MmsDx12VideoSampleInfoV1*);
} MmsDx12ViewportApiV1_21;

typedef struct MmsDx12ViewportApiV1_22 {
    MmsDx12ViewportApiV1_21 videoSample;
    /* Active viewport client, once per rendered sample before shadow selectors.
       The scene-objects prefix describes the evaluated, unjittered frame.
       Main commands and geometry replay are unavailable. Read clocks, object
       values, scene state and material counts, or borrow the asset list.
       Bind scene targets and submit extra images in preprocess. */
    MmsResult (MMS_CALL *setFramePrepare)(void*, MmsDx12ViewportRecordV1, void*);
} MmsDx12ViewportApiV1_22;

typedef struct MmsDx12ViewportApiV1_23 {
    MmsDx12ViewportApiV1_22 framePrepare;
    /* Frame prepare or preprocess. A borrowed span in scene object order,
       using MmsDx12TextureModulationV1 records, version 1. The first visible
       body material supplies each model's scene carrier values. An accessory
       or model without that material reports neutral factors. */
    MmsResult (MMS_CALL *readCarrierTextureModulations)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_23;

typedef struct MmsDx12ViewportApiV1_24 {
    MmsDx12ViewportApiV1_23 textureModulation;
    /* UI thread. Replaces this client's enabled video mode mask. Unknown bits
       return MMS_E_ARGUMENT. The active export owner returns MMS_E_BUSY. */
    MmsResult (MMS_CALL *setVideoExportModes)(void*, uint32_t modes);
    /* Same callback and lifetime rules as readVideoSampleInfo. Returns one
       enabled mode. ALPHA is single-view PNG/MOV. In all alpha modes
       the target uses premultiplied BGRA and the writer saves straight alpha. */
    MmsResult (MMS_CALL *readVideoExportMode)(void*, const MmsDx12ViewportFrameV1*, uint32_t* mode);
} MmsDx12ViewportApiV1_24;

typedef struct MmsDx12VideoExportModesV1 {
    uint32_t supported, enabled;
} MmsDx12VideoExportModesV1;

typedef struct MmsDx12ViewportApiV1_25 {
    MmsDx12ViewportApiV1_24 videoModes;
    /* UI thread. Reports host support and the calling plugin's opt-in mask.
       Ignore unsupported or unrecognized bits in the reported support mask.
       In sequences and stills, PNG and DDS use the corresponding alpha mode.
       Submission still depends on scene eligibility. */
    MmsResult (MMS_CALL *getVideoExportModes)(void*, MmsDx12VideoExportModesV1*);
} MmsDx12ViewportApiV1_25;

typedef struct MmsDx12ViewportApiV1_26 {
    MmsDx12ViewportApiV1_25 imageSequence;
    /* Frame prepare or preprocess. One uint32_t per scene object in objects order.
       Counts model and accessory draw subsets, including empty and hidden subsets.
       The span has recordVersion 1 and is borrowed for this callback. */
    MmsResult (MMS_CALL *readDrawMaterialCounts)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_26;

typedef struct MmsDx12ViewportApiV1_32 {
    MmsDx12ViewportApiV1_26 drawMaterials;
    /* Preprocess only. Request a stencil plane on the host's multisampled
       main geometry depth surface. The material callbacks receive its DSV.
       Explicit scene target bindings take precedence. Preprocess and record
       retain their single-sample surfaces. MMS_E_UNSUPPORTED means the caller
       can still select its own scene targets through setSceneTargets. */
    MmsResult (MMS_CALL *requestMainStencil)(void*, const MmsDx12ViewportFrameV1*);
} MmsDx12ViewportApiV1_32;

/* The legacy MMD self-shadow participation of one frame material. */
typedef struct MmsDx12ViewportMaterialShadowV1 {
    uint32_t flags; /* MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW, ..._CASTS_... */
} MmsDx12ViewportMaterialShadowV1;

typedef struct MmsDx12ViewportApiV1_38 {
    MmsDx12ViewportApiV1_32 mainStencil;
    /* During the viewport record callback, returns a borrowed, read-only span
       of MmsDx12ViewportMaterialShadowV1 parallel to the frame materials,
       recordVersion 1. A host that reports this minor sets MMD material
       semantics for PMX models; PMD models and accessories report both bits. */
    MmsResult (MMS_CALL *readMaterialShadows)(void*, const MmsDx12ViewportFrameV1*, MmsSpan*);
} MmsDx12ViewportApiV1_38;
typedef struct MmsDx12ViewportApiV1_39 {
    MmsDx12ViewportApiV1_38 shadows;
    /* Prepare and preprocess only. The effective sample count and quality of
       the host's main geometry attachments before any plugin redirection.
       The attachment views borrowed by readSceneState may be resolved. */
    MmsResult (MMS_CALL *readSceneSamples)(void*, const MmsDx12ViewportFrameV1*, DXGI_SAMPLE_DESC*);
} MmsDx12ViewportApiV1_39;
#pragma pack(pop)

#endif
