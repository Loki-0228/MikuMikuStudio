#ifndef MMS_TIMELINE_H
#define MMS_TIMELINE_H
#include "plugin.h"
#define MMS_TIMELINE_SERVICE "mms.timeline"
#define MMS_TIMELINE_CAMERA 0u
#define MMS_TIMELINE_LIGHT 1u
#define MMS_TIMELINE_SHADOW 2u
#define MMS_TIMELINE_GRAVITY 3u
#define MMS_TIMELINE_ACCESSORY 4u
#define MMS_TIMELINE_BONE 5u
#define MMS_TIMELINE_MORPH 6u
#define MMS_TIMELINE_DISPLAY 7u
#define MMS_TIMELINE_GROUP 8u
#define MMS_TIMELINE_GLOBAL_ROW_MASK 0x0Fu
#define MMS_TIMELINE_SELECTED 1u
#define MMS_TIMELINE_COLLAPSED 2u
#define MMS_TIMELINE_REPEAT 4u
#define MMS_TIMELINE_MARQUEE 1u
#define MMS_TIMELINE_DRAG_EXISTING 2u
#define MMS_TIMELINE_DRAG_NEW 4u
#define MMS_TIMELINE_ACCESSORY_SELECTED 1u
#define MMS_TIMELINE_ACCESSORY_ACTIVE 2u
#define MMS_TIMELINE_TRACK_FACIAL 8u
#define MMS_TIMELINE_KEY_PARTIAL 8u
#define MMS_TIMELINE_TEXT_UTF8 0u
#define MMS_TIMELINE_TEXT_STORED 1u
#define MMS_TIMELINE_LABEL_EXPANDED 1u
#define MMS_TIMELINE_LABEL_MARKED 2u
#define MMS_TIMELINE_LABEL_SELECTED 4u
/* Viewport edit mode values matching MmsTimelineViewV1::editMode and ViewportEditMode.
   TOOL_DRAG is a read-only transient drag state. BOX_SELECT is original-profile only;
   SCALE is modern-profile only. */
#define MMS_EDIT_MODE_SELECT 0
#define MMS_EDIT_MODE_BOX_SELECT 1
#define MMS_EDIT_MODE_NONE 2
#define MMS_EDIT_MODE_ROTATE 3
#define MMS_EDIT_MODE_MOVE 4
#define MMS_EDIT_MODE_TOOL_DRAG 5
#define MMS_EDIT_MODE_SCALE 6
#pragma pack(push, 8)
/* Slot numbers identify native nonnegative keys only within this capture.
   ownerSlot is UINT32_MAX for global tracks. row is zero-based within the
   accessory list or model panel, 0 for single tracks and UINT32_MAX for
   selected keys outside the view. Repeated rows share one key and carry
   REPEAT on every occurrence after the first. frame is the committed frame.
   Selected positive frames are displayed at frame + previewDelta. */
typedef struct MmsTimelineKeyV1 {
    uint32_t kind, ownerSlot, slot, frame, row, flags;
} MmsTimelineKeyV1;
typedef struct MmsTimelineViewV1 {
    MmsHeader h;
    int32_t firstFrame, previewDelta;
    uint32_t columnCount, modelSlot, flags, keyCount;
    int32_t listScroll;
    /* Retained global track-name selection. Bit (1u << kind) for CAMERA
       through GRAVITY, including in model mode and metadata-only reads.
       Zero and multiple bits are valid. Independent of key selection,
       visible columns and the separately reported accessory row marks. */
    uint32_t globalRowMask;
    /* Origin of the last native timeline selection gesture, in the
       timeline drawing surface's unscaled template coordinates. The
       surface includes the track list and ruler. These are retained
       after release. Only MARQUEE indicates an active native gesture.
       Use mms.ui.timeline for component-local DIP and cell hit testing. */
    int32_t marqueeAnchorX, marqueeAnchorY;
    /* Signed live playhead frame and viewport edit mode (ViewportEditMode). */
    int32_t currentFrame, editMode;
} MmsTimelineViewV1;
/* All loaded accessories, including offscreen tracks and tracks without a
   key in the current columns. Tracks are sorted by (order, ownerSlot), both
   in 0..254. Use the scene object ID and generation across calls. Slots
   and positions can be reused. cursor is the native nonnegative key slot.
   SELECTED marks the whole row. ACTIVE marks an active playback cursor. */
