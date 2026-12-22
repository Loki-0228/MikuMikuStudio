#ifndef MMS_UI_SHELL_H
#define MMS_UI_SHELL_H
#include "surface.h"

#define MMS_UI_SHELL_SERVICE "mms.ui.shell"

/* L3 UI shell capability flags for MmsUiShellDescV1.flags. */
#define MMS_UI_SHELL_HIDE_NATIVE_CHROME 1u
#define MMS_UI_SHELL_CUSTOM_VIEWPORT 2u
#define MMS_UI_SHELL_CUSTOM_NCHITTEST 4u
#define MMS_UI_SHELL_VIEWPORT_INPUT_POLICY 8u
#define MMS_UI_SHELL_DX12_VIEWPORT_SURFACE 16u

/* DX12 zero-copy viewport surface capability and format flags. */
#define MMS_UI_SHELL_SURFACE_SAME_DEVICE 1u
#define MMS_UI_SHELL_SURFACE_SHARED_NT_HANDLE 2u
#define MMS_UI_SHELL_SURFACE_HAS_DEPTH 4u
#define MMS_UI_SHELL_SURFACE_SRGB 8u
#define MMS_UI_SHELL_SURFACE_HDR10 16u
#define MMS_UI_SHELL_SURFACE_PREMULTIPLIED 32u

/* Embedded main viewport flags for MmsUiShellViewportV1.flags. */
#define MMS_UI_SHELL_VIEWPORT_VISIBLE 1u
#define MMS_UI_SHELL_VIEWPORT_EXACT 2u
#define MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED 4u

/* Allowlisted WM_NCHITTEST return values for MmsUiShellDescV1.onNcHitTest.
   Values match Win32 HT* constants; DEFAULT (0) or any unrecognised value
   defers to the host's normal DefWindowProcW handling. */
#define MMS_UI_NCHIT_DEFAULT 0
#define MMS_UI_NCHIT_CLIENT 1
#define MMS_UI_NCHIT_CAPTION 2
#define MMS_UI_NCHIT_LEFT 10
#define MMS_UI_NCHIT_RIGHT 11
#define MMS_UI_NCHIT_TOP 12
#define MMS_UI_NCHIT_TOPLEFT 13
#define MMS_UI_NCHIT_TOPRIGHT 14
#define MMS_UI_NCHIT_BOTTOM 15
#define MMS_UI_NCHIT_BOTTOMLEFT 16
#define MMS_UI_NCHIT_BOTTOMRIGHT 17

/* Return values for MmsUiShellDescV1.onViewportInput arbitration. */
#define MMS_UI_SHELL_INPUT_PASS_THROUGH 0u
#define MMS_UI_SHELL_INPUT_CONSUME 1u

/* Reasons delivered to MmsUiShellDescV1.onDeactivate. */
#define MMS_UI_SHELL_DEACTIVATE_REQUESTED 1u
#define MMS_UI_SHELL_DEACTIVATE_SAFE_UI 2u
#define MMS_UI_SHELL_DEACTIVATE_FALLBACK 3u
#define MMS_UI_SHELL_DEACTIVATE_STOPPING 4u

/* Status flags for MmsUiShellPanelInfoV1.flags. */
#define MMS_UI_SHELL_PANEL_HOSTED 1u
#define MMS_UI_SHELL_PANEL_FLOATING 2u
#define MMS_UI_SHELL_PANEL_VISIBLE 4u

#pragma pack(push, 8)
/* Embedded viewport rectangle in main-window client pixels. When VISIBLE is
   cleared, the host hides the embedded 3D viewport and accepts a zero rect.
   When VISIBLE is set, left < right and top < bottom are required. */
typedef struct MmsUiShellViewportV1 {
    MmsHeader h;
    int32_t left, top, right, bottom;
    uint32_t flags, reserved;
} MmsUiShellViewportV1;

/* Registration descriptor for an L3 UI shell provider. id must belong to the
   calling plugin's namespace (<pluginId>.<suffix>). onActivate is invoked on
   the UI thread during activateShell; returning a nonzero error or throwing
   rolls back atomically to the native UI. */
