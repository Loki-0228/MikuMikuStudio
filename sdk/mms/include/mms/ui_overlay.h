#ifndef MMS_UI_OVERLAY_H
#define MMS_UI_OVERLAY_H
#include "plugin.h"

#define MMS_UI_OVERLAY_SERVICE "mms.ui.overlay"

/* Overlay presentation modes. */
#define MMS_UI_OVERLAY_CLIENT          1u
#define MMS_UI_OVERLAY_DETACHED_WINDOW 2u
#define MMS_UI_OVERLAY_DESKTOP_PET     3u

/* Overlay capability and behavior flags. */
#define MMS_UI_OVERLAY_FLAG_VISIBLE            1u
#define MMS_UI_OVERLAY_FLAG_CLICK_THROUGH      2u
#define MMS_UI_OVERLAY_FLAG_TOPMOST            4u
#define MMS_UI_OVERLAY_FLAG_PREMULTIPLIED_ARGB 8u
#define MMS_UI_OVERLAY_FLAG_ALLOW_EXPORT       16u

/* Reasons delivered to MmsUiOverlayDescV1.onRestoreEditor. */
#define MMS_UI_OVERLAY_RESTORE_USER     1u
#define MMS_UI_OVERLAY_RESTORE_HOTKEY   2u
#define MMS_UI_OVERLAY_RESTORE_SAFE_UI  3u
#define MMS_UI_OVERLAY_RESTORE_STOPPING 4u

/* Bounds and resource quotas. */
#define MMS_UI_OVERLAY_MAX_PER_PLUGIN 8u
#define MMS_UI_OVERLAY_MAX_TOTAL      32u
#define MMS_UI_OVERLAY_MAX_DIM        8192u
#define MMS_UI_OVERLAY_MAX_BYTES      16777216u

#pragma pack(push, 8)
/* Overlay creation descriptor. x/y support negative virtual-screen coordinates
   for DETACHED_WINDOW and DESKTOP_PET modes. DESKTOP_PET requires a non-null
   onRestoreEditor callback so the host always preserves a one-click / hotkey
   return to the normal editing interface. */
typedef struct MmsUiOverlayDescV1 {
    MmsHeader h;
    uint32_t mode, flags;
    int32_t x, y;
    uint32_t width, height;
    uint32_t zOrder, reserved;
    void* restoreContext;
    void (MMS_CALL *onRestoreEditor)(void* context, uint32_t reason);
} MmsUiOverlayDescV1;

/* Premultiplied BGRA8888 frame submission. Pixels are borrowed only during the
   call; byteSize must be at least height * strideBytes and <= MMS_UI_OVERLAY_MAX_BYTES. */
typedef struct MmsUiOverlayFrameV1 {
    MmsHeader h;
    uint32_t width, height;
    uint32_t strideBytes, flags;
    const uint8_t* bgraPremulPixels;
    uint32_t byteSize, reserved;
} MmsUiOverlayFrameV1;

/* Live state snapshot of an owned overlay. frameRevision increments on every
   bounds, visibility, frame, or desktop-pet restore update. */
typedef struct MmsUiOverlayStateV1 {
    MmsHeader h;
    uint32_t mode, flags;
    int32_t x, y;
    uint32_t width, height;
    uint32_t dpi, zOrder;
    uint64_t frameRevision;
} MmsUiOverlayStateV1;

/* mms.ui.overlay 1.0 (UI thread only). Overlays and desktop-pet mode never
   dirty the project, never enter undo history, and never enter final video or
   image export unless MMS_UI_OVERLAY_FLAG_ALLOW_EXPORT is explicitly set.
   All overlays owned by a plugin are destroyed automatically on retire. */
typedef struct MmsUiOverlayApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *createOverlay)(void*, const MmsUiOverlayDescV1* desc, MmsHandle* out);
    MmsResult (MMS_CALL *destroyOverlay)(void*, MmsHandle overlay);
    MmsResult (MMS_CALL *setOverlayBounds)(void*, MmsHandle overlay, int32_t x, int32_t y,
        uint32_t width, uint32_t height, uint32_t flags);
    MmsResult (MMS_CALL *submitPremultipliedFrame)(void*, MmsHandle overlay,
        const MmsUiOverlayFrameV1* frame);
    MmsResult (MMS_CALL *queryOverlayState)(void*, MmsHandle overlay, MmsUiOverlayStateV1* out);
    MmsResult (MMS_CALL *restoreNormalEditor)(void*, uint32_t reason);
    MmsResult (MMS_CALL *queryDesktopPetActive)(void*, uint32_t* active, uint64_t* overlayRevision);
} MmsUiOverlayApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiOverlayDescV1) == 56 &&
              offsetof(MmsUiOverlayDescV1, mode) == 8 &&
              offsetof(MmsUiOverlayDescV1, x) == 16 &&
              offsetof(MmsUiOverlayDescV1, width) == 24 &&
              offsetof(MmsUiOverlayDescV1, zOrder) == 32 &&
              offsetof(MmsUiOverlayDescV1, restoreContext) == 40 &&
              offsetof(MmsUiOverlayDescV1, onRestoreEditor) == 48);
static_assert(sizeof(MmsUiOverlayFrameV1) == 40 &&
              offsetof(MmsUiOverlayFrameV1, width) == 8 &&
              offsetof(MmsUiOverlayFrameV1, strideBytes) == 16 &&
              offsetof(MmsUiOverlayFrameV1, bgraPremulPixels) == 24 &&
              offsetof(MmsUiOverlayFrameV1, byteSize) == 32);
static_assert(sizeof(MmsUiOverlayStateV1) == 48 &&
              offsetof(MmsUiOverlayStateV1, mode) == 8 &&
              offsetof(MmsUiOverlayStateV1, x) == 16 &&
              offsetof(MmsUiOverlayStateV1, width) == 24 &&
              offsetof(MmsUiOverlayStateV1, dpi) == 32 &&
              offsetof(MmsUiOverlayStateV1, frameRevision) == 40);
static_assert(sizeof(MmsUiOverlayApiV1) == 72 &&
              offsetof(MmsUiOverlayApiV1, createOverlay) == 16 &&
              offsetof(MmsUiOverlayApiV1, destroyOverlay) == 24 &&
              offsetof(MmsUiOverlayApiV1, setOverlayBounds) == 32 &&
              offsetof(MmsUiOverlayApiV1, submitPremultipliedFrame) == 40 &&
              offsetof(MmsUiOverlayApiV1, queryOverlayState) == 48 &&
              offsetof(MmsUiOverlayApiV1, restoreNormalEditor) == 56 &&
              offsetof(MmsUiOverlayApiV1, queryDesktopPetActive) == 64);
#endif
#endif
