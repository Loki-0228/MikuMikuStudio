#ifndef MMS_DX9_MATERIAL_H
#define MMS_DX9_MATERIAL_H

#include "plugin.h"
#include "scene.h"
#include "mme_material.h"
#include <d3d9.h>

#define MMS_DX9_MATERIAL_SERVICE "mms.render.dx9.material"
#define MMS_DX9_DRAW_OBJECT 0u
#define MMS_DX9_DRAW_OBJECT_SS 1u
#define MMS_DX9_DRAW_EDGE 2u
#define MMS_DX9_DRAW_SHADOW 3u
#define MMS_DX9_DRAW_ZPLOT 4u
/* mmeFlags: for a live model edge, submit can apply the host's selected hull
   to stock vertex processing. An effect may call it inside its own pass. */
#define MMS_DX9_HOST_OUTLINE_VERTEX 256u

typedef struct MmsDx9SceneObjectV1 {
    const wchar_t* sourcePath;
    uint32_t kind; /* MMS_OBJECT_MODEL or MMS_OBJECT_ACCESSORY */
    uint32_t slot;
    int32_t order;
} MmsDx9SceneObjectV1;

typedef struct MmsDx9GeometryV1 {
    IUnknown* mesh;
    UINT subset;
    D3DPRIMITIVETYPE primitiveType;
    INT baseVertexIndex;
    UINT minimumVertex, vertexCount, startIndex, primitiveCount;
} MmsDx9GeometryV1;

/* Unified V1.0 DX9 material draw record. */
typedef struct MmsDx9MaterialDrawV1 {
    MmsHeader h;
    IDirect3DDevice9* device;
    const wchar_t* projectPath;
    uint64_t deviceGeneration, frameSerial;
    const MmsDx9SceneObjectV1* objects;
    uint32_t objectCount, objectIndex, subset, mode;
    float frameSeconds;
    float lightDirection[3];
    float lightViewProjection[16];
    void* context;
    HRESULT (MMS_CALL *submit)(void*);
    D3DCOLOR clearColor;
    const MmsDx9GeometryV1* geometry;
    float edgeColor[4];
    float toonColor[4];
    float specularPower;
    D3DMATERIAL9 material;
    D3DMATRIX objectWorld;
    MmsMmeMaterialColorsV1 mmeColors;
    uint32_t hasHostEdgeColor;
    uint32_t mmeFlags; /* MMS_MME_* values captured before material replacement. */
    uint32_t baseTextureStage, sphereTextureStage; /* UINT32_MAX when unbound. */
    MmsMmeDrawCountsV1 counts;
    float textureModulation[4][4]; /* Indexed by MMS_MME_* texture factors. */
    uint32_t useModelShaderModulation;
    /* Batched shadow subset count, material revision, and extensible queryData (V1.0 flattened). */
    uint32_t subsetCount;
    uint32_t materialRevision;
    void* dataContext;
    MmsResult (MMS_CALL *queryData)(void* dataContext, MmsString dataId,
        void* outStruct, uint32_t outSize);
} MmsDx9MaterialDrawV1;

typedef MmsResult (MMS_CALL *MmsDx9MaterialRecordV1)(void*, const MmsDx9MaterialDrawV1*);

typedef struct MmsDx9BackgroundDrawV1 {
    MmsHeader h;
    IDirect3DDevice9* device;
    MmsDx9GeometryV1 geometry;
    uint32_t indexed;
} MmsDx9BackgroundDrawV1;

typedef MmsResult (MMS_CALL *MmsDx9BackgroundRecordV1)(void*, const MmsDx9BackgroundDrawV1*);

typedef struct MmsDx9ClearV1 {
    MmsHeader h;
    IDirect3DDevice9* device;
    const D3DRECT* rectangles;
    DWORD rectCount, flags;
    D3DCOLOR color;
    float depth;
    DWORD stencil;
    uint32_t mainTarget;
} MmsDx9ClearV1;

typedef MmsResult (MMS_CALL *MmsDx9ClearRecordV1)(void*, const MmsDx9ClearV1*);

