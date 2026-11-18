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
#pragma pack(pop)

#endif
