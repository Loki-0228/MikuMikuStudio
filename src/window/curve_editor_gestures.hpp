#pragma once

#include <windows.h>
#include <mms/ui_gesture.h>

namespace mikumikustudio::curve_editor {
// The editor is also linked by standalone tools. Only the MMS host supplies
// a router, and only on the UI thread owning its modeless window.
struct GestureHost {
    HWND owner{};
    bool (*attach)(HWND) noexcept{};
    bool (*dispatch)(HWND, UINT, WPARAM, LPARAM) noexcept{};
};
void SetGestureHost(GestureHost host) noexcept;
bool GestureBounds(HWND canvas, uint32_t source, RECT& paper, uint32_t& dpi) noexcept;
bool Navigate(HWND canvas, const MmsUiGestureEventV1& event, uint32_t dpi) noexcept;
}
