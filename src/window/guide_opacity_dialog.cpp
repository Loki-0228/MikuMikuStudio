#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ui_control_readout.hpp"
#include "mikumikustudio/trackbar_wheel.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include <commctrl.h>

namespace mikumikustudio::viewport_corner_settings {
namespace {
struct OpacityDialog {
    MMDApp *app;
    int initial;
    bool syncing = false;
};

const wchar_t *Caption(MMDApp &app, const wchar_t *en, const wchar_t *zh, const wchar_t *ja) {
    return app.EnglishUI() == 2 ? zh : app.EnglishUI() ? en : ja;
}

INT_PTR CALLBACK OpacityProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto *state = reinterpret_cast<OpacityDialog *>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<OpacityDialog *>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(state));
        SetWindowTextW(dialog, Caption(*state->app, L"Axis guide opacity", L"操作轴辅助线不透明度",
                                       L"操作軸ガイドの不透明度"));
        SetDlgItemTextW(dialog, 101, Caption(*state->app, L"Opacity", L"不透明度", L"不透明度"));
        SetDlgItemTextW(dialog, IDOK, Caption(*state->app, L"OK", L"确定", L"決定"));
        SetDlgItemTextW(dialog, IDCANCEL, Caption(*state->app, L"Cancel", L"取消", L"キャンセル"));
        SendDlgItemMessageW(dialog, 102, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
        SendDlgItemMessageW(dialog, 102, TBM_SETPOS, TRUE, state->initial);
#if !MMD_ORIGINAL_PROFILE
        ui::GuardTrackbarWheel(GetDlgItem(dialog, 102));
#endif
        SendDlgItemMessageW(dialog, 103, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemInt(dialog, 103, state->initial, FALSE);
        return TRUE;
    }
    if (!state)
        return FALSE;
    if (message == WM_DRAWITEM && wParam == 104) {
        auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
        const COLORREF background = GetSysColor(COLOR_WINDOW);
        FillRect(item.hDC, &item.rcItem, GetSysColorBrush(COLOR_WINDOW));
        const auto blend = [&](int axis, int component, BYTE base) {
            const int percent = GuideOpacity();
            return ((axis == component ? 255 : 0) * percent + base * (100 - percent)) / 100;
        };
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, GetSysColor(COLOR_WINDOWTEXT));
        const int width = (item.rcItem.right - item.rcItem.left) / 3;
        const int mid = (item.rcItem.top + item.rcItem.bottom) / 2;
        for (int axis = 0; axis < 3; ++axis) {
            const int x = item.rcItem.left + axis * width;
            const COLORREF color =
                RGB(blend(axis, 0, GetRValue(background)), blend(axis, 1, GetGValue(background)),
                    blend(axis, 2, GetBValue(background)));
            RECT label{x + 4, item.rcItem.top, x + width / 4, item.rcItem.bottom};
            const wchar_t letter = L"XYZ"[axis];
            DrawTextW(item.hDC, &letter, 1, &label, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            HPEN pen = CreatePen(PS_SOLID, 3, color);
            auto old = SelectObject(item.hDC, pen);
            MoveToEx(item.hDC, label.right + 3, mid, nullptr);
            LineTo(item.hDC, x + width - 6, mid);
            SelectObject(item.hDC, old);
            DeleteObject(pen);
        }
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL)) {
        PreviewGuideOpacity(state->initial);
        if (HWND window = state->app->MainWindow())
            InvalidateRect(window, nullptr, FALSE);
        if (HWND floating = state->app->FloatingWindow())
            InvalidateRect(floating, nullptr, FALSE);
        PresentViewportPreview(state->app);
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wParam) == IDOK) {
        BOOL valid = FALSE;
        const UINT value = GetDlgItemInt(dialog, 103, &valid, FALSE);
        if (!valid || value > 100) {
            SetFocus(GetDlgItem(dialog, 103));
            SendDlgItemMessageW(dialog, 103, EM_SETSEL, 0, -1);
            return TRUE;
        }
        if (!SaveGuideOpacity()) {
            MessageBoxW(dialog,
                        Caption(*state->app, L"Could not save settings.", L"设置保存失败。",
                                L"設定を保存できませんでした。"),
                        UiText3(state->app, L"エラー", L"Error", L"错误"), MB_OK | MB_ICONERROR);
            return TRUE;
        }
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    if (state->syncing)
        return FALSE;
    int value = 0;
    if (message == WM_HSCROLL && reinterpret_cast<HWND>(lParam) == GetDlgItem(dialog, 102)) {
        value = static_cast<int>(SendDlgItemMessageW(dialog, 102, TBM_GETPOS, 0, 0));
        state->syncing = true;
        SetDlgItemInt(dialog, 103, value, FALSE);
        state->syncing = false;
        ui::PaintPendingReadout(GetDlgItem(dialog, 103));
    } else if (message == WM_COMMAND && LOWORD(wParam) == 103 && HIWORD(wParam) == EN_CHANGE) {
        BOOL valid = FALSE;
        value = static_cast<int>(GetDlgItemInt(dialog, 103, &valid, FALSE));
        if (!valid || value > 100)
            return TRUE;
        SendDlgItemMessageW(dialog, 102, TBM_SETPOS, TRUE, value);
    } else
        return FALSE;
    PreviewGuideOpacity(value);
    InvalidateRect(GetDlgItem(dialog, 104), nullptr, FALSE);
    if (HWND window = state->app->MainWindow())
        InvalidateRect(window, nullptr, FALSE);
    if (HWND floating = state->app->FloatingWindow())
        InvalidateRect(floating, nullptr, FALSE);
    PresentViewportPreview(state->app);
    return TRUE;
}
} // namespace
void ShowGuideOpacityDialog(MMDApp *app, HWND parent) {
    OpacityDialog state{app, GuideOpacity()};
    UiDialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(9198), parent, OpacityProc,
                      reinterpret_cast<LPARAM>(&state));
}
} // namespace mikumikustudio::viewport_corner_settings
