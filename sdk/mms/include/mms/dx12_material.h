#ifndef MMS_DX12_MATERIAL_H
#define MMS_DX12_MATERIAL_H

#include "dx12_viewport.h"

#define MMS_DX12_MATERIAL_SERVICE "mms.render.dx12.material"
#define MMS_DX12_MATERIAL_TRANSPARENT_PASS 1u
/* Auxiliary outputs belong to the supplied scene target set. */
#define MMS_DX12_MATERIAL_SCENE_TARGETS 2u
#define MMS_DX12_MATERIAL_PROGRAM_MINOR 1u
#define MMS_DX12_MATERIAL_SCRIPT_MINOR 2u
#define MMS_DX12_MATERIAL_UNIFORMS_MINOR 3u
#define MMS_DX12_MATERIAL_DRAW_STATE_MINOR 4u
#define MMS_DX12_MATERIAL_ZPLOT_MINOR 5u
#define MMS_DX12_MATERIAL_GPU_UNIFORMS_MINOR 6u
#define MMS_DX12_MATERIAL_TEXTURE_MODULATION_MINOR 7u
#define MMS_DX12_MATERIAL_EDGE_COLOR_MINOR 8u
#define MMS_DX12_MATERIAL_GROUND_SHADOW_COLOR_MINOR 9u
#define MMS_DX12_MATERIAL_MME_COLORS_MINOR 10u
#define MMS_DX12_MATERIAL_MME_COUNTS_MINOR 11u
#define MMS_DX12_MATERIAL_MME_MODULATION_MINOR 12u
/* Same table as 1.12, with AUTO_MIPS geometry script flags. */
#define MMS_DX12_MATERIAL_SCRIPT_COLOR_MIPS_MINOR 13u
/* Same table as 1.13, with the LEGACY_PIXEL_CENTER buffer draw flag. */
#define MMS_DX12_MATERIAL_SCRIPT_PIXEL_CENTER_MINOR 14u
/* Same table as 1.14, with TEXCOORD7 reflection and TEXCOORD8 sphere coordinates from the stock VS. */
#define MMS_DX12_MATERIAL_GENERATED_TEXCOORDS_MINOR 15u
/* Same table as 1.15, with four-component additional UVs at TEXCOORD1 and TEXCOORD9–11. */
#define MMS_DX12_MATERIAL_ADDITIONAL_UVS_MINOR 16u
/* Same table as 1.16, with the view-space directional light at c48 in the draw constants. */
#define MMS_DX12_MATERIAL_FIXED_LIGHT_MINOR 17u
/* Same table as 1.17, with fixed transforms and source geometry shader bindings. */
#define MMS_DX12_MATERIAL_FIXED_TRANSFORMS_MINOR 18u
/* Same table as 1.18, with LEGACY_PIXEL_CENTER on indexed geometry draws. */
#define MMS_DX12_MATERIAL_GEOMETRY_PIXEL_CENTER_MINOR 19u
#define MMS_DX12_MATERIAL_EXTENDED_SCRIPT_MINOR 20u
#define MMS_DX12_MATERIAL_SOURCE_VERTEX_REGISTER 62u

#pragma pack(push, 8)
typedef struct MmsDx12MaterialDrawV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    ID3D12Device* device;
    const wchar_t* projectPath;
    MmsDx12ViewportMaterialIdentityV1 identity;
    MmsDx12ViewportMaterialV1 material;
    /* Copy the description and replace PS. All the description's pointers
       and material data are borrowed for the selector call. */
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC* pipeline;
    uint32_t flags, reserved;
} MmsDx12MaterialDrawV1;

typedef struct MmsDx12MaterialDrawV1_1 {
    MmsDx12MaterialDrawV1 base;
    MmsDx12GeometryProgramV1 program;
} MmsDx12MaterialDrawV1_1;

typedef struct MmsDx12MaterialDrawV1_2 {
    MmsDx12MaterialDrawV1_1 program;
    MmsDx12GeometryScriptV1 script;
} MmsDx12MaterialDrawV1_2;

typedef struct MmsDx12MaterialDrawV1_3 {
    MmsDx12MaterialDrawV1_2 script;
    MmsDx12GeometryUniformsV1 uniforms;
} MmsDx12MaterialDrawV1_3;

/* Sent for projected ground shadows, with mode SHADOW. The host also uses
   this selector for regular draws with their original request prefixes. */
typedef struct MmsDx12MaterialDrawV1_4 {
    MmsDx12MaterialDrawV1_3 uniforms;
    MmsDx12GeometryDrawStateV1 state;
} MmsDx12MaterialDrawV1_4;

typedef struct MmsDx12MaterialDrawV1_6 {
    MmsDx12MaterialDrawV1_4 drawState;
    MmsDx12GeometryGpuUniformsV1 gpu;
} MmsDx12MaterialDrawV1_6;

typedef struct MmsDx12MaterialDrawV1_7 {
    MmsDx12MaterialDrawV1_6 geometry;
    MmsDx12TextureModulationV1 modulation;
} MmsDx12MaterialDrawV1_7;

