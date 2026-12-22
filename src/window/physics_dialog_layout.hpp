#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/trackbar_wheel.hpp"

#include <algorithm>
#include <cmath>

namespace mikumikustudio::physics_dialog_layout {

struct GridPlan {
    int columns = 1;
    int rowsPerCol = 0;
    int dialogWidthDlu = 312;
    int colWidthDlu = 288;
    int colGapDlu = 12;
    int groupHeightDlu = 0;
};

struct ScrollState {
    int posPx = 0;
    int maxPosPx = 0;
    int linePx = 24;
    int pagePx = 200;
};

inline RECT MonitorWorkArea(HWND window) {
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoW(monitor, &info)) return info.rcWork;
    RECT fallback{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback, 0)) return fallback;
    return RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

inline void DialogFrameSize(HWND window, int& frameW, int& frameH) {
    RECT client{}, outer{};
    GetClientRect(window, &client);
    GetWindowRect(window, &outer);
    frameW = (outer.right - outer.left) - (client.right - client.left);
    frameH = (outer.bottom - outer.top) - (client.bottom - client.top);
    if (frameW < 0) frameW = 0;
    if (frameH < 0) frameH = 0;
}

inline GridPlan ComputeEngineGrid(HWND window, int baseDialogWidthDlu, int fixedVerticalDlu,
                                  int visibleCount, int colWidthDlu = 288,
                                  int colGapDlu = 12, int rowPitchDlu = 18) {
    GridPlan plan{};
    plan.colWidthDlu = colWidthDlu;
    plan.colGapDlu = colGapDlu;
    plan.dialogWidthDlu = baseDialogWidthDlu;
    if (visibleCount <= 0) return plan;

    RECT unit{0, 0, 100, 100};
    MapDialogRect(window, &unit);
    const double pxPerDluX = std::max(1.0, unit.right / 100.0);
    const double pxPerDluY = std::max(1.0, unit.bottom / 100.0);

    const RECT work = MonitorWorkArea(window);
    int frameW = 0, frameH = 0;
    DialogFrameSize(window, frameW, frameH);
    const int maxClientDluW = std::max(baseDialogWidthDlu,
        static_cast<int>(std::floor(((work.right - work.left) * 0.92 - frameW) / pxPerDluX)));
    const int maxClientDluH = std::max(220,
        static_cast<int>(std::floor(((work.bottom - work.top) * 0.90 - frameH) / pxPerDluY)));

    const auto widthForCols = [&](int cols) {
        return cols <= 1 ? baseDialogWidthDlu : (16 + cols * colWidthDlu + (cols - 1) * colGapDlu);
    };
    const auto totalHeightForCols = [&](int cols) {
        const int rows = (visibleCount + cols - 1) / cols;
        return fixedVerticalDlu + 12 + rows * rowPitchDlu + 5;
    };

    int chosenCols = 1;
    if (visibleCount > 6 || totalHeightForCols(1) > maxClientDluH) {
        if (widthForCols(2) <= maxClientDluW) chosenCols = 2;
        if ((visibleCount > 16 || totalHeightForCols(chosenCols) > maxClientDluH) &&
            widthForCols(3) <= maxClientDluW) {
            chosenCols = 3;
        }
    }

    plan.columns = chosenCols;
    plan.rowsPerCol = (visibleCount + chosenCols - 1) / chosenCols;
    plan.dialogWidthDlu = widthForCols(chosenCols);
    plan.groupHeightDlu = 12 + plan.rowsPerCol * rowPitchDlu + 5;
    return plan;
}

