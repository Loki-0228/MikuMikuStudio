#ifndef MMS_UI_WORKSPACE_H
#define MMS_UI_WORKSPACE_H
#include "ui_input.h"
#include "ui_paint.h"
#include "ui_curve.h"

#define MMS_UI_WORKSPACE_SERVICE "mms.ui.workspace"
#define MMS_UI_CANVAS_GEOMETRY_SERVICE "mms.ui.canvas.geometry"
#define MMS_UI_CANVAS_MAP_PREVIEW 1u
#define MMS_UI_CANVAS_AVAILABLE 1u
#define MMS_UI_CANVAS_OWNED 2u
#define MMS_UI_CANVAS_OCCUPIED 3u
#define MMS_UI_CANVAS_DISABLED 4u
/* Slot-scoped semantic part IDs for the three native timeline canvases. */
#define MMS_UI_TIMELINE_PART_PLAYHEAD 0x101u
#define MMS_UI_TIMELINE_PART_PLAYHEAD_LINE 0x102u
#define MMS_UI_TIMELINE_PART_RULER_TRACK 0x103u
#define MMS_UI_TIMELINE_PART_GRID_PLAYHEAD 0x201u
#define MMS_UI_TIMELINE_PART_SELECTION_BOX 0x202u
#define MMS_UI_TIMELINE_PART_ANCHOR_KEY 0x203u
#define MMS_UI_TIMELINE_PART_DRAG_PREVIEW 0x204u
#define MMS_UI_TIMELINE_PART_ACTIVE_TRACK 0x301u
#define MMS_UI_TIMELINE_PART_TRACK_HEADER 0x302u
/* Native layout region bits for L2 panel hiding and space release. */
#define MMS_UI_WORKSPACE_REGION_SIDEBAR 1u
#define MMS_UI_WORKSPACE_REGION_BOTTOM 2u
/* L2 floating window creation flags. */
#define MMS_UI_FLOATING_RESIZABLE 1u
#define MMS_UI_FLOATING_TOOL_WINDOW 2u
#define MMS_UI_FLOATING_PER_MONITOR_DPI 4u
#define MMS_UI_FLOATING_HIDDEN 8u
#define MMS_UI_FLOATING_DEFAULT_POS 16u
/* L2 floating window state flags returned by queryFloatingWindow. */
#define MMS_UI_FLOATING_STATE_VISIBLE 1u
#define MMS_UI_FLOATING_STATE_PER_MONITOR_V2 2u
/* L2 floating window bounds update flags for setFloatingBounds. */
#define MMS_UI_FLOATING_BOUNDS_POS 1u
#define MMS_UI_FLOATING_BOUNDS_SIZE 2u
/* L2 workspace preset limits. */
#define MMS_UI_WORKSPACE_PRESET_NAME_MAX 64u
#define MMS_UI_WORKSPACE_PRESET_MAX_COUNT 32u
#define MMS_UI_WORKSPACE_PRESET_MAX_JSON 262144u
/* L2 dock / split / tab-group tree node kinds, zones, flags and limits. */
#define MMS_UI_DOCK_NODE_SPLIT 1u
#define MMS_UI_DOCK_NODE_TAB_GROUP 2u
#define MMS_UI_DOCK_NODE_PANEL 3u
#define MMS_UI_DOCK_SPLIT_HORIZONTAL 0u
#define MMS_UI_DOCK_SPLIT_VERTICAL 1u
#define MMS_UI_DOCK_ZONE_LEFT 1u
#define MMS_UI_DOCK_ZONE_RIGHT 2u
#define MMS_UI_DOCK_ZONE_TOP 3u
#define MMS_UI_DOCK_ZONE_BOTTOM 4u
#define MMS_UI_DOCK_ZONE_CENTER 5u
#define MMS_UI_DOCK_NODE_FLAG_PINNED 1u
#define MMS_UI_DOCK_NODE_FLAG_TOMBSTONE 2u
#define MMS_UI_DOCK_NODE_FLAG_CLOSABLE 4u
#define MMS_UI_DOCK_MAX_NODES 128u
#define MMS_UI_DOCK_ID_MAX 64u

