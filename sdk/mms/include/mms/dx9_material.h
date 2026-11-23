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

typedef struct MmsDx9SceneObjectV1 {
    const wchar_t* sourcePath;
    uint32_t kind; /* MMS_OBJECT_MODEL or MMS_OBJECT_ACCESSORY */
    uint32_t slot;
    int32_t order;
} MmsDx9SceneObjectV1;

/* The optional retained-draw description for scene FX carriers. mesh is
 * a borrowed ID3DXMesh when the host submits DrawSubset; otherwise the
 * indexed primitive uses the vertex/index bindings active at the callback. */
typedef struct MmsDx9GeometryV1 {
    IUnknown* mesh;
    UINT subset;
    D3DPRIMITIVETYPE primitiveType;
    INT baseVertexIndex;
    UINT minimumVertex, vertexCount, startIndex, primitiveCount;
} MmsDx9GeometryV1;

/* All pointers are borrowed for the callback on the UI/render thread.
 * The host's vertex declaration, streams and textures are already bound.
 * submit replays this material's geometry with the current device state.
 * Restore modified device state before returning. MMS_OK consumes the draw,
 * even when submit was omitted for a hidden assignment. A declined draw
 * goes to the stock renderer only if submit has not yet been called. */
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
    D3DCOLOR clearColor; /* minor 1: the clear color of the active scene */
    const MmsDx9GeometryV1* geometry; /* minor 2: borrowed during Record */
} MmsDx9MaterialDrawV1;

#define MMS_DX9_MATERIAL_EDGE_COLOR_MINOR 3u
typedef struct MmsDx9MaterialDrawV1_3 {
    MmsDx9MaterialDrawV1 draw;
    float edgeColor[4]; /* The host shader's EgColor for this outline draw. */
} MmsDx9MaterialDrawV1_3;

#define MMS_DX9_MATERIAL_SHADER_VALUES_MINOR 4u
typedef struct MmsDx9MaterialDrawV1_4 {
    MmsDx9MaterialDrawV1_3 outline;
    /* Valid for OBJECT_SS. Fixed-function draws still use the live device. */
    float toonColor[4];
    float specularPower;
} MmsDx9MaterialDrawV1_4;

#define MMS_DX9_MATERIAL_AUTHORED_COLOR_MINOR 5u
typedef struct MmsDx9MaterialDrawV1_5 {
    MmsDx9MaterialDrawV1_4 shader;
    /* Authored/evaluated material, in the same layout as the exported MME subset material. */
    D3DMATERIAL9 material;
} MmsDx9MaterialDrawV1_5;

#define MMS_DX9_MATERIAL_ZPLOT_DRAW_MINOR 6u
typedef struct MmsDx9MaterialDrawV1_6 {
    MmsDx9MaterialDrawV1_5 authored;
    /* Valid for ZPLOT. Vertex positions for models are already in object space
     * of the scene, so only accessories have a separate placement matrix. */
    D3DMATRIX objectWorld;
} MmsDx9MaterialDrawV1_6;

#define MMS_DX9_MATERIAL_MME_COLORS_MINOR 7u
typedef struct MmsDx9MaterialDrawV1_7 {
    MmsDx9MaterialDrawV1_6 depth;
    MmsMmeMaterialColorsV1 mmeColors;
    uint32_t hasHostEdgeColor;
} MmsDx9MaterialDrawV1_7;

#define MMS_DX9_MATERIAL_MME_FLAGS_MINOR 8u
typedef struct MmsDx9MaterialDrawV1_8 {
    MmsDx9MaterialDrawV1_7 colors;
    uint32_t mmeFlags; /* MMS_MME_* values captured before the material replacement. */
    uint32_t baseTextureStage, sphereTextureStage; /* UINT32_MAX when unbound. */
} MmsDx9MaterialDrawV1_8;

#define MMS_DX9_MATERIAL_MME_COUNTS_MINOR 9u
typedef struct MmsDx9MaterialDrawV1_9 {
    MmsDx9MaterialDrawV1_8 flags;
    MmsMmeDrawCountsV1 counts;
    /* Legacy names read the retained snapshot. The matching semantics use
       these values only during a model draw with a host shader installed. */
    float textureModulation[4][4]; /* Indexed by MMS_MME_* texture factors. */
    uint32_t useModelShaderModulation;
} MmsDx9MaterialDrawV1_9;

typedef MmsResult (MMS_CALL *MmsDx9MaterialRecordV1)(void*, const MmsDx9MaterialDrawV1*);

/* Registering through material service 1.1 opts in to the separate ZPLOT mode. */
#define MMS_DX9_MATERIAL_ZPLOT_SERVICE_MINOR 1u
#define MMS_DX9_MATERIAL_MME_COLORS_SERVICE_MINOR 2u
#define MMS_DX9_MATERIAL_MME_FLAGS_SERVICE_MINOR 3u
#define MMS_DX9_MATERIAL_MME_COUNTS_SERVICE_MINOR 4u
typedef struct MmsDx9MaterialApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setRecorder)(void*, MmsDx9MaterialRecordV1, void*);
} MmsDx9MaterialApiV1;

