#ifndef MMS_SELECTION_H
#define MMS_SELECTION_H
#include "ui_timeline.h"

#define MMS_SELECTION_SERVICE "mms.selection"
#define MMS_SELECTION_REPLACE 1u
#define MMS_SELECTION_ADD 2u
#define MMS_SELECTION_REMOVE 3u
#define MMS_SELECTION_CLEAR 4u
/* Model members only. Replace with one morph and activate its panel.
   A wildcard track selects all occurrences of the same morph. */
#define MMS_SELECTION_ACTIVATE_MORPH 5u
/* Model members only. One MORPH index with track == UINT32_MAX.
   Switch just the panel target, even for an unlisted morph. */
#define MMS_SELECTION_SET_MORPH_PANEL 6u
/* Global and accessory names only. Each takes one target. */
#define MMS_SELECTION_TOGGLE_ROW 7u
#define MMS_SELECTION_EXTEND_ROWS 8u
#define MMS_SELECTION_ADD_ROW_RANGE 9u
#define MMS_SELECTION_PARTIAL 1u

/* Explicit mms.events subscription only, using 1ull << kind. Requires
   selection.timeline.read or selection.timeline.edit. Payload version 1
   borrows a MmsTimelineSelectionV1 for the callback. The UI thread sends
   the first settled snapshot, then coalesces committed changes in the
   logical key set, active owner or project. A scene revision alone does
   not cause delivery. Re-read before editing. No general onEvent broadcast. */
#define MMS_EVENT_TIMELINE_SELECTION_CHANGED 18u
/* Independent explicit subscription, selection.members.read or
   selection.members.edit. Payload version 1 borrows a MmsModelSelectionV1.
   Includes changes to the active bone and morph panel targets of the
   current model. Read again before submitting a change. */
#define MMS_EVENT_MODEL_SELECTION_CHANGED 19u
/* Explicit subscription, selection.members.read or .edit. Version 1
   borrows an MmsRowSelectionV1. No single event object. Read again
   to obtain the accessory identities or to prepare a command. */
#define MMS_EVENT_ROW_SELECTION_CHANGED 20u

#pragma pack(push, 8)
/* Identity in the active timeline, independent of row order and visibility.
   kind is MMS_TIMELINE_CAMERA through MMS_TIMELINE_DISPLAY. ownerSlot is
   UINT32_MAX for global tracks. index is the bone or morph number, otherwise
   UINT32_MAX. Frame zero can be selected but cannot be a move anchor.
   Read-only PARTIAL denotes a negative display key with mixed selection.
   Write flags must be zero. An operation addresses the whole logical key. */
typedef struct MmsSelectionKeyV1 {
    uint32_t kind, ownerSlot, index;
    int32_t frame;
    uint32_t flags;
} MmsSelectionKeyV1;

/* modelSlot is UINT32_MAX in camera/accessory mode. Copy the complete
   result unchanged. Re-read after a change of project, scene or selection. */
typedef struct MmsTimelineSelectionV1 {
    MmsHeader h;
    uint64_t projectEpoch, sceneRevision, selectionRevision;
    uint32_t modelSlot, keyCount;
} MmsTimelineSelectionV1;

/* Model name-column marks, independent of keyframes. BONE addresses a
   unique bone index including unlisted bones. DISPLAY uses UINT32_MAX
   for index. Both use UINT32_MAX for track. MORPH reads identify one
   occurrence by its absolute readModelTracks array index. A MORPH write
   may instead name all references to index with track == UINT32_MAX.
   Never use a visible row, header number or display text as a track. */
typedef struct MmsModelMemberV1 {
    uint32_t kind, index, track;
} MmsModelMemberV1;
/* Header ordinal from readModelTracks in the same model and rowsRevision.
   Only MMS_TIMELINE_GROUP (group >= 2). expanded is 0 or 1. */
typedef struct MmsModelGroupStateV1 {
    uint32_t group, expanded;
} MmsModelGroupStateV1;

/* Copy a successful read unchanged. Camera mode has no object, no marks,
   zero rowsRevision and modelSlot == UINT32_MAX. Only a published model
   layout can be edited. A selection revision is not a geometry revision. */
typedef struct MmsModelSelectionV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision, rowsRevision, selectionRevision;
    uint32_t modelSlot, memberCount;
} MmsModelSelectionV1;

