#ifndef MMS_DX12_MATERIAL_H
#define MMS_DX12_MATERIAL_H

#include "dx12_viewport.h"

#define MMS_DX12_MATERIAL_SERVICE "mms.render.dx12.material"
#define MMS_DX12_MATERIAL_TRANSPARENT_PASS 1u
#define MMS_DX12_MATERIAL_SCENE_TARGETS 2u
#define MMS_DX12_MATERIAL_SOURCE_VERTEX_REGISTER 62u

#pragma pack(push, 8)
/* Unified V1.0 DX12 material draw selection payload. */
typedef struct MmsDx12MaterialDrawV1 {
    MmsHeader h;
    uint64_t deviceGeneration;
    ID3D12Device* device;
    const wchar_t* projectPath;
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
    /* Extensible on-demand material data query (V1.0 flattened). */
    void* dataContext;
    MmsResult (MMS_CALL *queryData)(void* dataContext, MmsString dataId,
        void* outStruct, uint32_t outSize);
} MmsDx12MaterialDrawV1;

typedef MmsResult (MMS_CALL *MmsDx12MaterialSelectV1)(
    void* user, const MmsDx12MaterialDrawV1* draw, ID3D12PipelineState** replacement);

/* Unified V1.0 DX12 material service table. */
typedef struct MmsDx12MaterialApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setSelector)(void* context, MmsDx12MaterialSelectV1 select, void* user);
    MmsResult (MMS_CALL *requestRedraw)(void* context);
} MmsDx12MaterialApiV1;
#pragma pack(pop)

#endif