typedef struct MmsAccessoryTrackV1 {
    MmsObjectRef object;
    uint32_t ownerSlot, order, cursor, flags;
} MmsAccessoryTrackV1;
typedef struct MmsAccessoryTracksV1 {
    MmsHeader h;
    uint32_t count, selectedSlot; /* UINT32_MAX when no current accessory */
    int32_t listScroll; /* zero-based index of the first accessory row */
    uint32_t reserved;
} MmsAccessoryTracksV1;
/* Active model, in source order: pinned root bone (group 0), display
   track (1), group headers (2..groupCount-1), morph references, bone
   references. Repeated references are distinct entries. index identifies
   the bone, morph or header; UINT32_MAX for DISPLAY. row is the native
   grid row in 0..199 or UINT32_MAX when scrolled out. A collapsed member
   carries COLLAPSED and its header row. TRACK_FACIAL identifies the
   model's dedicated facial header when present. */
typedef struct MmsModelTrackV1 {
    uint32_t kind, index, group, row, flags;
} MmsModelTrackV1;
/* One logical key independent of row visibility and repetition. index is
   the business track index (UINT32_MAX for DISPLAY). slot refers only to
   this sample, UINT32_MAX on negative frames. SELECTED marks a fully
   selected key. KEY_PARTIAL marks a partially selected display cell. */
typedef struct MmsModelTimelineKeyV1 {
    uint32_t kind, index, slot;
    int32_t frame;
    uint32_t flags;
} MmsModelTimelineKeyV1;
typedef struct MmsModelTracksV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t rowsRevision;
    MmsTimelineViewV1 view;
    uint32_t count, boneCount, morphCount, groupCount;
} MmsModelTracksV1;
/* One record per readModelTracks entry, including repeated members.
   offset is the start of the primary then alternate bytes in caller storage.
   Neither slot is terminated or filled from the opposite language.
   EXPANDED is the stored header state (including the pinned headers).
   MARKED is a per-reference mark. SELECTED follows the editor selection:
   the referenced bone or the individual morph occurrence.
   fallbackOrdinal is the one-based PMX generated-name sequence number
   while a missing alternate still uses the primary text, zero otherwise.
   Equal explicitly authored slots have no fallback ordinal. */
typedef struct MmsModelTrackLabelV1 {
    uint32_t kind, index, group, flags;
    uint32_t offset, primaryBytes, alternateBytes, fallbackOrdinal;
} MmsModelTrackLabelV1;
/* Inputs: h, object and rowsRevision from readModelTracks, format.
   UTF8 requests full text. STORED requests the bounded narrow text of
   each display slot (normally CP932), without padding or transcoding.
   Outputs: count, byteCount and groupCount. Re-read text and marks on
   changes even when geometry is unchanged. */
typedef struct MmsModelTrackLabelsV1 {
    MmsHeader h;
    MmsObjectRef object;
    uint64_t rowsRevision;
    uint32_t format, count, byteCount, groupCount;
} MmsModelTrackLabelsV1;
/* Owner thread only. modelSlot == UINT32_MAX denotes camera/accessory mode.
   Pass NULL, 0 for viewport metadata only (keyCount = 0). Otherwise supply
   caller-owned storage for visible keys plus selected keys during a drag.
   On insufficient capacity MMS_E_MEMORY publishes the required keyCount in
   out only, leaving keys unchanged. Each retry samples a new coherent view.
   Other failures leave both outputs unchanged. No pointers are retained. */