#pragma pack(push, 8)
/* Query with a current target and geometry revision. Only the owning
   instance receives a nonzero region. A disabled target cannot be mounted. */
typedef struct MmsUiCanvasStateV1 {
    MmsHeader h;
    uint64_t contentRevision;
    uint32_t status, reserved;
    MmsHandle region;
} MmsUiCanvasStateV1;

/* A semantic part of the current frame. For an interpolation plot, id is
   MMS_UI_CURVE_FIRST or MMS_UI_CURVE_SECOND. Hit rectangles are half-open
   local DIPs and contain center. IDs must be unique within a frame.
   Queries omit centers outside the visible clip and trim hit rectangles
   to the visible part of the canvas without moving their centers. */
typedef struct MmsUiCanvasPartV1 {
    uint32_t id, reserved;
    MmsUiGeometryPointV1 center;
    double left, top, right, bottom;
} MmsUiCanvasPartV1;

/* Publish pixels and their optional parts together. All data is borrowed
   only for this call. Zero parts clears the semantic map for this frame. */
typedef struct MmsUiCanvasFrameV1 {
    MmsHeader h;
    MmsUiPaintListV1 paint;
    uint64_t contentRevision;
    const MmsUiCanvasPartV1* parts;
    uint32_t partCount, reserved;
} MmsUiCanvasFrameV1;

/* No lease, window, callback or region is exposed. Each accepted change
   of presentation, including a return from preview, has a new revision. */
typedef struct MmsUiCanvasMapV1 {
    MmsHeader h;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision, contentRevision, presentationRevision;
    uint32_t partCount, flags;
} MmsUiCanvasMapV1;

/* Description for detaching an owned MMS_UI_PANEL into a host-owned top-level
   floating window. x/y are virtual-screen physical pixels (may be negative)
   unless MMS_UI_FLOATING_DEFAULT_POS is set. width/height are client pixels in
   [1, 16384]. Empty title uses the panel label. */
typedef struct MmsUiFloatingWindowDescV1 {
    MmsHeader h;
    MmsString elementId;
    MmsString title;
    int32_t x, y;
    uint32_t width, height;
    uint32_t flags, reserved;
} MmsUiFloatingWindowDescV1;

/* Current client geometry and DPI state of a live floating window. x/y are
   the client origin in virtual-screen pixels (may be negative). geometryRevision
   increments on move, resize, or DPI change. */
typedef struct MmsUiFloatingWindowStateV1 {
    MmsHeader h;
    int32_t x, y;
    uint32_t width, height;
    uint32_t dpi, flags;
    uint64_t geometryRevision;
} MmsUiFloatingWindowStateV1;

/* Summary metadata for a saved L2 workspace preset (decoupled from .pmm).
   name is NUL-terminated UTF-8 up to 63 bytes (nameBytes <= 63). */
typedef struct MmsUiWorkspacePresetInfoV1 {
    MmsHeader h;
    char name[64];
    uint32_t nameBytes, hiddenRegions, flags, reserved;
    uint64_t revision;
} MmsUiWorkspacePresetInfoV1;

/* Single node in the L2 workspace dock / split / tab-group topology tree.
   nodeId >= 1; parentId == 0 for root. SPLIT has exactly 2 children with
   splitRatio in [0.05f, 0.95f] and minExtentDip <= 4096. TAB_GROUP holds
   PANEL leaves with activeIndex selecting the visible tab. PANEL carries a
   NUL-terminated UTF-8 elementId; unloaded or disabled panels are preserved
   losslessly with MMS_UI_DOCK_NODE_FLAG_TOMBSTONE and revive in place. */
typedef struct MmsUiDockNodeV1 {
    MmsHeader h;
    uint32_t nodeId, parentId;
    uint32_t kind, flags;
    uint32_t orientation, minExtentDip;
    float splitRatio;
    uint32_t activeIndex;
    char elementId[64];
} MmsUiDockNodeV1;

