#ifndef MMS_UI_STYLE_H
#define MMS_UI_STYLE_H
#include "plugin.h"

/* queryService("mms.ui.style", 1, 0, ...).
   Host UI metrics, DPI scaling, system palette, and global semantic theme
   tokens with accessibility priority (system high-contrast > theme override
   > host default). All calls require the UI thread. Colors are packed
   RGBA8888 (R in low byte). */
#define MMS_UI_THEME_DARK 1u
#define MMS_UI_THEME_HIGH_CONTRAST 2u
#define MMS_UI_THEME_REDUCED_MOTION 4u

#define MMS_UI_DENSITY_COMPACT 0u
#define MMS_UI_DENSITY_STANDARD 1u
#define MMS_UI_DENSITY_SPACIOUS 2u

#define MMS_UI_THEME_SOURCE_HOST_DEFAULT 0u
#define MMS_UI_THEME_SOURCE_OVERRIDE 1u
#define MMS_UI_THEME_SOURCE_HIGH_CONTRAST 2u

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

typedef struct MmsUiThemeTokensV1 {
	MmsHeader h;
	uint64_t themeRevision;
	uint32_t flags, density, source, popupBg;
	uint32_t divider, success, warning, error;
	float radiusSmallDip, radiusMediumDip;
	MmsUiPaletteV1 palette;
} MmsUiThemeTokensV1;

typedef struct MmsUiThemeOverrideV1 {
	MmsHeader h;
	uint32_t flags, density;
	MmsUiPaletteV1 palette;
	uint32_t popupBg, divider, success, warning;
	uint32_t error;
	float radiusSmallDip, radiusMediumDip;
	uint32_t reserved;
} MmsUiThemeOverrideV1;

typedef struct MmsUiStyleApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *getMetrics)(void*, MmsUiStyleMetricsV1*);
	MmsResult (MMS_CALL *getPalette)(void*, MmsUiPaletteV1*);
	MmsResult (MMS_CALL *dipToPx)(void*, float dip, float* outPx);
	MmsResult (MMS_CALL *pxToDip)(void*, float px, float* outDip);
	MmsResult (MMS_CALL *getTheme)(void*, MmsUiThemeTokensV1*);
	MmsResult (MMS_CALL *setThemeOverride)(void*, const MmsUiThemeOverrideV1*);
	MmsResult (MMS_CALL *clearThemeOverride)(void*);
} MmsUiStyleApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiStyleMetricsV1) == 40, "MMS UI style metrics");
static_assert(sizeof(MmsUiPaletteV1) == 48, "MMS UI palette");
static_assert(sizeof(MmsUiThemeTokensV1) == 104, "MMS UI theme tokens");
static_assert(sizeof(MmsUiThemeOverrideV1) == 96, "MMS UI theme override");
static_assert(sizeof(MmsUiStyleApiV1) == 72, "MMS UI style API");
#endif
#endif
