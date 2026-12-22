#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mms/ui_gesture.h>
#include <mms/ui_style.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace sample {
using Point = MmsUiGeometryPointV1;
struct View {
    double zoom = 1;
    Point pan{};
};

struct Plot {
    int width{}, height{};
    UINT dpi = 96;
    MmsUiThemeTokensV1 theme{};
    int px(double dip) const noexcept { return int(std::lround(dip * dpi / 96.0)); }
    double dip(int pixels) const noexcept { return pixels * 96.0 / dpi; }
    int top() const noexcept { return px(44); }
    int bottom() const noexcept { return height - (height >= px(176) ? px(26) : 0); }
    Point center() const noexcept { return {dip(width) / 2, dip(top() + bottom()) / 2}; }

    // Keep a portion of the example visible, even after a large drag.
    View transform(View base, Point anchor, Point delta, double factor) const noexcept {
        const double zoom = std::clamp(base.zoom * factor, 0.5, 8.0);
        const auto c = center();
        const double ratio = zoom / base.zoom;
        const auto offset = [&](double origin, double cursor, double pan, double move, double extent) {
            const double limit = extent * (0.25 + 0.35 * zoom);
            return std::clamp(pan * ratio + (cursor - origin) * (1 - ratio) + move, -limit, limit);
        };
        return {zoom, {offset(c.x, anchor.x, base.pan.x, delta.x, dip(width)),
                       offset(c.y, anchor.y, base.pan.y, delta.y, dip(std::max(0, bottom() - top())))}};
    }

    void draw(HDC dc, View view, HFONT font, const wchar_t* hint, bool focused) const noexcept {
        const auto& palette = theme.palette;
        const auto color = [&](uint32_t token, int fallback) {
            return theme.h.size ? COLORREF(token & 0xffffffu) : GetSysColor(fallback);
        };
        const auto bg = color(palette.windowBg, COLOR_WINDOW);
        const auto bar = color(palette.panelBg, COLOR_BTNFACE);
        const auto text = color(palette.textPrimary, COLOR_WINDOWTEXT);
        const auto edge = color(palette.border, COLOR_ACTIVEBORDER);
        const auto accent = color(palette.accent, COLOR_HIGHLIGHT);
        const auto saved = SaveDC(dc);
        if (!saved) return;
        SelectObject(dc, GetStockObject(DC_PEN));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, text);
        const auto fill = [&](RECT rect, COLORREF value) {
            SetDCBrushColor(dc, value);
            FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        const auto label = [&](const wchar_t* value, RECT r, UINT flags) {
            DrawTextW(dc, value, -1, &r, flags | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        };
        fill({0, 0, width, height}, bar);
        wchar_t value[24]{};
        swprintf_s(value, L"%d%%", int(std::lround(view.zoom * 100)));
        if (width >= px(208)) label(value, {px(10), 0, width - px(154), top()}, DT_LEFT);
        if (height > bottom()) label(hint, {px(10), bottom(), width - px(8), height}, DT_LEFT);
        const RECT canvas{0, top(), width, bottom()};
        fill(canvas, bg);
        IntersectClipRect(dc, 0, top(), width, bottom());
        const auto c = center();
        const int cx = px(c.x + view.pan.x), cy = px(c.y + view.pan.y);
        const int dx = std::max(1, int(width * 0.195 * view.zoom));
        const int dy = std::max(1, int((bottom() - top()) * 0.31 * view.zoom));
        const auto line = [&](int x, int y, int ex, int ey) {
            MoveToEx(dc, x, y, nullptr);
            LineTo(dc, ex, ey);
        };
        const bool contrast = (theme.flags & MMS_UI_THEME_HIGH_CONTRAST) != 0;
        if (!contrast) {
            SetDCPenColor(dc, edge);
            const int stepX = dx / std::clamp(dx / std::max(px(42), 1), 1, 16);
            const int stepY = dy / std::clamp(dy / std::max(px(36), 1), 1, 16);
            for (int x = cx % stepX; x < width; x += stepX) line(x, top(), x, bottom());
            for (int y = cy % stepY; y < bottom(); y += stepY) line(0, y, width, y);
        }
        SetDCPenColor(dc, contrast ? text : color(palette.textMuted, COLOR_GRAYTEXT));
        line(0, cy, width, cy);
        // Sample values only. Five keys at ten-frame intervals, with horizontal tangents.
        const int values[] = {4, -2, 1, -4, 2};
        const int r = std::max(2, px(5));
        const auto pen = CreatePen(PS_SOLID, std::max(1, px(2)), accent);
        SetDCPenColor(dc, accent);
        SetDCBrushColor(dc, accent);
        if (pen) SelectObject(dc, pen);
        POINT previous{};
        for (int i = 0; i < 5; ++i) {
            const int x = cx + (i - 2) * dx, y = cy + values[i] * dy / 4;
            if (i) {
                const POINT curve[]{previous, {previous.x + dx / 2, previous.y}, {x - dx / 2, y}, {x, y}};
                PolyBezier(dc, curve, 4);
            }
            const POINT key[]{{x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}};
            Polygon(dc, key, 4);
            previous = {x, y};
            if (dx >= px(26) && bottom() - top() >= px(112)) {
                swprintf_s(value, L"%d", i * 10);
                const int offset = values[i] > 0 ? -px(26) : px(6);
                label(value, {x - px(14), y + offset, x + px(14), y + offset + px(20)}, DT_CENTER);
            }
        }
        if (focused) DrawFocusRect(dc, &canvas);
        RestoreDC(dc, saved);
        if (pen) DeleteObject(pen);
    }
};
} // namespace sample
