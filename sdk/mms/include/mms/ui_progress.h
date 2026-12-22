#ifndef MMS_UI_PROGRESS_H
#define MMS_UI_PROGRESS_H
#include "plugin.h"

#define MMS_UI_PROGRESS_SERVICE "mms.ui.progress"

/* Creation flags for MmsUiProgressDescV1.flags. */
#define MMS_UI_PROGRESS_FLAG_TOPMOST_DEFAULT 1u
#define MMS_UI_PROGRESS_FLAG_ALLOW_MINIMIZE  2u
#define MMS_UI_PROGRESS_FLAG_DUAL_BAR        4u /* Show secondary single-frame / substep progress bar. */

/* Update flags for MmsUiProgressUpdateV1.flags. */
#define MMS_UI_PROGRESS_UPDATE_FRACTION       1u /* Use explicit progress [0.0..1.0] even when total > 0. */
#define MMS_UI_PROGRESS_UPDATE_FORCE          2u /* Bypass frame throttling and repaint immediately. */
#define MMS_UI_PROGRESS_UPDATE_SUBSTEP        4u /* Update secondary bar with subProgress / subStageTextUtf8. */
#define MMS_UI_PROGRESS_UPDATE_RENDER_COMPUTE 8u /* Plugin render-time compute step; auto-allocates 100+10/100 if weightRatio <= 0. */

/* Per-plugin and global handle quotas. */
#define MMS_UI_PROGRESS_MAX_PER_PLUGIN 8u
#define MMS_UI_PROGRESS_MAX_TOTAL      32u

#pragma pack(push, 8)
/* Real-progress popup descriptor.
   No background image and no cached-duration estimation are supported by the
   native host; plugins supply actual progress values and display text for the
   current stage and item. Strings are borrowed only during the call (UTF-8). */
typedef struct MmsUiProgressDescV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    const char* titleUtf8;
    const char* initialStageUtf8;
} MmsUiProgressDescV1;

/* Real-progress update payload.
   progress must be finite and in [0.0, 1.0] when used; otherwise if total > 0
   the host computes clamp(current / total, 0.0, 1.0). Strings are optional
   (NULL leaves the previous text unchanged) and borrowed only during the call. */
typedef struct MmsUiProgressUpdateV1 {
    MmsHeader h;
    float progress;
    uint32_t flags;
    uint64_t current;
    uint64_t total;
    const char* stageTextUtf8;
    const char* itemTextUtf8;
    float subProgress;           /* Secondary [0.0..1.0] progress when MMS_UI_PROGRESS_UPDATE_SUBSTEP is set. */
    float weightRatio;           /* Optional compute weight ratio; <= 0 with RENDER_COMPUTE auto-allocates 100+10/100. */
    const char* subStageTextUtf8; /* Optional secondary stage label (UTF-8). */
} MmsUiProgressUpdateV1;

/* mms.ui.progress 1.0 (UI thread only).
   Opens a non-modal standalone popup window with a topmost toggle checkbox that
   never blocks moving/minimizing the main window or switching to other apps.
   Handles still open when a plugin unloads are automatically closed. */
typedef struct MmsUiProgressApiV1 {
    MmsHeader h;
    void* context;
    MmsResult (MMS_CALL *begin)(void*, const MmsUiProgressDescV1* desc, MmsHandle* outHandle);
    MmsResult (MMS_CALL *update)(void*, MmsHandle handle, const MmsUiProgressUpdateV1* state);
    MmsResult (MMS_CALL *end)(void*, MmsHandle handle, MmsResult finalResult, const char* finalTextUtf8);
    MmsResult (MMS_CALL *setTopmost)(void*, MmsHandle handle, uint32_t enabled);
} MmsUiProgressApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiProgressDescV1) == 32 &&
              offsetof(MmsUiProgressDescV1, flags) == 8 &&
              offsetof(MmsUiProgressDescV1, titleUtf8) == 16 &&
              offsetof(MmsUiProgressDescV1, initialStageUtf8) == 24,
              "MMS UI progress desc 1.0");
static_assert(sizeof(MmsUiProgressUpdateV1) == 64 &&
              offsetof(MmsUiProgressUpdateV1, progress) == 8 &&
              offsetof(MmsUiProgressUpdateV1, flags) == 12 &&
              offsetof(MmsUiProgressUpdateV1, current) == 16 &&
              offsetof(MmsUiProgressUpdateV1, total) == 24 &&
              offsetof(MmsUiProgressUpdateV1, stageTextUtf8) == 32 &&
              offsetof(MmsUiProgressUpdateV1, itemTextUtf8) == 40 &&
              offsetof(MmsUiProgressUpdateV1, subProgress) == 48 &&
              offsetof(MmsUiProgressUpdateV1, weightRatio) == 52 &&
              offsetof(MmsUiProgressUpdateV1, subStageTextUtf8) == 56,
              "MMS UI progress update 1.0");
static_assert(sizeof(MmsUiProgressApiV1) == 48 &&
              offsetof(MmsUiProgressApiV1, begin) == 16 &&
              offsetof(MmsUiProgressApiV1, update) == 24 &&
              offsetof(MmsUiProgressApiV1, end) == 32 &&
              offsetof(MmsUiProgressApiV1, setTopmost) == 40,
              "MMS UI progress API 1.0");
#endif
#endif