typedef struct MmsUiShellDescV1 {
    MmsHeader h;
    MmsString id;
    void* context;
    uint32_t flags, reserved;
    MmsResult (MMS_CALL *onActivate)(void*, uintptr_t mainWindow);
    void (MMS_CALL *onDeactivate)(void*, uint32_t reason);
    int32_t (MMS_CALL *onNcHitTest)(void*, int32_t screenX, int32_t screenY);
    uint32_t (MMS_CALL *onViewportInput)(void*, uint32_t message, int32_t clientX, int32_t clientY, uint32_t modifiers);
} MmsUiShellDescV1;

/* Read-only snapshot of L3 shell status. activeShell is nonzero only for the
   client that owns the currently active shell. */
typedef struct MmsUiShellStateV1 {
    MmsHeader h;
    uint32_t active, enabled, flags, reserved;
    MmsHandle activeShell;
    uint64_t shellRevision, viewportRevision;
} MmsUiShellStateV1;

/* Descriptor of a registered plugin MMS_UI_PANEL discoverable by an active L3
   shell for cross-plugin hosting. id and ownerPlugin are NUL-terminated UTF-8. */
typedef struct MmsUiShellPanelInfoV1 {
    MmsHeader h;
    char id[128];
    char ownerPlugin[64];
    uint32_t idBytes, ownerBytes, flags, reserved;
} MmsUiShellPanelInfoV1;

/* Zero-copy read-only DX12 viewport surface lease for an active L3 shell.
   Borrowed COM pointers and NT shared handles stay valid only while lease is
   active and deviceGeneration matches the current DX12 device. Wait on fence
   for fenceValue before sampling colorResource or depthResource. */
typedef struct MmsUiShellViewportSurfaceV1 {
    MmsHeader h;
    MmsHandle lease;
    uint64_t deviceGeneration;
    uint64_t frameNumber;
    uint64_t fenceValue;
    void* device;
    void* colorResource;
    void* depthResource;
    void* fence;
    uintptr_t sharedColorHandle;
    uintptr_t sharedFenceHandle;
    uint32_t width, height;
    uint32_t colorFormat, depthFormat;
    uint32_t flags, reserved;
} MmsUiShellViewportSurfaceV1;

/* mms.ui.shell 1.0. UI thread only. Requires ui.input, ui.workspace.replace,
   and ui.shell. At most one shell may be active process-wide. Safe-UI or
   workspace-disabled mode refuses activation and automatically deactivates any
   active shell. Stopping/retiring the owning plugin deactivates and cleans up
   the shell automatically. */
typedef struct MmsUiShellApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *registerShell)(void*, const MmsUiShellDescV1* desc, MmsHandle* out);
    MmsResult (MMS_CALL *unregisterShell)(void*, MmsHandle shell);
    MmsResult (MMS_CALL *activateShell)(void*, MmsHandle shell);
    MmsResult (MMS_CALL *deactivateShell)(void*, MmsHandle shell);
    MmsResult (MMS_CALL *setViewport)(void*, MmsHandle shell, const MmsUiShellViewportV1* viewport);
    MmsResult (MMS_CALL *queryState)(void*, MmsUiShellStateV1* out);
    /* Cross-plugin MMS_UI_PANEL discovery and hosting for the active L3 shell.
       listPanels accepts (nullptr, 0, &count) to query required capacity and
       returns MMS_E_MEMORY without modifying out when capacity is insufficient.
       Deactivating or retiring the shell automatically unmounts hosted panels
       and restores them to the native docked tab strip. */
    MmsResult (MMS_CALL *listPanels)(void*, MmsHandle shell, MmsUiShellPanelInfoV1* out,
        uint32_t capacity, uint32_t* count);
    MmsResult (MMS_CALL *mountPanel)(void*, MmsHandle shell, MmsString elementId,
        uintptr_t parentWindow, const MmsUiRectV1* bounds, uint32_t dpi, uint32_t visible);
    MmsResult (MMS_CALL *unmountPanel)(void*, MmsHandle shell, MmsString elementId);
    MmsResult (MMS_CALL *focusPanel)(void*, MmsHandle shell, MmsString elementId);
    /* L3 DX12 zero-copy viewport surface negotiation and lease. On DX9/Win7
       hosts without a DX12 viewport surface provider, queryViewportSurfaceCaps
       reports capsMask == 0 and acquireViewportSurface returns MMS_E_UNSUPPORTED.
       At most one surface lease may be outstanding per active shell; deactivating
       or retiring the shell automatically releases any active lease. */
    MmsResult (MMS_CALL *queryViewportSurfaceCaps)(void*, MmsHandle shell,
        uint32_t* capsMask, uint64_t* deviceGeneration);
    MmsResult (MMS_CALL *acquireViewportSurface)(void*, MmsHandle shell,
        MmsUiShellViewportSurfaceV1* out);
    MmsResult (MMS_CALL *releaseViewportSurface)(void*, MmsHandle shell, MmsHandle lease);
} MmsUiShellApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiShellViewportV1) == 32 && offsetof(MmsUiShellViewportV1, left) == 8 &&
              offsetof(MmsUiShellViewportV1, flags) == 24);
