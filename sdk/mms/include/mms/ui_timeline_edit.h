#ifndef MMS_UI_TIMELINE_EDIT_H
#define MMS_UI_TIMELINE_EDIT_H
#include "ui_timeline.h"

#define MMS_UI_TIMELINE_EDIT_SERVICE "mms.ui.timeline.edit"
#define MMS_UI_TIMELINE_KEY_FIXED 8u

#pragma pack(push, 8)
/* mms.ui.timeline.edit 1.0. UI thread. Requires ui.timeline.edit.
   readKey resolves a visible grid cell against the committed track. Flags
   are MMS_TIMELINE_SELECTED and MMS_UI_TIMELINE_KEY_FIXED. A missing key
   returns NOT_FOUND. A group or a non-grid component returns UNSUPPORTED.
   A native grid DOWN callback must request capture and bind the timeline
   before beginning a move on a selected, movable key. For an independently
   drawn workspace panel use mms.selection.beginPanelMove. The host freezes the whole
   selection. updateDraft accepts an absolute signed destination for the
   pressed key. Both that frame and its difference from the pressed frame
   must lie in [-2147483646, 2147483646]. A rejected request leaves the
   previous one intact. readDraft reports the last applied constrained frame.
   On UP submit a fresh destination and call commitDraft. Publication is
   deferred until the callback succeeds and capture is released. Without
   both requests the host cancels. MOVE and UP allow explicit cancellation.
   readResult returns BUSY while live, then writes the outcome of the last
   draft of this service for this client. OK includes no movement. Errors
   leave outputs unchanged. */
typedef struct MmsUiTimelineEditApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readKey)(void*, const MmsUiTimelineViewV1*, int32_t frame, uint32_t row, uint32_t* flags);
    MmsResult (MMS_CALL *beginDraft)(void*, MmsHandle region, MmsHandle* draft);
    MmsResult (MMS_CALL *updateDraft)(void*, MmsHandle draft, int32_t targetFrame);
    MmsResult (MMS_CALL *commitDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *cancelDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *readDraft)(void*, MmsHandle draft, int32_t* effectiveFrame);
    MmsResult (MMS_CALL *readResult)(void*, MmsHandle draft, MmsResult* outcome);
    /* Final constrained anchor, including the UP sample. Same lifetime as
       readResult. Returns BUSY while live, STALE for a superseded token or
       the terminal error for a failed or cancelled move. Writes only on
       success, independent of later selection changes and history replay. */
    MmsResult (MMS_CALL *readCommittedFrame)(void*, MmsHandle draft, int32_t* frame);
} MmsUiTimelineEditApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiTimelineEditApiV1) == 80 && offsetof(MmsUiTimelineEditApiV1, readKey) == 16);
static_assert(offsetof(MmsUiTimelineEditApiV1, readCommittedFrame) == 72);
static_assert(offsetof(MmsUiTimelineEditApiV1, beginDraft) == 24 && offsetof(MmsUiTimelineEditApiV1, updateDraft) == 32);
static_assert(offsetof(MmsUiTimelineEditApiV1, commitDraft) == 40 && offsetof(MmsUiTimelineEditApiV1, cancelDraft) == 48);
static_assert(offsetof(MmsUiTimelineEditApiV1, readDraft) == 56 && offsetof(MmsUiTimelineEditApiV1, readResult) == 64);
#endif
#endif