/* Summary header for the current L2 workspace dock tree. treeRevision
   increments on every topology, ratio, tab, preset or tombstone change. */
typedef struct MmsUiDockTreeInfoV1 {
    MmsHeader h;
    uint64_t treeRevision;
    uint32_t nodeCount, rootNodeId;
} MmsUiDockTreeInfoV1;

/* Read-only, UI thread. readMap needs both current revisions. NOT_FOUND
   means no replacement. A mounted canvas can publish zero parts. Never
   infer native positions for missing parts. An overlapping hit returns
   CONFLICT. Stale snapshots are rejected. Errors preserve all outputs. */
typedef struct MmsUiCanvasGeometryApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readMap)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision,
                                uint64_t contentRevision, MmsUiCanvasMapV1*);
    MmsResult (MMS_CALL *locate)(void*, const MmsUiCanvasMapV1*, uint32_t id, MmsUiCanvasPartV1*);
    MmsResult (MMS_CALL *hitTest)(void*, const MmsUiCanvasMapV1*, const MmsUiGeometryPointV1*, MmsUiCanvasPartV1*);
} MmsUiCanvasGeometryApiV1;

/* UI thread. Requires ui.input and ui.workspace.replace. Supported native
   canvases are:
   1. The editable native interpolation plot (contentRevision is
      MmsUiCurveViewV1.curveRevision; supports MMS_UI_CURVE_FIRST/SECOND parts).
   2. The interactive native timeline keyframe grid, ruler, and track list
      (mms.catalog.main.hotspot.timeline.{grid,ruler,tracks}; contentRevision
      is the nonzero value returned by queryCanvas and changes with scroll/rows
      revisions; support slot-scoped MMS_UI_TIMELINE_PART_* semantic parts).
   All four canvases can be mounted independently or simultaneously. A frame starts with an opaque fill of the
   entire local DIP rectangle. Lists are borrowed only during the call.
   A successful mount publishes both the first frame and a full input region.
   Use the returned region for capture, focus, previews and authorized edits.
   PASS consumes the press. Only releaseCanvas can remove this registration.
   Reacquire after geometry, project or content changes, or callback failure.
   A rejected present preserves the previous valid frame. Release before
   disposing user data. The callback is never retained after retirement. */