#define MMS_DX9_MATERIAL_BACKGROUND_SERVICE_MINOR 5u

/* A host background draw with its live device bindings. For non-indexed draws,
 * geometry.startIndex is the start vertex. No mesh or material is attached. */
typedef struct MmsDx9BackgroundDrawV1 {
    MmsHeader h;
    IDirect3DDevice9* device;
    MmsDx9GeometryV1 geometry;
    uint32_t indexed;
} MmsDx9BackgroundDrawV1;

typedef MmsResult (MMS_CALL *MmsDx9BackgroundRecordV1)(void*, const MmsDx9BackgroundDrawV1*);

typedef struct MmsDx9MaterialApiV1_5 {
    MmsDx9MaterialApiV1 base;
    /* Only the active material provider receives these draws, during geometry
     * traversal. MMS_OK consumes a draw, including a draw retained for replay. */
    MmsResult (MMS_CALL *setBackgroundRecorder)(void*, MmsDx9BackgroundRecordV1, void*);
} MmsDx9MaterialApiV1_5;

#define MMS_DX9_MATERIAL_CLEAR_SERVICE_MINOR 6u

/* The device, active target and rectangle list are borrowed for the callback.
 * mainTarget is set for a color clear of the host's primary scene target.
 * The primary clear is offered before BeginScene, including the first frame. */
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

/* MMS_OK consumes the clear. Other results leave it to the host. A provider
 * that consumes the primary clear must accept the frame and initialize its
 * chosen targets. Provider-owned device calls do not enter this callback. */
typedef MmsResult (MMS_CALL *MmsDx9ClearRecordV1)(void*, const MmsDx9ClearV1*);

typedef struct MmsDx9MaterialApiV1_6 {
    MmsDx9MaterialApiV1_5 background;
    MmsResult (MMS_CALL *setClearRecorder)(void*, MmsDx9ClearRecordV1, void*);
} MmsDx9MaterialApiV1_6;

#define MMS_DX9_SCENE_SERVICE "mms.render.dx9.scene"
#define MMS_DX9_SCENE_BEGIN 0u
#define MMS_DX9_SCENE_FINISH 1u
#define MMS_DX9_SCENE_PREPARE_OFFSCREEN 2u
#define MMS_DX9_SCENE_OFFSCREEN_BEGIN 3u
#define MMS_DX9_SCENE_OFFSCREEN_FINISH 4u
#define MMS_DX9_SCENE_CAPTURE_FRAME 5u
#define MMS_DX9_SCENE_FRAME_CAPTURE_MINOR 1u
#define MMS_DX9_SCENE_CAPTURE_CARRIERS 6u
#define MMS_DX9_SCENE_CARRIER_CAPTURE_MINOR 2u
#define MMS_DX9_SCENE_GEOMETRY_BEGIN 7u
#define MMS_DX9_SCENE_FRAME_FINISH 8u
#define MMS_DX9_SCENE_FRAME_LIFECYCLE_SERVICE_MINOR 3u
#define MMS_DX9_SCENE_MAX_OFFSCREEN_TURNS 256u

/* Paired on the render thread inside BeginScene/EndScene. BEGIN runs after the
 * host's shadow map and before visible geometry. The scene pass may bind its
 * own targets across that geometry, then restore them during FINISH before
 * capture and overlays. Minor 1 adds PREPARE_OFFSCREEN before BEGIN. Each
 * OFFSCREEN_BEGIN returning MMS_OK requests one geometry replay followed by
 * OFFSCREEN_FINISH. Other results stop the replay sequence. The object and
 * visibility arrays retain the same order for all phases of a frame. */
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
} MmsDx9SceneFrameV1;

#define MMS_DX9_SCENE_CLOCKS_MINOR 3u
typedef struct MmsDx9SceneFrameV1_3 {
    MmsDx9SceneFrameV1 frame;
    /* CAPTURE_FRAME only. TIME, ELAPSEDTIME, TIME2, ELAPSEDTIME2 in seconds.
       TIME2 is a signed position. ELAPSEDTIME2 is negative on backward seeks.
       During export, TIME and TIME2 are the output frame's timeline position.
       The first output frame starts with ELAPSEDTIME = 1/30 and
       ELAPSEDTIME2 = 0. Later output frames use the timeline difference.
       Repeated render samples of one output frame share the same values. */
    float clocks[4];
} MmsDx9SceneFrameV1_3;

#define MMS_DX9_SCENE_FRAME_LIFECYCLE_MINOR 4u
typedef struct MmsDx9SceneFrameV1_4 {
    MmsDx9SceneFrameV1_3 timing;
    /* At GEOMETRY_BEGIN this is the number still pending after this traversal.
       At CAPTURE_FRAME the value includes the first traversal. */
    uint32_t remainingGeometryReplays;
    void* replayContext;
    /* Borrowed for CAPTURE_FRAME. The host uses count if that callback returns MMS_OK. */
    MmsResult (MMS_CALL *setGeometryReplays)(void* replayContext, uint32_t count);
} MmsDx9SceneFrameV1_4;

