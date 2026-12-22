#ifndef MMS_UI_TIMELINE_H
#define MMS_UI_TIMELINE_H
#include "ui_geometry.h"
#include "timeline.h"

#define MMS_UI_TIMELINE_SERVICE "mms.ui.timeline"
#define MMS_UI_TIMELINE_RULER 1u
#define MMS_UI_TIMELINE_GRID 2u
#define MMS_UI_TIMELINE_TRACKS 3u
#define MMS_UI_TIMELINE_GROUP 8u
#define MMS_UI_TIMELINE_EMPTY UINT32_MAX
#define MMS_UI_TIMELINE_COLLAPSED 1u
#define MMS_UI_TIMELINE_SCROLL_FRAME 1u
#define MMS_UI_TIMELINE_SCROLL_ROW 2u
#define MMS_UI_TIMELINE_SEEK_REVEAL 1u

#pragma pack(push, 8)
/* Copyable, UI-thread-only coordinate space. Counts include clipped cells.
   TRACKS has zero columns, RULER has zero rows. modelSlot is UINT32_MAX
   for global tracks. The revisions describe the coordinate mapping only.
   Key data, selection and edit authority are separate from this view. */
typedef struct MmsUiTimelineViewV1 {
    MmsHeader h;
    MmsUiTargetRefV1 target;
    uint64_t geometryRevision, scrollRevision, rowsRevision;
    uint32_t part;
    int32_t firstFrame;
    uint32_t columnCount, rowCount, modelSlot;
    int32_t listScroll;
} MmsUiTimelineViewV1;

/* Visible half-open bounds in component-local DIP. A grid cell describes a
   track even when it has no key. kind is MMS_TIMELINE_* (0..7), GROUP or
   EMPTY. ownerSlot is the model or accessory slot, index the bone, morph
   or group number. Absent slots and indices are UINT32_MAX. A group never
   implies a unique child. RULER has row UINT32_MAX and kind EMPTY.
   TRACKS has column UINT32_MAX and frame 0. */
typedef struct MmsUiTimelineCellV1 {
    MmsHeader h;
    int32_t frame;
    uint32_t column, row, kind, ownerSlot, index, flags, reserved;
    double left, top, right, bottom;
} MmsUiTimelineCellV1;

/* Direct-command viewport scroll request. Requires ui.timeline.scroll and
   ui.command. mask must be a nonzero subset of FRAME | ROW; reserved must be 0.
   RULER supports FRAME only, TRACKS supports ROW only, and GRID supports both
   atomically. Requested coordinates are clamped to native scrollbar bounds.
   A clamped no-op preserves scrollRevision, rowsRevision and skips repaint. */
typedef struct MmsUiTimelineScrollV1 {
    MmsHeader h;
    uint32_t mask, reserved;
    int32_t firstFrame, listScroll;
} MmsUiTimelineScrollV1;

/* mms.ui.timeline 1.0. Supply the exact nonzero geometry revision and
   initialize output headers. Use the unchanged view for every subsequent
   call. STALE rejects a changed mapping. NOT_FOUND denotes a point or cell
   outside the visible part. Failures leave outputs untouched. For locate
   pass row UINT32_MAX on RULER and frame 0 on TRACKS.
   bindPointer is optional during this region's DOWN only. It adds a stale
   mapping guard to the gesture. A second binding returns CONFLICT. Use
   mms.ui.input to request capture.
   applyScroll is optional during a direct ui.command callback only. */
typedef struct MmsUiTimelineApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readView)(void*, const MmsUiTargetRefV1*, uint64_t geometryRevision,
        MmsUiTimelineViewV1* out);
    MmsResult (MMS_CALL *hitTest)(void*, const MmsUiTimelineViewV1*,
        const MmsUiGeometryPointV1* localDip, MmsUiTimelineCellV1* out);
    MmsResult (MMS_CALL *locate)(void*, const MmsUiTimelineViewV1*, int32_t frame,
        uint32_t row, MmsUiTimelineCellV1* out);
    MmsResult (MMS_CALL *bindPointer)(void*, const MmsUiTimelineViewV1*, MmsHandle region);
    MmsResult (MMS_CALL *applyScroll)(void*, const MmsUiTimelineViewV1* expected,
        const MmsUiTimelineScrollV1* request);
    /* Direct-command signed playhead seek. Requires ui.timeline.seek and
       ui.command. Clamps targetFrame to [frame_limits::minimum, maximum].
       flags must be a subset of MMS_UI_TIMELINE_SEEK_REVEAL. When SEEK_REVEAL
       is omitted, firstFrame and scrollRevision are preserved. */
    MmsResult (MMS_CALL *seekFrame)(void*, const MmsUiTimelineViewV1* expected,
        int32_t targetFrame, uint32_t flags);
    /* Direct-command viewport edit mode switch. Requires ui.timeline.mode and
       ui.command. editMode uses MMS_EDIT_MODE_* (timeline.h); TOOL_DRAG and
       unknown values return ARGUMENT; profile-disabled modes return UNSUPPORTED;
       non-NONE in camera mode returns CONFLICT. */
    MmsResult (MMS_CALL *setEditMode)(void*, const MmsUiTimelineViewV1* expected,
        int32_t editMode);
    /* Direct-command active model / camera switch. Requires ui.timeline.mode and
       ui.command. Pass NULL or an all-zero MmsObjectRef for camera mode; pass a
       loaded model's MmsObjectRef to activate it. No-op when already active. */
    MmsResult (MMS_CALL *selectActiveModel)(void*, const MmsUiTimelineViewV1* expected,
        const MmsObjectRef* model);
} MmsUiTimelineApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiTimelineViewV1) == 88 && offsetof(MmsUiTimelineViewV1, part) == 64);
static_assert(sizeof(MmsUiTimelineCellV1) == 72 && offsetof(MmsUiTimelineCellV1, left) == 40);
static_assert(sizeof(MmsUiTimelineScrollV1) == 24 && offsetof(MmsUiTimelineScrollV1, firstFrame) == 16);
static_assert(sizeof(MmsUiTimelineApiV1) == 80 && offsetof(MmsUiTimelineApiV1, bindPointer) == 40 &&
              offsetof(MmsUiTimelineApiV1, applyScroll) == 48 &&
              offsetof(MmsUiTimelineApiV1, seekFrame) == 56 &&
              offsetof(MmsUiTimelineApiV1, setEditMode) == 64 &&
              offsetof(MmsUiTimelineApiV1, selectActiveModel) == 72);
#endif
#endif
