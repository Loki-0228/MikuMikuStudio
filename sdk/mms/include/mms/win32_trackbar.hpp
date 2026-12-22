#pragma once
#include <Windows.h>
#include <commctrl.h>

namespace mms::win32 {
namespace detail {
// GA_ROOTOWNER follows GetParent, which can stop at an owned overlapped
// window. Follow the owner chain explicitly for modeless tool windows.
inline HWND HostWindow(HWND window) noexcept {
    HWND root = GetAncestor(window, GA_ROOT);
    while (root) {
        const HWND owner = GetWindow(root, GW_OWNER);
        if (!owner) break;
        root = owner;
    }
    return root;
}

// A native scrollbar thumb also captures its child HWND. Keep this wheel
// policy separate from trackbar setup, painting and scroll notifications.
inline bool IsWheelSlider(HWND window) noexcept {
    wchar_t type[32]{};
    if (!GetClassNameW(window, type, ARRAYSIZE(type))) return false;
    return _wcsicmp(type, TRACKBAR_CLASSW) == 0 ||
           (_wcsicmp(type, WC_SCROLLBARW) == 0 &&
            !(GetWindowLongPtrW(window, GWL_STYLE) & (SBS_SIZEBOX | SBS_SIZEGRIP)));
}

inline LRESULT ForwardTrackbarWheel(HWND child, UINT message, WPARAM wp, LPARAM lp, DWORD_PTR scrollParent) {
    if (message == WM_MOUSEWHEEL && scrollParent && !GetCapture()) {
        const HWND parent = GetParent(child);
        if (parent && (GetWindowLongPtrW(parent, GWL_STYLE) & WS_VSCROLL))
            return SendMessageW(parent, message, wp, lp);
    }
    return 0;
}

inline LRESULT CALLBACK TrackbarWheelProc(HWND slider, UINT message, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR scrollParent) {
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(slider, TrackbarWheelProc, id);
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
        return ForwardTrackbarWheel(slider, message, wp, lp, scrollParent);
    return DefSubclassProc(slider, message, wp, lp);
}
} // namespace detail

inline bool IsNativeTrackbar(HWND window) noexcept {
    wchar_t type[32]{};
    return GetClassNameW(window, type, ARRAYSIZE(type)) && _wcsicmp(type, TRACKBAR_CLASSW) == 0;
}

// Focus can route a wheel directly to the parent even after the pointer
// leaves the thumb. Other gestures retain their own scrolling policy.
inline bool HasTrackbarCapture(HWND parent) noexcept {
    const auto captured = GetCapture();
    if (!captured || !parent || !detail::IsWheelSlider(captured)) return false;
    if (IsChild(parent, captured)) return true;
    const HWND host = detail::HostWindow(parent);
    return host && host == detail::HostWindow(captured);
}

namespace detail {
// A group box or tab sheet may precede the page controls in the dialog's
// z-order. Only look behind these frames, never behind an ordinary control.
inline bool IsPageFrame(HWND child) noexcept {
    wchar_t type[32]{};
    if (!GetClassNameW(child, type, ARRAYSIZE(type))) return false;
    return _wcsicmp(type, WC_TABCONTROLW) == 0 ||
           (_wcsicmp(type, WC_BUTTONW) == 0 &&
            (GetWindowLongPtrW(child, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX);
}

inline HWND PageControlAtPoint(HWND frame, POINT screen) noexcept {
    for (HWND next = GetWindow(frame, GW_HWNDNEXT); next; next = GetWindow(next, GW_HWNDNEXT)) {
        RECT rect{};
        if ((GetWindowLongPtrW(next, GWL_STYLE) & WS_VISIBLE) && GetWindowRect(next, &rect) &&
            PtInRect(&rect, screen) && !(GetWindowLongPtrW(next, GWL_EXSTYLE) & WS_EX_TRANSPARENT) &&
            !IsPageFrame(next)) return next;
    }
    return frame;
}
} // namespace detail

// A floating tool can draw its own range bar. Treat the whole owned
// top-level window as a separate wheel target, including during capture.
inline bool SeparateTool(HWND owner, HWND window) noexcept {
    const HWND root = GetAncestor(window, GA_ROOT);
    return root && root != GetAncestor(owner, GA_ROOT) && GetWindow(root, GW_OWNER);
}

inline bool OtherWindowOwnsWheel(HWND owner, POINT screen) noexcept {
    const HWND hit = WindowFromPoint(screen);
    return hit && hit != owner && GetWindowThreadProcessId(hit, nullptr) == GetCurrentThreadId() &&
           !IsChild(owner, hit) && (detail::IsWheelSlider(hit) || SeparateTool(owner, hit));
}

namespace detail {
inline bool ChildTrackbarAtPoint(HWND owner, POINT screen, POINT client) noexcept {
    while (HWND child = ChildWindowFromPointEx(owner, client, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT)) {
        if (child == owner) break;
        if (detail::IsPageFrame(child)) child = detail::PageControlAtPoint(child, screen);
        if (IsWheelSlider(child)) return true;
        owner = child;
        client = screen;
        if (!ScreenToClient(owner, &client)) return true;
    }
    return false;
}
} // namespace detail

// Follow the visible hit path, including nested panel containers.
inline bool TrackbarAtPoint(HWND owner, POINT screen, POINT client) noexcept {
    return OtherWindowOwnsWheel(owner, screen) || detail::ChildTrackbarAtPoint(owner, screen, client);
}

// A wheel over an in-page slider may scroll its page. A slider in another
// panel above the page owns that point, even if focus stayed underneath.
inline bool WheelTargetsPanel(HWND panel, LPARAM position) noexcept {
    const POINT screen{static_cast<short>(LOWORD(position)), static_cast<short>(HIWORD(position))};
    RECT bounds{};
    return GetWindowRect(panel, &bounds) && PtInRect(&bounds, screen) &&
           !OtherWindowOwnsWheel(panel, screen);
}

namespace detail {
// A focused combo receives wheel input even when the pointer is on another
// control. Do not let it change the parameter targeted by a slider gesture.
inline LRESULT CALLBACK SelectorWheelProc(HWND selector, UINT message, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR scrollParent) {
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(selector, SelectorWheelProc, id);
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
        const HWND parent = GetParent(selector);
        // A custom surface can ask its host to capture the gesture. A
        // selector can still have focus and send a selection change before
        // the parent has a chance to filter the wheel.
        const HWND capture = GetCapture();
        if (capture && (capture == parent || HasTrackbarCapture(parent))) return 0;
        const POINT screen{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        POINT client = screen;
        // The open combo list is itself a popup and keeps its native routing.
        if (((capture && SeparateTool(parent, capture)) || OtherWindowOwnsWheel(parent, screen)) &&
            !SendMessageW(selector, CB_GETDROPPEDSTATE, 0, 0)) return 0;
        // Scrolling can move the last slider out from under a stationary
        // pointer. Keep subsequent steps on the page, even over empty space.
        if (scrollParent && parent && (GetWindowLongPtrW(parent, GWL_STYLE) & WS_VSCROLL)) {
            RECT bounds{};
            if (!GetWindowRect(selector, &bounds)) return 0;
            if (!PtInRect(&bounds, screen) && !SendMessageW(selector, CB_GETDROPPEDSTATE, 0, 0)) {
                if (!GetWindowRect(parent, &bounds) || !PtInRect(&bounds, screen)) return 0;
                return ForwardTrackbarWheel(selector, message, wp, lp, scrollParent);
            }
        }
        if (parent && ScreenToClient(parent, &client) && ChildTrackbarAtPoint(parent, screen, client))
            return ForwardTrackbarWheel(selector, message, wp, lp, scrollParent);
    }
    return DefSubclassProc(selector, message, wp, lp);
}
} // namespace detail

// Attach to selectors sharing a parent with parameter sliders. Set scrollParent
// only when the parent handles vertical wheel messages for its scrollable page.
// While the page can scroll, a closed selector needs a direct pointer hit.
inline bool GuardTrackbarSelector(HWND selector, bool scrollParent = false) noexcept {
    return selector && SetWindowSubclass(selector, detail::SelectorWheelProc, 1, scrollParent);
}

// Limit the policy to parameter controls created by the caller. Scrollbars,
// keyboard navigation and native pointer capture keep their own handlers.
inline bool GuardTrackbarWheel(HWND slider, bool scrollParent = false) noexcept {
    return slider && SetWindowSubclass(slider, detail::TrackbarWheelProc, 1, scrollParent);
}
} // namespace mms::win32
