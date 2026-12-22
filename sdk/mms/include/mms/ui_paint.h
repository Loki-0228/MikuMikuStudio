#ifndef MMS_UI_PAINT_H
#define MMS_UI_PAINT_H
#include "ui_geometry.h"

#define MMS_UI_PAINT_SERVICE "mms.ui.paint"
#define MMS_UI_PAINT_FILL_RECT 1u
#define MMS_UI_PAINT_LINE 2u
#define MMS_UI_PAINT_PUSH_CLIP 3u
#define MMS_UI_PAINT_POP_CLIP 4u
#define MMS_UI_PAINT_MAX_COMMANDS 4096u
#define MMS_UI_PAINT_MAX_CLIPS 32u

#pragma pack(push, 8)
/* Coordinates are component-local DIPs. Rectangles are half-open. A line
   includes both endpoints and is one device pixel wide. Color uses the
   canvas convention 0xAABBGGRR (straight alpha). Zero unused fields. */
typedef struct MmsUiPaintCommandV1 {
    uint32_t kind, rgba;
    double x0, y0, x1, y1;
} MmsUiPaintCommandV1;

/* Commands are borrowed only for the call. A zero count clears the layer.
   A rejected list never replaces the previous valid contents. */
typedef struct MmsUiPaintListV1 {
    MmsHeader h;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision;
    const MmsUiPaintCommandV1* commands;
    uint32_t count, reserved;
} MmsUiPaintListV1;

/* mms.ui.paint 1.0. UI thread only. A layer belongs to one target instance
   and project. Resubmit with a fresh revision after reflow. Retained layers
   are drawn in creation order. No input or scene rights are granted.
   preview is the only operation available during a pointer callback. It
   replaces the transient top layer for that same region during DOWN or
   MOVE. Only an accepted capture retains it, up to release or cancellation. */
typedef struct MmsUiPaintApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *createLayer)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision, MmsHandle*);
    MmsResult (MMS_CALL *submit)(void*, MmsHandle layer, const MmsUiPaintListV1*);
    MmsResult (MMS_CALL *destroyLayer)(void*, MmsHandle layer);
    MmsResult (MMS_CALL *preview)(void*, MmsHandle region, const MmsUiPaintListV1*);
} MmsUiPaintApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiPaintCommandV1) == 40 && offsetof(MmsUiPaintCommandV1, x0) == 8);
static_assert(sizeof(MmsUiPaintListV1) == 64 && offsetof(MmsUiPaintListV1, commands) == 48);
static_assert(sizeof(MmsUiPaintApiV1) == 48 && offsetof(MmsUiPaintApiV1, preview) == 40);
#endif
#endif