static_assert(sizeof(MmsUiShellDescV1) == 72 && offsetof(MmsUiShellDescV1, id) == 8 &&
              offsetof(MmsUiShellDescV1, context) == 24 && offsetof(MmsUiShellDescV1, flags) == 32 &&
              offsetof(MmsUiShellDescV1, onActivate) == 40 && offsetof(MmsUiShellDescV1, onDeactivate) == 48 &&
              offsetof(MmsUiShellDescV1, onNcHitTest) == 56 && offsetof(MmsUiShellDescV1, onViewportInput) == 64);
static_assert(sizeof(MmsUiShellStateV1) == 48 && offsetof(MmsUiShellStateV1, active) == 8 &&
              offsetof(MmsUiShellStateV1, activeShell) == 24 && offsetof(MmsUiShellStateV1, shellRevision) == 32 &&
              offsetof(MmsUiShellStateV1, viewportRevision) == 40);
static_assert(sizeof(MmsUiShellPanelInfoV1) == 216 && offsetof(MmsUiShellPanelInfoV1, id) == 8 &&
              offsetof(MmsUiShellPanelInfoV1, ownerPlugin) == 136 && offsetof(MmsUiShellPanelInfoV1, idBytes) == 200 &&
              offsetof(MmsUiShellPanelInfoV1, flags) == 208);
static_assert(sizeof(MmsUiShellViewportSurfaceV1) == 112 &&
              offsetof(MmsUiShellViewportSurfaceV1, lease) == 8 &&
              offsetof(MmsUiShellViewportSurfaceV1, deviceGeneration) == 16 &&
              offsetof(MmsUiShellViewportSurfaceV1, frameNumber) == 24 &&
              offsetof(MmsUiShellViewportSurfaceV1, fenceValue) == 32 &&
              offsetof(MmsUiShellViewportSurfaceV1, device) == 40 &&
              offsetof(MmsUiShellViewportSurfaceV1, colorResource) == 48 &&
              offsetof(MmsUiShellViewportSurfaceV1, depthResource) == 56 &&
              offsetof(MmsUiShellViewportSurfaceV1, fence) == 64 &&
              offsetof(MmsUiShellViewportSurfaceV1, sharedColorHandle) == 72 &&
              offsetof(MmsUiShellViewportSurfaceV1, sharedFenceHandle) == 80 &&
              offsetof(MmsUiShellViewportSurfaceV1, width) == 88 &&
              offsetof(MmsUiShellViewportSurfaceV1, colorFormat) == 96 &&
              offsetof(MmsUiShellViewportSurfaceV1, flags) == 104);
static_assert(sizeof(MmsUiShellApiV1) == 120 && offsetof(MmsUiShellApiV1, registerShell) == 16 &&
              offsetof(MmsUiShellApiV1, unregisterShell) == 24 && offsetof(MmsUiShellApiV1, activateShell) == 32 &&
              offsetof(MmsUiShellApiV1, deactivateShell) == 40 && offsetof(MmsUiShellApiV1, setViewport) == 48 &&
              offsetof(MmsUiShellApiV1, queryState) == 56 && offsetof(MmsUiShellApiV1, listPanels) == 64 &&
              offsetof(MmsUiShellApiV1, mountPanel) == 72 && offsetof(MmsUiShellApiV1, unmountPanel) == 80 &&
              offsetof(MmsUiShellApiV1, focusPanel) == 88 &&
              offsetof(MmsUiShellApiV1, queryViewportSurfaceCaps) == 96 &&
              offsetof(MmsUiShellApiV1, acquireViewportSurface) == 104 &&
              offsetof(MmsUiShellApiV1, releaseViewportSurface) == 112);
#endif
#endif
