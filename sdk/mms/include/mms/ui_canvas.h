#ifndef MMS_UI_CANVAS_H
#define MMS_UI_CANVAS_H
#include "plugin.h"

/* queryService("mms.ui.canvas", 1, 0, ...).
   Host-owned CPU BGRA32 2D drawing, clip-stack, and hit-test service for plugin
   UI surfaces. No raw HWND or GDI handle is exposed. All calls require the UI
   thread. Canvases are retired automatically when the owning plugin unloads. */
#pragma pack(push, 8)
typedef struct MmsUiCanvasDescV1 {
	MmsHeader h;
	uint32_t width, height, dpi, flags;
} MmsUiCanvasDescV1;

typedef struct MmsUiCanvasRectV1 {
	float x, y, width, height;
} MmsUiCanvasRectV1;

typedef struct MmsUiCanvasPixelsV1 {
	MmsHeader h;
	MmsHandle lease;
	const uint8_t* data;
	uint32_t width, height, strideBytes, reserved;
} MmsUiCanvasPixelsV1;

typedef struct MmsUiCanvasApiV1 {
	MmsHeader h;
	void* context;
	MmsResult (MMS_CALL *create)(void*, const MmsUiCanvasDescV1*, MmsHandle*);
	MmsResult (MMS_CALL *destroy)(void*, MmsHandle);
	MmsResult (MMS_CALL *clear)(void*, MmsHandle, uint32_t rgba);
	MmsResult (MMS_CALL *fillRect)(void*, MmsHandle, const MmsUiCanvasRectV1*, uint32_t rgba);
	MmsResult (MMS_CALL *strokeRect)(void*, MmsHandle, const MmsUiCanvasRectV1*, float thickness, uint32_t rgba);
	MmsResult (MMS_CALL *drawLine)(void*, MmsHandle, float x0, float y0, float x1, float y1, uint32_t rgba);
	MmsResult (MMS_CALL *pushClip)(void*, MmsHandle, const MmsUiCanvasRectV1*);
	MmsResult (MMS_CALL *popClip)(void*, MmsHandle);
	MmsResult (MMS_CALL *hitTestRect)(void*, MmsHandle, const MmsUiCanvasRectV1*, float x, float y, uint32_t* outHit);
	MmsResult (MMS_CALL *acquirePixels)(void*, MmsHandle, MmsUiCanvasPixelsV1*);
	MmsResult (MMS_CALL *releasePixels)(void*, MmsHandle);
} MmsUiCanvasApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsUiCanvasDescV1) == 24, "MMS UI canvas desc");
static_assert(sizeof(MmsUiCanvasRectV1) == 16, "MMS UI canvas rect");
static_assert(sizeof(MmsUiCanvasPixelsV1) == 40, "MMS UI canvas pixels");
static_assert(sizeof(MmsUiCanvasApiV1) == 104, "MMS UI canvas API");
#endif
#endif