/* CAMERA through GRAVITY use an empty object. ACCESSORY requires the
   live scene object and generation, never the slot or display rank.
   An absent anchor has kind UINT32_MAX and an empty object. */
typedef struct MmsTimelineRowV1 {
    MmsObjectRef object;
    uint32_t kind, reserved;
} MmsTimelineRowV1;

/* Retained name selection, independent of the logical key selection.
   modelSlot == UINT32_MAX denotes camera/accessory mode. activeAccessory
   is empty when there is no active accessory. selectedCount counts only
   marked accessories. Pass the entire result back unchanged. */
typedef struct MmsRowSelectionV1 {
    MmsHeader h;
    uint64_t projectEpoch, sceneRevision, rowsRevision, selectionRevision;
    MmsObjectRef activeAccessory;
    MmsTimelineRowV1 anchor;
    uint32_t modelSlot, globalRowMask, accessoryCount, selectedCount;
} MmsRowSelectionV1;

/* Read-only editor state for one live model, including inactive models.
   Initialize h and object. Set modelSlot to UINT32_MAX to locate by object,
   or supply its known slot to reject moves. The slot is never an identity.
   activeBone is the current edit target. focusedBone retains the last
   focused bone even after the edit selection is cleared. Both use -1 for
   none. The focused bone alone never authorizes an edit.
   displayMark and each bone mark preserve the original unsigned byte.
   morphPanel contains the four stored editor indices in panel order.
   Validate indices against the current morph table before use.
   No field is a write token. Marks can change without a scene revision. */
typedef struct MmsModelMarksV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision;
    uint32_t modelSlot, boneCount;
    int32_t activeBone;
    uint32_t displayMark;
    int32_t morphPanel[4];
    int32_t focusedBone;
    uint32_t morphCount;
} MmsModelMarksV1;

/* Per-bone edit flags at the current signed frame, separate from selection
   and from the presence of keys. Initialize h, object and modelSlot as for
   readModelMarks. available is 1 for a present, nonempty array, including
   an all-zero array. An absent array still reports the actual boneCount.
   Flags can change within a frame. This observation is never a write token. */
typedef struct MmsBoneEditsV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t projectEpoch, sceneRevision;
    uint32_t modelSlot, boneCount;
    int32_t frame;
    uint32_t available;
} MmsBoneEditsV1;

/* Inclusive bounds. Native GRID rows are visible rows. A collapsed
   group contributes all represented tracks. A panel uses its own rows. */
typedef struct MmsTimelineRangeV1 {
    int32_t firstFrame, lastFrame;
    uint32_t firstRow, lastRow;
} MmsTimelineRangeV1;

/* A panel maps each logical track to one or more local rows. The first
   three fields have the meaning of MmsSelectionKeyV1. Repeat the row
   for a group, omit empty rows. No ordering or dense numbering required. */
typedef struct MmsTimelinePanelTrackV1 {
    uint32_t kind, ownerSlot, index, row;
} MmsTimelinePanelTrackV1;

/* mms.selection 1.0. UI thread. Keyframe operations require selection.timeline.read
   or selection.timeline.edit. Pass NULL,0 to read the header and total count.
   A short buffer returns MEMORY and writes only out->keyCount. Other errors
   leave outputs untouched. The order of keys is unspecified.

   Both writes require selection.timeline.edit. Supply unique keys for
   REPLACE, ADD or REMOVE, or NULL,0 for CLEAR. A missing key fails the
   entire request. applyTimeline stages one change from this client's
   direct UI command. Check the enclosing invoke result. No undo entry.

   beginTimelineMove additionally requires ui.timeline.edit. On actual
   grid DOWN request capture, bindPointer, then call this instead of
   beginDraft. The resulting set must include the pressed movable key.
   Use the returned draft with mms.ui.timeline.edit. The provisional
   selection is visible after capture. Successful commit retains it.
   Cancellation restores the previous selection if still current. */