/* Unified V1.0 DX9 material service table. */
typedef struct MmsDx9MaterialApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setRecorder)(void*, MmsDx9MaterialRecordV1, void*);
    MmsResult (MMS_CALL *setBackgroundRecorder)(void*, MmsDx9BackgroundRecordV1, void*);
    MmsResult (MMS_CALL *setClearRecorder)(void*, MmsDx9ClearRecordV1, void*);
} MmsDx9MaterialApiV1;

#define MMS_DX9_SCENE_SERVICE "mms.render.dx9.scene"
#define MMS_DX9_SCENE_BEGIN 0u
#define MMS_DX9_SCENE_FINISH 1u
#define MMS_DX9_SCENE_PREPARE_OFFSCREEN 2u
#define MMS_DX9_SCENE_OFFSCREEN_BEGIN 3u
#define MMS_DX9_SCENE_OFFSCREEN_FINISH 4u
#define MMS_DX9_SCENE_CAPTURE_FRAME 5u
#define MMS_DX9_SCENE_CAPTURE_CARRIERS 6u
#define MMS_DX9_SCENE_GEOMETRY_BEGIN 7u
#define MMS_DX9_SCENE_FRAME_FINISH 8u
#define MMS_DX9_SCENE_MAX_OFFSCREEN_TURNS 256u

typedef struct MmsDx9EffectObjectV1 {
    uint64_t identity;
    uint32_t materialCount, boneCount, morphCount;
    int32_t drawOrder;
    uint32_t parentObjectIndex, parentBone; /* UINT32_MAX when unparented. */
    D3DMATRIX accessoryWorld;
    float position[3], rotation[3], scale, opacity;
} MmsDx9EffectObjectV1;

typedef struct MmsDx9EffectInputsV1 {
    void* context;
    IUnknown* stockEffect; /* ID3DXEffect */
    uint32_t editMode, englishNames;
    MmsResult (MMS_CALL *readObject)(void*, uint32_t objectIndex, MmsDx9EffectObjectV1*);
    MmsResult (MMS_CALL *readMaterial)(void*, uint32_t objectIndex, uint32_t subset, D3DMATERIAL9*);
    MmsResult (MMS_CALL *readBone)(void*, uint32_t objectIndex, uint32_t bone, const char** name, D3DMATRIX* world);
    MmsResult (MMS_CALL *readMorph)(void*, uint32_t objectIndex, uint32_t morph, const char** name, float* value);
} MmsDx9EffectInputsV1;

/* Unified V1.0 DX9 scene frame payload. */
typedef struct MmsDx9SceneFrameV1 {
    MmsHeader h;
    IDirect3DDevice9* device;
    const wchar_t* projectPath;
    uint64_t deviceGeneration, frameSerial;
    const MmsDx9SceneObjectV1* objects;
    const uint8_t* visible;
    uint32_t objectCount;
    float frameSeconds; /* Signed timeline position in seconds. */
    float lightDirection[3];
    float lightViewProjection[16];
    D3DCOLOR clearColor;
    float clocks[4];
    uint32_t remainingGeometryReplays;
    void* replayContext;
    MmsResult (MMS_CALL *setGeometryReplays)(void* replayContext, uint32_t count);
    MmsDx9EffectInputsV1 inputs;
    MmsResult (MMS_CALL *readMaterialName)(void*, uint32_t objectIndex, uint32_t subset,
                                          uint32_t english, const wchar_t** name);
} MmsDx9SceneFrameV1;

typedef MmsResult (MMS_CALL *MmsDx9SceneRecordV1)(void*, const MmsDx9SceneFrameV1*, uint32_t phase);

/* Unified V1.0 DX9 scene service table. */
typedef struct MmsDx9SceneApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setRecorder)(void*, MmsDx9SceneRecordV1, void*);
    MmsResult (MMS_CALL *setFrameCapture)(void* context, uint32_t enabled);
    MmsResult (MMS_CALL *setCarrierCapture)(void* context, uint32_t enabled);
    MmsResult (MMS_CALL *setFrameLifecycle)(void* context, uint32_t enabled);
    MmsResult (MMS_CALL *setEffectInputs)(void* context, uint32_t enabled);
    MmsResult (MMS_CALL *setMaterialNames)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1;

#endif
