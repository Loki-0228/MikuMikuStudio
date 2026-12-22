#pragma once

#include <Windows.h>
#include "curve_coordinates.hpp"

namespace mikumikustudio {

class MMDApp;

namespace interpolation_ui {

inline constexpr COLORREF kHandleColor = RGB(255, 0, 0);
inline constexpr int kHandleWidth = 2;

inline void DrawHandleCross(HDC dc, POINT center, int radius) {
    MoveToEx(dc, center.x - radius, center.y - radius, nullptr);
    LineTo(dc, center.x + radius, center.y + radius);
    MoveToEx(dc, center.x + radius, center.y - radius, nullptr);
    LineTo(dc, center.x - radius, center.y + radius);
}

inline void DrawControlLinks(HDC dc, const POINT* points) {
    MoveToEx(dc, points[0].x, points[0].y, nullptr);
    LineTo(dc, points[1].x, points[1].y);
    MoveToEx(dc, points[3].x, points[3].y, nullptr);
    LineTo(dc, points[2].x, points[2].y);
}

inline void DrawControlPair(HDC dc, const POINT* points,
                            int radius = kHandleRadius, int width = kHandleWidth) {
    const HPEN pen = CreatePen(PS_SOLID, width, kHandleColor);
    const HGDIOBJ previous = SelectObject(dc, GetStockObject(BLACK_PEN));
    if (pen) {
        SelectObject(dc, pen);
        DrawHandleCross(dc, points[1], radius);
        DrawHandleCross(dc, points[2], radius);
        SelectObject(dc, GetStockObject(BLACK_PEN));
        DeleteObject(pen);
    }
    DrawControlLinks(dc, points);
    SelectObject(dc, previous);
}

struct RateCurve {
    int x1, y1, x2, y2;
};

void DrawRateCurve(MMDApp& app, const RateCurve& curve);
void DrawRateControls(MMDApp& app, const RateCurve& curve);

}  // namespace interpolation_ui

bool BeginInterpolationControlDrag(MMDApp* app, POINT pointer);

#if !MMD_ORIGINAL_PROFILE
namespace curve_host {
// A standalone control host keeps its subclass route. The main window
// offers presses to registered input regions before the native panel.
void RouteCurvePressThroughMain(MMDApp&) noexcept;
bool MainRoutesCurvePress(MMDApp&) noexcept;
bool HandleCurvePress(MMDApp&, UINT, WPARAM, LPARAM);
bool CancelNativeCurveDrag(MMDApp&);
bool ValueDragActive(MMDApp&) noexcept;
}
#endif

}  // namespace mikumikustudio