typedef struct MmsSelectionApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readTimeline)(void*, MmsTimelineSelectionV1* out,
        MmsSelectionKeyV1* keys, uint32_t capacity);
    MmsResult (MMS_CALL *applyTimeline)(void*, const MmsTimelineSelectionV1* expected,
        uint32_t operation, const MmsSelectionKeyV1* keys, uint32_t count);
    MmsResult (MMS_CALL *beginTimelineMove)(void*, MmsHandle region,
        const MmsTimelineSelectionV1* expected, uint32_t operation,
        const MmsSelectionKeyV1* keys, uint32_t count, MmsHandle* draft);
    /* List all matching logical keys once, with flags zero, including
       unselected ones. Pass NULL,0 for count only. A short buffer returns
       MEMORY and writes only *count. Other failures preserve all outputs. */
    MmsResult (MMS_CALL *readTimelineRange)(void*, const MmsTimelineSelectionV1* expected,
        const MmsUiTimelineViewV1* grid, const MmsTimelineRangeV1* range,
        MmsSelectionKeyV1* keys, uint32_t capacity, uint32_t* count);
    /* Requires selection.timeline.edit. Bind the grid and request capture
       during direct DOWN. REPLACE, ADD or REMOVE applies to the rectangle
       between the actual pressed cell and the latest pointer cell, clamped
       to the visible grid. readMarquee uses the same output rules as
       readTimelineRange and returns the current rectangle on success.
       The preview is private. Only commitMarquee on direct UP followed by
       successful callback exit, capture release and revalidation can change
       the selection. Empty REPLACE clears it. No edit history is created.
       Explicit cancellation is allowed on MOVE/UP. The latest token reports
       BUSY until terminal, then readMarqueeResult returns the outcome. */
    MmsResult (MMS_CALL *beginMarquee)(void*, MmsHandle region,
        const MmsTimelineSelectionV1* expected, uint32_t operation, MmsHandle* draft);
    MmsResult (MMS_CALL *readMarquee)(void*, MmsHandle draft, MmsTimelineRangeV1* range,
        MmsSelectionKeyV1* keys, uint32_t capacity, uint32_t* count);
    MmsResult (MMS_CALL *commitMarquee)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *cancelMarquee)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *readMarqueeResult)(void*, MmsHandle draft, MmsResult* outcome);
    /* selection.members.read or selection.members.edit. NULL,0 for count.
       Short buffer writes only memberCount. Other failures publish nothing. */
    MmsResult (MMS_CALL *readModelMembers)(void*, MmsModelSelectionV1* out,
        MmsModelMemberV1* members, uint32_t capacity);
    /* selection.members.edit + ui.command, direct UI command only. REPLACE, ADD, REMOVE
       take unique, non-overlapping targets. CLEAR takes NULL,0. Staged until
       command exit. ACTIVATE_MORPH also switches the targeted panel.
       SET_MORPH_PANEL preserves all member marks.
       No key selection or undo entry. */
    MmsResult (MMS_CALL *applyModelMembers)(void*, const MmsModelSelectionV1* expected,
        uint32_t operation, const MmsModelMemberV1* members, uint32_t count);
    /* selection.members.read or selection.members.edit, owner thread only.
       NULL,0 returns metadata. Otherwise supply boneCount independent bytes.
       A short buffer sets only boneCount and returns MMS_E_MEMORY. Other
       failures preserve both outputs. Each call samples fresh state, even
       while playing or dragging. No caller pointers are retained. */
    MmsResult (MMS_CALL *readModelMarks)(void*, MmsModelMarksV1* inout,
        uint8_t* marks, uint32_t capacity);
    /* Same authorization, identity, output and short-buffer rules as
       readModelMarks. Preserves each unsigned byte. Nonzero means edited.
       With available == 0 no bytes are written, regardless of capacity.
       This read does not evaluate the pose or subscribe to edit changes. */
    MmsResult (MMS_CALL *readBoneEdits)(void*, MmsBoneEditsV1* inout,
        uint8_t* flags, uint32_t capacity);
    /* selection.timeline.edit and ui.timeline.edit. In the direct DOWN
       callback of this client's own workspace panel, request capture and
       identify the pressed key in the panel's local layout. No native grid
       binding. The anchor is independent of keys[] order, has zero flags
       and a nonzero frame, and must be selected after REPLACE, ADD or
       REMOVE. Use ADD with just the anchor to keep a fully marked group.
       The host copies and verifies all identities against expected before
       publishing the provisional selection. Same capture, draft, rollback
       and history rules as beginTimelineMove. Errors leave draft untouched. */
    MmsResult (MMS_CALL *beginPanelMove)(void*, MmsHandle region,
        const MmsTimelineSelectionV1* expected, const MmsSelectionKeyV1* anchor,
        uint32_t operation, const MmsSelectionKeyV1* keys, uint32_t count, MmsHandle* draft);
    /* Independent of native visibility. Every mapping must lie within
       bounds. NULL,0 is a valid empty map. Same read permissions, output
       rules and unique logical keys as readTimelineRange. */
    MmsResult (MMS_CALL *readPanelRange)(void*, const MmsTimelineSelectionV1* expected,
        const MmsTimelinePanelTrackV1* tracks, uint32_t trackCount, const MmsTimelineRangeV1* bounds,
        MmsSelectionKeyV1* keys, uint32_t capacity, uint32_t* count);
    /* Request capture on this client's workspace panel during direct DOWN.
       Supply the same mapping and local cell as used for drawing. The host
       freezes the mapping, bounds and membership. No native grid binding.
       REPLACE, ADD, REMOVE and the permissions of beginMarquee apply. */
    MmsResult (MMS_CALL *beginPanelMarquee)(void*, MmsHandle region,
        const MmsTimelineSelectionV1* expected, const MmsTimelinePanelTrackV1* tracks,
        uint32_t trackCount, const MmsTimelineRangeV1* bounds, int32_t frame, uint32_t row,
        uint32_t operation, MmsHandle* draft);
    /* Convert the local pointer to an in-bounds cell on direct MOVE/UP.
       readMarquee immediately sees the inclusive rectangle. Submit a fresh
       cell on UP before commitMarquee. Cancel on changes to the panel's own
       mapping. Reuse cancelMarquee and readMarqueeResult for this token. */
    MmsResult (MMS_CALL *updatePanelMarquee)(void*, MmsHandle draft, int32_t frame, uint32_t row);
    /* selection.members.read or .edit, UI thread. NULL,0 reads metadata.
       Selected accessory identities follow the complete display order.
       A short buffer publishes selectedCount only. Other errors publish
       nothing. Model mode retains the marks but cannot edit them. */
    MmsResult (MMS_CALL *readRows)(void*, MmsRowSelectionV1* out,
        MmsObjectRef* selected, uint32_t capacity);
    /* selection.members.edit + ui.command, direct command only. Staged
       until successful return. REPLACE or ADD with one target and
       TOGGLE_ROW set the visible name anchor and activate an accessory
       when it becomes selected. Multiple targets, REMOVE and CLEAR
       clear the anchor without changing the active accessory. CLEAR
       takes NULL,0. EXTEND_ROWS replaces and ADD_ROW_RANGE includes the
       closed range from the current anchor, across the four global names
       then all accessories. Both preserve the anchor and active accessory.
       No key selection, scene edit or undo entry. */
    MmsResult (MMS_CALL *applyRows)(void*, const MmsRowSelectionV1* expected,
        uint32_t operation, const MmsTimelineRowV1* rows, uint32_t count);
    /* selection.members.edit + ui.command, direct command only. Stage a
       nonempty array of distinct header states with the unchanged
       readModelMembers header. Offscreen groups are valid. After a change
       reacquire the row mapping. No change to membership or key selection,
       no history entry. A failed command leaves all headers unchanged. */
    MmsResult (MMS_CALL *applyModelGroups)(void*, const MmsModelSelectionV1* expected,
        const MmsModelGroupStateV1* groups, uint32_t count);
} MmsSelectionApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsSelectionKeyV1) == 20 && offsetof(MmsSelectionKeyV1, frame) == 12);
static_assert(offsetof(MmsSelectionKeyV1, flags) == 16);
static_assert(sizeof(MmsTimelineSelectionV1) == 40 && offsetof(MmsTimelineSelectionV1, projectEpoch) == 8);
static_assert(offsetof(MmsTimelineSelectionV1, selectionRevision) == 24 && offsetof(MmsTimelineSelectionV1, modelSlot) == 32);
static_assert(sizeof(MmsTimelineRangeV1) == 16 && offsetof(MmsTimelineRangeV1, firstRow) == 8);
static_assert(sizeof(MmsModelMemberV1) == 12 && offsetof(MmsModelMemberV1, track) == 8);
static_assert(sizeof(MmsModelSelectionV1) == 72 && offsetof(MmsModelSelectionV1, object) == 8 &&
              offsetof(MmsModelSelectionV1, projectEpoch) == 32 && offsetof(MmsModelSelectionV1, rowsRevision) == 48 &&
              offsetof(MmsModelSelectionV1, selectionRevision) == 56 && offsetof(MmsModelSelectionV1, memberCount) == 68);