typedef struct MmsUiWorkspaceApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *queryCanvas)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision, MmsUiCanvasStateV1*);
    MmsResult (MMS_CALL *mountCanvas)(void*, const MmsUiCanvasFrameV1*,
                                      void* user, MmsUiPointerCallbackV1, MmsHandle*);
    MmsResult (MMS_CALL *presentCanvas)(void*, MmsHandle region, const MmsUiCanvasFrameV1*);
    MmsResult (MMS_CALL *releaseCanvas)(void*, MmsHandle region);
    /* Full replacement preview during DOWN or MOVE. It becomes current only
       after the host accepts the captured event. A plain paint.preview
       supplies no parts and temporarily hides the base mapping. */
    MmsResult (MMS_CALL *previewCanvas)(void*, MmsHandle region, const MmsUiCanvasFrameV1*);
    /* L2 native region hide & space-release lease. Requires ui.workspace.replace.
       supportedMask lists regions the host allows hiding; hiddenMask lists all
       currently hidden regions; ownedMask lists regions leased by this client. */
    MmsResult (MMS_CALL *queryRegions)(void*, uint32_t* supportedMask,
        uint32_t* hiddenMask, uint32_t* ownedMask);
    MmsResult (MMS_CALL *acquireRegion)(void*, uint32_t region, MmsHandle* out);
    MmsResult (MMS_CALL *releaseRegion)(void*, MmsHandle lease);
    /* L2 owned floating windows for caller's MMS_UI_PANEL elements. Requires
       ui.input and ui.workspace.replace. Closing returns the panel to its
       docked tab host. Automatically closed on retire or workspace disable. */
    MmsResult (MMS_CALL *openFloatingWindow)(void*, const MmsUiFloatingWindowDescV1* desc, MmsHandle* out);
    MmsResult (MMS_CALL *closeFloatingWindow)(void*, MmsHandle window);
    MmsResult (MMS_CALL *setFloatingBounds)(void*, MmsHandle window, int32_t x, int32_t y,
        uint32_t width, uint32_t height, uint32_t flags);
    MmsResult (MMS_CALL *queryFloatingWindow)(void*, MmsHandle window, MmsUiFloatingWindowStateV1* out);
    /* L2 workspace presets with lossless dormant Tombstone preservation.
       Decoupled from .pmm. Requires ui.input and ui.workspace.replace.
       listPresets/exportPresetJson accept (nullptr, 0, &count/written) to query
       required capacity and return MMS_E_MEMORY without modifying out when
       capacity is nonzero but insufficient. */
    MmsResult (MMS_CALL *savePreset)(void*, MmsString name);
    MmsResult (MMS_CALL *applyPreset)(void*, MmsString name);
    MmsResult (MMS_CALL *deletePreset)(void*, MmsString name);
    MmsResult (MMS_CALL *listPresets)(void*, MmsUiWorkspacePresetInfoV1* out,
        uint32_t capacity, uint32_t* count);
    MmsResult (MMS_CALL *exportPresetJson)(void*, MmsString name, char* out,
        uint32_t capacity, uint32_t* written);
    MmsResult (MMS_CALL *importPresetJson)(void*, MmsString name, MmsString json);
    /* L2 dock / split / tab-group tree with lossless Tombstone preservation.
       Requires ui.input and ui.workspace.replace. queryDockTree supports
       (info, nullptr, 0, &count) to probe required capacity and returns
       MMS_E_MEMORY without modifying nodes when capacity is insufficient.
       setDockTree validates single-root acyclic invariants and optimistic
       expectedRevision (0 skips check; mismatch returns MMS_E_STALE).
       setSplitRatio and setActiveTab are pure UI mutations and never trigger
       scene evaluation or undo history. */
    MmsResult (MMS_CALL *queryDockTree)(void*, MmsUiDockTreeInfoV1* info,
        MmsUiDockNodeV1* nodes, uint32_t capacity, uint32_t* count);
    MmsResult (MMS_CALL *setDockTree)(void*, const MmsUiDockNodeV1* nodes,
        uint32_t count, uint64_t expectedRevision);
    MmsResult (MMS_CALL *dockPanel)(void*, MmsString elementId, uint32_t targetNodeId,
        uint32_t zone, float splitRatio, uint32_t* outNodeId);
    MmsResult (MMS_CALL *setSplitRatio)(void*, uint32_t splitNodeId, float ratio);
    MmsResult (MMS_CALL *setActiveTab)(void*, uint32_t tabGroupNodeId,
        uint32_t activeIndex, uint32_t flags);
} MmsUiWorkspaceApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiCanvasStateV1) == 32 && offsetof(MmsUiCanvasStateV1, region) == 24);
static_assert(sizeof(MmsUiCanvasPartV1) == 56 && offsetof(MmsUiCanvasPartV1, center) == 8);
static_assert(sizeof(MmsUiCanvasFrameV1) == 96 && offsetof(MmsUiCanvasFrameV1, parts) == 80);
static_assert(sizeof(MmsUiCanvasMapV1) == 72 && offsetof(MmsUiCanvasMapV1, presentationRevision) == 56);
static_assert(sizeof(MmsUiFloatingWindowDescV1) == 64 && offsetof(MmsUiFloatingWindowDescV1, elementId) == 8 &&
              offsetof(MmsUiFloatingWindowDescV1, title) == 24 && offsetof(MmsUiFloatingWindowDescV1, x) == 40 &&
              offsetof(MmsUiFloatingWindowDescV1, width) == 48 && offsetof(MmsUiFloatingWindowDescV1, flags) == 56);
