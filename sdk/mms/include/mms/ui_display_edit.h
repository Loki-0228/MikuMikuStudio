#ifndef MMS_UI_DISPLAY_EDIT_H
#define MMS_UI_DISPLAY_EDIT_H
#include "pose.h"

#define MMS_UI_DISPLAY_EDIT_SERVICE "mms.ui.display.edit"

#pragma pack(push, 8)
/* mms.ui.display.edit 1.0. UI thread. Requires ui.input, ui.command and
   pose.keys.edit. In the region's direct DOWN callback, request capture
   before beginDraft. Supply at least one ordered delta for one model.
   Each after value and identity must equal its before counterpart.
   On MOVE and UP pass the complete candidate to updateDraft. Keep the
   original model, key samples, fields, indices and before values fixed.
   readDraft reports the last applied preview. Initialize out.h and supply
   the IK and parent buffers as for mms.pose.previewDisplayKeys.
   On UP call updateDraft and then commitDraft. Publication waits for a
   successful handled callback and release of capture. Missing either
   request cancels the gesture. MOVE and UP allow explicit cancellation.
   readResult returns BUSY while live, then reports the outcome of this
   client's most recent display draft. */
typedef struct MmsUiDisplayEditApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *beginDraft)(void*, MmsHandle region, const MmsDisplayKeyModelEditV1* baseline,
                                     MmsHandle* draft);
    MmsResult (MMS_CALL *updateDraft)(void*, MmsHandle draft, const MmsDisplayKeyModelEditV1* request);
    MmsResult (MMS_CALL *commitDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *cancelDraft)(void*, MmsHandle draft);
    MmsResult (MMS_CALL *readDraft)(void*, MmsHandle draft, MmsDisplayKeyPreviewV1* out,
                                    uint8_t* ik, uint32_t ikCapacity,
                                    MmsDisplayParentStateV1* parents, uint32_t parentCapacity);
    MmsResult (MMS_CALL *readResult)(void*, MmsHandle draft, MmsResult* outcome);
} MmsUiDisplayEditApiV1;
#pragma pack(pop)
#ifdef __cplusplus
static_assert(sizeof(MmsUiDisplayEditApiV1) == 64 && alignof(MmsUiDisplayEditApiV1) == 8);
static_assert(offsetof(MmsUiDisplayEditApiV1, h) == 0 && offsetof(MmsUiDisplayEditApiV1, context) == 8);
static_assert(offsetof(MmsUiDisplayEditApiV1, beginDraft) == 16 && offsetof(MmsUiDisplayEditApiV1, updateDraft) == 24);
static_assert(offsetof(MmsUiDisplayEditApiV1, commitDraft) == 32 && offsetof(MmsUiDisplayEditApiV1, cancelDraft) == 40);
static_assert(offsetof(MmsUiDisplayEditApiV1, readDraft) == 48 && offsetof(MmsUiDisplayEditApiV1, readResult) == 56);
#endif
#endif
