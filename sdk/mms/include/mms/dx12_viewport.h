#ifndef MMS_DX12_VIEWPORT_H
#define MMS_DX12_VIEWPORT_H

#include "plugin.h"
#include <d3d12.h>

#define MMS_DX12_VIEWPORT_SERVICE "mms.render.dx12.viewport"
#define MMS_DX12_VIEWPORT_MATERIALS_MINOR 1u
#define MMS_DX12_VIEWPORT_LIGHT_COLOR_MINOR 2u
#define MMS_DX12_VIEWPORT_ACCUMULATION_MINOR 3u
#define MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR 4u
#define MMS_DX12_VIEWPORT_MATERIAL_ALPHA 1u

#define MMS_DX12_VIEWPORT_LIVE_PREVIEW_MINOR 5u
#define MMS_DX12_VIEWPORT_PRIORITY_PREVIEW_MINOR 6u
#define MMS_DX12_VIEWPORT_OFFSCREEN_MINOR 7u
#define MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR 8u
#define MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR 9u
#define MMS_DX12_VIEWPORT_PREPROCESS_MINOR 10u
#define MMS_DX12_VIEWPORT_EFFECT_CLOCKS_MINOR 11u
#define MMS_DX12_VIEWPORT_SCENE_TARGETS_MINOR 12u
#define MMS_DX12_VIEWPORT_MATERIAL_STYLES_MINOR 13u
#define MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY 2u

#pragma pack(push, 8)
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
/* A light query uses slot 0, bone -1 and item Diffuse, Ambient or Specular. */
#define MMS_DX12_OBJECT_LIGHT 3u
#define MMS_DX12_OBJECT_VISIBLE 1u
#define MMS_DX12_OBJECT_MATRIX 1u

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

/* Null or empty item requests the object transform. A nonnegative bone
   overrides item and addresses a native model bone directly. Matrix values
   are row-major. Scalars and vectors start at values[12]. */
typedef MmsResult (MMS_CALL *MmsDx12ReadObjectV1)(
    void*, uint32_t kind, uint32_t slot, const wchar_t* item, int32_t bone, MmsDx12ObjectValueV1*);

typedef struct MmsDx12ViewportFrameV1_8 {
    MmsDx12ViewportFrameV1_7 replay;
    const MmsDx12SceneObjectV1* objects;
    uint32_t objectCount, reserved;
    MmsDx12ReadObjectV1 readObject;
    float world[16], view[16], projection[16];
} MmsDx12ViewportFrameV1_8;

typedef struct MmsDx12GeometrySurfaceV1 {
    ID3D12Resource* resource;
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE view;
    DXGI_FORMAT format;
    uint32_t width, height;
    DXGI_SAMPLE_DESC samples;
} MmsDx12GeometrySurfaceV1;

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
    float values[4]; /* TIME, ELAPSEDTIME, TIME2, ELAPSEDTIME2 in seconds. */
} MmsDx12EffectClocksV1;

typedef struct MmsDx12ViewportApiV1_11 {
    MmsDx12ViewportApiV1_10 preprocess;
    /* Read the current recording callback's clocks. Preprocess, geometry,
       offscreen replay and postprocess use the same logical frame snapshot. */
    MmsResult (MMS_CALL *readEffectClocks)(void*, const MmsDx12ViewportFrameV1*, MmsDx12EffectClocksV1*);
} MmsDx12ViewportApiV1_11;

/* The scene's geometry writes up to four single-sample color surfaces.
   An empty color 0 or depth retains the host surface. An empty auxiliary
   slot is unbound. All colors must have the same extent, and depth must
   cover it. Supply color resources in PIXEL_SHADER_RESOURCE |
   NON_PIXEL_SHADER_RESOURCE and depth in DEPTH_WRITE. The host retains
   the resources and heaps and restores those states before postprocess.
   Effects can clear the supplied surfaces while recording preprocess. */
typedef struct MmsDx12SceneTargetsV1 {
    MmsHeader h;
    uint32_t colorCount;
    MmsDx12GeometrySurfaceV1 colors[4], depth;
} MmsDx12SceneTargetsV1;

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
#pragma pack(pop)

#endif
