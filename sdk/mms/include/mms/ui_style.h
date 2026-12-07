#ifndef MMS_UI_STYLE_H
#define MMS_UI_STYLE_H
#include "plugin.h"

/* queryService("mms.ui.style", 1, 0, ...).
   Read-only host UI metrics, DPI scaling, and system theme palette service.
   All calls require the UI thread. Colors are packed RGBA8888 (R in low byte). */
#pragma pack(push, 8)
typedef struct MmsUiStyleMetricsV1 {
	MmsHeader h;
	uint32_t dpi, scalePercent;
	float baseFontDip, rowHeightDip, paddingDip, gapDip, borderDip, focusRingDip;
} MmsUiStyleMetricsV1;

typedef struct MmsUiPaletteV1 {
	MmsHeader h;
	uint32_t windowBg, panelBg, controlBg, textPrimary;
	uint32_t textMuted, accent, accentText, border;
	uint32_t highlight, disabledText;
} MmsUiPaletteV1;

typedef struct MmsUiStyleApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getMetrics)(void*, MmsUiStyleMetricsV1*);
	MmsResult (MMS_CALL *getPalette)(void*, MmsUiPaletteV1*);
	MmsResult (MMS_CALL *dipToPx)(void*, float dip, float* outPx);
	MmsResult (MMS_CALL *pxToDip)(void*, float px, float* outDip);
} MmsUiStyleApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiStyleMetricsV1) == 40, "MMS UI style metrics");
static_assert(sizeof(MmsUiPaletteV1) == 48, "MMS UI palette");
static_assert(sizeof(MmsUiStyleApiV1) == 48, "MMS UI style API");
#endif
#endif