typedef struct MmsTimelineApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *readView)(void* context, MmsTimelineViewV1* out,
        MmsTimelineKeyV1* keys, uint32_t capacity);
    /* Owner thread only. Initialize out->h to the full 1.0 header. Pass
       NULL, 0 for metadata including count. Otherwise use non-overlapping
       caller storage. A short buffer returns MMS_E_MEMORY and writes only
       out->count. Other failures preserve both outputs. Each call takes a
       fresh sample. No caller pointer is retained. */
    MmsResult (MMS_CALL *readAccessoryTracks)(void* context, MmsAccessoryTracksV1* out,
        MmsAccessoryTrackV1* tracks, uint32_t capacity);
    /* Owner thread. Pass NULL,0 independently to omit either array.
       out->count always counts all tracks. Omitting keys skips the key
       scan and sets view.keyCount to 0. Otherwise capture all keys in
       the current columns including scrolled-out tracks, plus selected
       keys during a drag. Use the embedded view from this call. A short
       array publishes only count and view.keyCount with MMS_E_MEMORY.
       Other errors preserve all outputs. Buffers must not overlap.
       No active model returns MMS_E_NOT_FOUND. rowsRevision is zero
       before the first grid publication; never bind such a sample to UI. */
    MmsResult (MMS_CALL *readModelTracks)(void* context, MmsModelTracksV1* out,
        MmsModelTrackV1* tracks, uint32_t capacity, MmsModelTimelineKeyV1* keys, uint32_t keyCapacity);
    /* Owner thread, active model only. A zero revision is valid only when
       no grid has been published. Pass NULL,0 for both buffers to size.
       Supply both non-overlapping buffers for data. A short read returns
       MMS_E_MEMORY with only count and byteCount changed. Other failures
       publish nothing. Each success is a fresh complete snapshot. */
    MmsResult (MMS_CALL *readModelTrackLabels)(void* context, MmsModelTrackLabelsV1* inout,
        MmsModelTrackLabelV1* labels, uint32_t capacity, char* text, uint32_t textCapacity);
} MmsTimelineApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsTimelineKeyV1) == 24 && offsetof(MmsTimelineKeyV1, row) == 16);
static_assert(sizeof(MmsTimelineViewV1) == 56 && offsetof(MmsTimelineViewV1, keyCount) == 28);
static_assert(offsetof(MmsTimelineViewV1, globalRowMask) == 36);
static_assert(offsetof(MmsTimelineViewV1, marqueeAnchorX) == 40 && offsetof(MmsTimelineViewV1, marqueeAnchorY) == 44);
static_assert(offsetof(MmsTimelineViewV1, currentFrame) == 48 && offsetof(MmsTimelineViewV1, editMode) == 52);
static_assert(sizeof(MmsAccessoryTracksV1) == 24 && offsetof(MmsAccessoryTracksV1, count) == 8 &&
              offsetof(MmsAccessoryTracksV1, listScroll) == 16);
static_assert(sizeof(MmsAccessoryTrackV1) == 40 && offsetof(MmsAccessoryTrackV1, ownerSlot) == 24 &&
              offsetof(MmsAccessoryTrackV1, cursor) == 32 && offsetof(MmsAccessoryTrackV1, flags) == 36);
static_assert(sizeof(MmsModelTrackV1) == 20 && offsetof(MmsModelTrackV1, flags) == 16);
static_assert(sizeof(MmsModelTimelineKeyV1) == 20 && offsetof(MmsModelTimelineKeyV1, frame) == 12);
static_assert(sizeof(MmsModelTracksV1) == 112 && offsetof(MmsModelTracksV1, rowsRevision) == 32 &&
              offsetof(MmsModelTracksV1, view) == 40 && offsetof(MmsModelTracksV1, count) == 96);
static_assert(sizeof(MmsModelTrackLabelV1) == 32 && offsetof(MmsModelTrackLabelV1, offset) == 16 &&
              offsetof(MmsModelTrackLabelV1, fallbackOrdinal) == 28);
static_assert(sizeof(MmsModelTrackLabelsV1) == 56 && offsetof(MmsModelTrackLabelsV1, rowsRevision) == 32 &&
              offsetof(MmsModelTrackLabelsV1, format) == 40 && offsetof(MmsModelTrackLabelsV1, byteCount) == 48);
static_assert(sizeof(MmsTimelineApiV1) == 48 && offsetof(MmsTimelineApiV1, readView) == 16 &&
              offsetof(MmsTimelineApiV1, readAccessoryTracks) == 24 &&
              offsetof(MmsTimelineApiV1, readModelTracks) == 32 &&
              offsetof(MmsTimelineApiV1, readModelTrackLabels) == 40);
#endif
#endif