static_assert(sizeof(MmsModelMarksV1) == 88 && offsetof(MmsModelMarksV1, object) == 8 &&
              offsetof(MmsModelMarksV1, projectEpoch) == 32 && offsetof(MmsModelMarksV1, modelSlot) == 48 &&
              offsetof(MmsModelMarksV1, activeBone) == 56 && offsetof(MmsModelMarksV1, displayMark) == 60 &&
              offsetof(MmsModelMarksV1, morphPanel) == 64 && offsetof(MmsModelMarksV1, focusedBone) == 80 &&
              offsetof(MmsModelMarksV1, morphCount) == 84);
static_assert(sizeof(MmsBoneEditsV1) == 64 && offsetof(MmsBoneEditsV1, object) == 8 &&
              offsetof(MmsBoneEditsV1, projectEpoch) == 32 && offsetof(MmsBoneEditsV1, sceneRevision) == 40 &&
              offsetof(MmsBoneEditsV1, modelSlot) == 48 && offsetof(MmsBoneEditsV1, boneCount) == 52 &&
              offsetof(MmsBoneEditsV1, frame) == 56 && offsetof(MmsBoneEditsV1, available) == 60);
static_assert(sizeof(MmsTimelinePanelTrackV1) == 16 && offsetof(MmsTimelinePanelTrackV1, row) == 12);
static_assert(sizeof(MmsTimelineRowV1) == 32 && offsetof(MmsTimelineRowV1, kind) == 24 &&
              offsetof(MmsTimelineRowV1, reserved) == 28);