static_assert(sizeof(MmsUiFloatingWindowStateV1) == 40 && offsetof(MmsUiFloatingWindowStateV1, x) == 8 &&
              offsetof(MmsUiFloatingWindowStateV1, width) == 16 && offsetof(MmsUiFloatingWindowStateV1, dpi) == 24 &&
              offsetof(MmsUiFloatingWindowStateV1, geometryRevision) == 32);
static_assert(sizeof(MmsUiWorkspacePresetInfoV1) == 96 && offsetof(MmsUiWorkspacePresetInfoV1, name) == 8 &&
              offsetof(MmsUiWorkspacePresetInfoV1, nameBytes) == 72 && offsetof(MmsUiWorkspacePresetInfoV1, hiddenRegions) == 76 &&
              offsetof(MmsUiWorkspacePresetInfoV1, revision) == 88);
static_assert(sizeof(MmsUiDockNodeV1) == 104 && offsetof(MmsUiDockNodeV1, nodeId) == 8 &&
              offsetof(MmsUiDockNodeV1, kind) == 16 && offsetof(MmsUiDockNodeV1, orientation) == 24 &&
              offsetof(MmsUiDockNodeV1, splitRatio) == 32 && offsetof(MmsUiDockNodeV1, activeIndex) == 36 &&
              offsetof(MmsUiDockNodeV1, elementId) == 40);
static_assert(sizeof(MmsUiDockTreeInfoV1) == 24 && offsetof(MmsUiDockTreeInfoV1, treeRevision) == 8 &&
              offsetof(MmsUiDockTreeInfoV1, nodeCount) == 16 && offsetof(MmsUiDockTreeInfoV1, rootNodeId) == 20);
static_assert(sizeof(MmsUiCanvasGeometryApiV1) == 40 && offsetof(MmsUiCanvasGeometryApiV1, hitTest) == 32);
static_assert(sizeof(MmsUiWorkspaceApiV1) == 200 && offsetof(MmsUiWorkspaceApiV1, queryCanvas) == 16);
static_assert(offsetof(MmsUiWorkspaceApiV1, releaseCanvas) == 40);
static_assert(offsetof(MmsUiWorkspaceApiV1, previewCanvas) == 48);
static_assert(offsetof(MmsUiWorkspaceApiV1, queryRegions) == 56);
static_assert(offsetof(MmsUiWorkspaceApiV1, acquireRegion) == 64);
static_assert(offsetof(MmsUiWorkspaceApiV1, releaseRegion) == 72);
static_assert(offsetof(MmsUiWorkspaceApiV1, openFloatingWindow) == 80);
static_assert(offsetof(MmsUiWorkspaceApiV1, closeFloatingWindow) == 88);
static_assert(offsetof(MmsUiWorkspaceApiV1, setFloatingBounds) == 96);
static_assert(offsetof(MmsUiWorkspaceApiV1, queryFloatingWindow) == 104);
static_assert(offsetof(MmsUiWorkspaceApiV1, savePreset) == 112);
static_assert(offsetof(MmsUiWorkspaceApiV1, applyPreset) == 120);
static_assert(offsetof(MmsUiWorkspaceApiV1, deletePreset) == 128);
static_assert(offsetof(MmsUiWorkspaceApiV1, listPresets) == 136);
static_assert(offsetof(MmsUiWorkspaceApiV1, exportPresetJson) == 144);
static_assert(offsetof(MmsUiWorkspaceApiV1, importPresetJson) == 152);
static_assert(offsetof(MmsUiWorkspaceApiV1, queryDockTree) == 160);
static_assert(offsetof(MmsUiWorkspaceApiV1, setDockTree) == 168);
static_assert(offsetof(MmsUiWorkspaceApiV1, dockPanel) == 176);
static_assert(offsetof(MmsUiWorkspaceApiV1, setSplitRatio) == 184);
static_assert(offsetof(MmsUiWorkspaceApiV1, setActiveTab) == 192);
#endif
#endif