#define MMS_DX9_SCENE_EFFECT_INPUTS_MINOR 5u
#define MMS_DX9_SCENE_EFFECT_INPUTS_SERVICE_MINOR 4u

typedef struct MmsDx9EffectObjectV1 {
    uint64_t identity; /* Stable until the object is replaced or the scene is reset. */
    uint32_t materialCount, boneCount, morphCount;
    int32_t drawOrder; /* One-based, negative for accessories drawn before models. */
    uint32_t parentObjectIndex, parentBone; /* UINT32_MAX when unparented. */
    D3DMATRIX accessoryWorld;
    float position[3], rotation[3], scale, opacity;
} MmsDx9EffectObjectV1;

/* Inputs and read callbacks are valid on the render thread from CAPTURE_FRAME
 * through FRAME_FINISH, including material callbacks. Returned names are
 * borrowed in the callback. objectIndex refers to the frame objects array.
 * Bone and morph control names use the original MME byte encoding. */
typedef struct MmsDx9EffectInputsV1 {
    void* context;
    IUnknown* stockEffect; /* ID3DXEffect */
    uint32_t editMode, englishNames;
    MmsResult (MMS_CALL *readObject)(void*, uint32_t objectIndex, MmsDx9EffectObjectV1*);
    MmsResult (MMS_CALL *readMaterial)(void*, uint32_t objectIndex, uint32_t subset, D3DMATERIAL9*);
    MmsResult (MMS_CALL *readBone)(void*, uint32_t objectIndex, uint32_t bone, const char** name, D3DMATRIX* world);
    MmsResult (MMS_CALL *readMorph)(void*, uint32_t objectIndex, uint32_t morph, const char** name, float* value);
} MmsDx9EffectInputsV1;

typedef struct MmsDx9SceneFrameV1_5 {
    MmsDx9SceneFrameV1_4 lifecycle;
    MmsDx9EffectInputsV1 inputs;
} MmsDx9SceneFrameV1_5;

#define MMS_DX9_SCENE_MATERIAL_NAMES_MINOR 6u
#define MMS_DX9_SCENE_MATERIAL_NAMES_SERVICE_MINOR 5u
typedef struct MmsDx9SceneFrameV1_6 {
    MmsDx9SceneFrameV1_5 effect;
    /* Object subset names. Returned UTF-16 text is borrowed until the next
       call to readMaterialName or the end of the frame, whichever comes first. */
    MmsResult (MMS_CALL *readMaterialName)(void*, uint32_t objectIndex, uint32_t subset,
                                          uint32_t english, const wchar_t** name);
} MmsDx9SceneFrameV1_6;

typedef MmsResult (MMS_CALL *MmsDx9SceneRecordV1)(void*, const MmsDx9SceneFrameV1*, uint32_t phase);

typedef struct MmsDx9SceneApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *setRecorder)(void*, MmsDx9SceneRecordV1, void*);
} MmsDx9SceneApiV1;

typedef struct MmsDx9SceneApiV1_1 {
    MmsDx9SceneApiV1 base;
    /* Opt in to CAPTURE_FRAME, after BeginScene and before any shadow or geometry draw. */
    MmsResult (MMS_CALL *setFrameCapture)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1_1;

typedef struct MmsDx9SceneApiV1_2 {
    MmsDx9SceneApiV1_1 frame;
    /* CAPTURE_CARRIERS runs after shadow depth and before PREPARE_OFFSCREEN.
     * Return MMS_OK to request a state-only geometry traversal. The material
     * recorder captures state without invoking submit during this traversal.
     * The host restores device state before PREPARE_OFFSCREEN. */
    MmsResult (MMS_CALL *setCarrierCapture)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1_2;

typedef struct MmsDx9SceneApiV1_3 {
    MmsDx9SceneApiV1_2 carriers;
    /* Opt in to CAPTURE_FRAME, GEOMETRY_BEGIN and FRAME_FINISH with payload 1.4.
       The host draws one traversal per request before composition and calls
       FRAME_FINISH before capture. A declined CAPTURE_FRAME uses stock drawing.
       Scene BEGIN/FINISH and separate offscreen replay phases are omitted in this mode. */
    MmsResult (MMS_CALL *setFrameLifecycle)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1_3;

typedef struct MmsDx9SceneApiV1_4 {
    MmsDx9SceneApiV1_3 lifecycle;
    /* Opt in to payload 1.5 for a recorder using the frame lifecycle. */
    MmsResult (MMS_CALL *setEffectInputs)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1_4;

typedef struct MmsDx9SceneApiV1_5 {
    MmsDx9SceneApiV1_4 effect;
    /* Request payload 1.6 when the lifecycle and effect inputs are enabled. */
    MmsResult (MMS_CALL *setMaterialNames)(void* context, uint32_t enabled);
} MmsDx9SceneApiV1_5;

#endif