static_assert(sizeof(MmsRowSelectionV1) == 112 && offsetof(MmsRowSelectionV1, projectEpoch) == 8 &&
              offsetof(MmsRowSelectionV1, sceneRevision) == 16 && offsetof(MmsRowSelectionV1, rowsRevision) == 24 &&
              offsetof(MmsRowSelectionV1, selectionRevision) == 32 && offsetof(MmsRowSelectionV1, activeAccessory) == 40 &&
              offsetof(MmsRowSelectionV1, anchor) == 64 && offsetof(MmsRowSelectionV1, modelSlot) == 96 &&
              offsetof(MmsRowSelectionV1, globalRowMask) == 100 && offsetof(MmsRowSelectionV1, accessoryCount) == 104 &&
              offsetof(MmsRowSelectionV1, selectedCount) == 108);
static_assert(sizeof(MmsModelGroupStateV1) == 8 && offsetof(MmsModelGroupStateV1, expanded) == 4);
static_assert(sizeof(MmsSelectionApiV1) == 176 && offsetof(MmsSelectionApiV1, readTimeline) == 16);
static_assert(offsetof(MmsSelectionApiV1, applyModelGroups) == 168);
static_assert(offsetof(MmsSelectionApiV1, readRows) == 152 && offsetof(MmsSelectionApiV1, applyRows) == 160);
static_assert(offsetof(MmsSelectionApiV1, readPanelRange) == 128 &&
              offsetof(MmsSelectionApiV1, beginPanelMarquee) == 136 &&
              offsetof(MmsSelectionApiV1, updatePanelMarquee) == 144);
static_assert(offsetof(MmsSelectionApiV1, beginPanelMove) == 120);
static_assert(offsetof(MmsSelectionApiV1, readBoneEdits) == 112);
static_assert(offsetof(MmsSelectionApiV1, readModelMarks) == 104);
static_assert(offsetof(MmsSelectionApiV1, applyTimeline) == 24 && offsetof(MmsSelectionApiV1, beginTimelineMove) == 32);
static_assert(offsetof(MmsSelectionApiV1, readTimelineRange) == 40 && offsetof(MmsSelectionApiV1, beginMarquee) == 48);
static_assert(offsetof(MmsSelectionApiV1, readMarquee) == 56 && offsetof(MmsSelectionApiV1, commitMarquee) == 64);
static_assert(offsetof(MmsSelectionApiV1, cancelMarquee) == 72 && offsetof(MmsSelectionApiV1, readMarqueeResult) == 80);
static_assert(offsetof(MmsSelectionApiV1, readModelMembers) == 88 && offsetof(MmsSelectionApiV1, applyModelMembers) == 96);
#endif
#endif