inline void ApplyScrollPos(HWND window, ScrollState& scroll, int newPos) {
    newPos = std::clamp(newPos, 0, scroll.maxPosPx);
    if (newPos == scroll.posPx) return;
    const int delta = scroll.posPx - newPos;
    scroll.posPx = newPos;
    ScrollWindowEx(window, 0, delta, nullptr, nullptr, nullptr, nullptr,
                   SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_POS;
    si.nPos = scroll.posPx;
    SetScrollInfo(window, SB_VERT, &si, TRUE);
    UpdateWindow(window);
}

inline void ResetScroll(HWND window, ScrollState& scroll) {
    if (scroll.posPx != 0) ApplyScrollPos(window, scroll, 0);
}

inline void ResizeAndClampDialog(HWND window, int dialogWidthDlu, int contentHeightDlu,
                                 ScrollState& scroll) {
    if (dialogWidthDlu <= 0 || contentHeightDlu <= 0) return;
    ResetScroll(window, scroll);

    RECT target{0, 0, dialogWidthDlu, contentHeightDlu};
    MapDialogRect(window, &target);
    const int contentW = target.right;
    const int contentH = target.bottom;

    const RECT work = MonitorWorkArea(window);
    int frameW = 0, frameH = 0;
    DialogFrameSize(window, frameW, frameH);
    const int maxClientH = std::max(240,
        static_cast<int>(std::floor((work.bottom - work.top) * 0.90)) - frameH);

    const bool needScroll = contentH > maxClientH;
    const int visibleClientH = needScroll ? maxClientH : contentH;
    const int scrollBarW = needScroll ? GetSystemMetrics(SM_CXVSCROLL) : 0;

    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    const LONG_PTR nextStyle = needScroll ? (style | WS_VSCROLL) : (style & ~LONG_PTR(WS_VSCROLL));
    if (nextStyle != style) {
        SetWindowLongPtrW(window, GWL_STYLE, nextStyle);
    }

    RECT outerRect{0, 0, contentW + scrollBarW, visibleClientH};
    AdjustWindowRectEx(&outerRect, static_cast<DWORD>(nextStyle), FALSE,
                       static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
    const int winW = std::min<int>(outerRect.right - outerRect.left, work.right - work.left);
    const int winH = std::min<int>(outerRect.bottom - outerRect.top, work.bottom - work.top);

    RECT cur{};
    GetWindowRect(window, &cur);
    const int centerX = (cur.left + cur.right) / 2;
    const int centerY = (cur.top + cur.bottom) / 2;
    int left = centerX - winW / 2;
    int top = centerY - winH / 2;
    left = std::clamp<int>(left, work.left, std::max<int>(work.left, work.right - winW));
    top = std::clamp<int>(top, work.top, std::max<int>(work.top, work.bottom - winH));

    SetWindowPos(window, nullptr, left, top, winW, winH,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    RECT rowUnit{0, 0, 0, 18};
    MapDialogRect(window, &rowUnit);
    scroll.linePx = std::max(16, static_cast<int>(rowUnit.bottom));
    scroll.pagePx = std::max(scroll.linePx, visibleClientH);
    scroll.posPx = 0;
    scroll.maxPosPx = needScroll ? std::max(0, contentH - visibleClientH) : 0;

    if (needScroll) {
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = contentH - 1;
        si.nPage = static_cast<UINT>(visibleClientH);
        si.nPos = 0;
        SetScrollInfo(window, SB_VERT, &si, TRUE);
        ShowScrollBar(window, SB_VERT, TRUE);
    } else {
        ShowScrollBar(window, SB_VERT, FALSE);
    }
}

inline bool HandleDialogScroll(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                               ScrollState& scroll) {
    if (scroll.maxPosPx <= 0) return false;
    if (message == WM_VSCROLL && !lParam) {
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(window, SB_VERT, &si);
        int nextPos = scroll.posPx;
        switch (LOWORD(wParam)) {
        case SB_TOP: nextPos = 0; break;
        case SB_BOTTOM: nextPos = scroll.maxPosPx; break;
        case SB_LINEUP: nextPos -= scroll.linePx; break;
        case SB_LINEDOWN: nextPos += scroll.linePx; break;
        case SB_PAGEUP: nextPos -= scroll.pagePx; break;
        case SB_PAGEDOWN: nextPos += scroll.pagePx; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: nextPos = si.nTrackPos; break;
        default: return false;
        }
        ApplyScrollPos(window, scroll, nextPos);
        return true;
    }
    if (message == WM_MOUSEWHEEL) {
#if !MMD_ORIGINAL_PROFILE
        // Both a focused child and the dialog can receive a wheel after the
        // pointer leaves. Keep the native scrollbar inside the scroll target.
        if (GetCapture() == window || ui::HasTrackbarCapture(window) || !ui::WheelTargetsPanel(window, lParam))
            return true;
#endif
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const int step = (delta / WHEEL_DELTA) * scroll.linePx * 2;
        if (step != 0) ApplyScrollPos(window, scroll, scroll.posPx - step);
        return true;
    }
    return false;
}

}  // namespace mikumikustudio::physics_dialog_layout