typedef struct MmsDx12MaterialDrawV1_8 {
    MmsDx12MaterialDrawV1_7 material;
    float edgeColor[4]; /* Host edge color, valid only in mode EDGE. */
} MmsDx12MaterialDrawV1_8;

typedef struct MmsDx12MaterialDrawV1_9 {
    MmsDx12MaterialDrawV1_8 outline;
    float groundShadowColor[4]; /* Host MME color, valid only in mode SHADOW. */
} MmsDx12MaterialDrawV1_9;

typedef struct MmsDx12MaterialDrawV1_10 {
    MmsDx12MaterialDrawV1_9 ground;
    MmsMmeMaterialColorsV1 mmeColors;
} MmsDx12MaterialDrawV1_10;

typedef struct MmsDx12MaterialDrawV1_11 {
    MmsDx12MaterialDrawV1_10 colors;
    MmsMmeDrawCountsV1 counts;
} MmsDx12MaterialDrawV1_11;

typedef struct MmsDx12MaterialDrawV1_12 {
    MmsDx12MaterialDrawV1_11 counts;
    MmsDx12MmeTextureModulationV1 mmeModulation;
} MmsDx12MaterialDrawV1_12;

typedef struct MmsDx12MaterialDrawV1_20 {
    MmsDx12MaterialDrawV1_12 modulation;
    MmsDx12GeometrySubmitExtendedV1 submitExtended;
} MmsDx12MaterialDrawV1_20;

/* On MMS_OK, transfer one reference to a pipeline created on draw->device.
   Preserve the supplied root layout, blend, raster, depth and target state.
   Leave *replacement null and return MMS_E_NOT_FOUND to decline the draw. */
typedef MmsResult (MMS_CALL *MmsDx12MaterialSelectV1)(
    void* user, const MmsDx12MaterialDrawV1* draw, ID3D12PipelineState** replacement);

typedef struct MmsDx12MaterialApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setSelector)(void* context, MmsDx12MaterialSelectV1 select, void* user);
    /* UI thread, outside material selection. Refreshes the preview only. */
    MmsResult (MMS_CALL *requestRedraw)(void* context);
} MmsDx12MaterialApiV1;

typedef struct MmsDx12MaterialApiV1_1 {
    MmsDx12MaterialApiV1 base;
    MmsResult (MMS_CALL *setProgramSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_1;

typedef struct MmsDx12MaterialApiV1_2 {
    MmsDx12MaterialApiV1_1 program;
    MmsResult (MMS_CALL *setScriptSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_2;

typedef struct MmsDx12MaterialApiV1_3 {
    MmsDx12MaterialApiV1_2 script;
    MmsResult (MMS_CALL *setUniformSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_3;

typedef struct MmsDx12MaterialApiV1_4 {
    MmsDx12MaterialApiV1_3 uniforms;
    MmsResult (MMS_CALL *setDrawStateSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_4;

/* Opt in to ZPLOT draw requests before preprocess. Those use the V1_3
   payload with a single R32_FLOAT color target and a separate depth surface. */
typedef struct MmsDx12MaterialApiV1_5 {
    MmsDx12MaterialApiV1_4 drawState;
    MmsResult (MMS_CALL *setZPlotSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_5;

typedef struct MmsDx12MaterialApiV1_6 {
    MmsDx12MaterialApiV1_5 zplot;
    MmsResult (MMS_CALL *setGpuUniformSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_6;

typedef struct MmsDx12MaterialApiV1_7 {
    MmsDx12MaterialApiV1_6 gpu;
    MmsResult (MMS_CALL *setTextureModulationSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_7;

typedef struct MmsDx12MaterialApiV1_8 {
    MmsDx12MaterialApiV1_7 modulation;
    MmsResult (MMS_CALL *setEdgeColorSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_8;

typedef struct MmsDx12MaterialApiV1_9 {
    MmsDx12MaterialApiV1_8 outline;
    MmsResult (MMS_CALL *setGroundShadowColorSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_9;

typedef struct MmsDx12MaterialApiV1_10 {
    MmsDx12MaterialApiV1_9 ground;
    MmsResult (MMS_CALL *setMmeColorsSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_10;
typedef struct MmsDx12MaterialApiV1_11 {
    MmsDx12MaterialApiV1_10 colors;
    MmsResult (MMS_CALL *setMmeCountsSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_11;
typedef struct MmsDx12MaterialApiV1_12 {
    MmsDx12MaterialApiV1_11 counts;
    MmsResult (MMS_CALL *setMmeModulationSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_12;
typedef struct MmsDx12MaterialApiV1_20 {
    MmsDx12MaterialApiV1_12 modulation;
    MmsResult (MMS_CALL *setExtendedScriptSelector)(void*, MmsDx12MaterialSelectV1, void*);
} MmsDx12MaterialApiV1_20;
#pragma pack(pop)

#endif
