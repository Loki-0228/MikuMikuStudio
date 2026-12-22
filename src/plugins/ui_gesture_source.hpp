#pragma once
#include <windows.h>
#include <mms/ui_gesture.h>

struct tagPOINTER_TOUCH_INFO;
namespace mms_gesture {
// Complete samples for a single panel. No HWND or native input handle crosses
// the plugin ABI. Tests can replay a frame through the same window subclass.
struct WindowsFrame {
    UINT32 frameId{};
    HANDLE device{};
    uint32_t source{}, count{};
    MmsUiContactV1 contacts[2]{};
    // Cumulative motion in the host's client coordinates, independent of
    // the cursor anchor shared by both contacts.
    MmsUiGeometryPointV1 padTranslationPx{};
    double padScale{1};
};

struct WindowsSource {
    uint32_t (*sources)() noexcept;
    // Null selects native sampling and the Windows interaction context.
    // Replay sources provide a complete frame, including touchpad motion.
    bool (*read)(HWND panel, HWND host, WPARAM wp, WindowsFrame& out) noexcept;
    uint32_t (*classify)(WPARAM wp) noexcept;
    bool (*multitouch)() noexcept;
    // Substitute device samples while keeping Windows recognition and DPI mapping.
    BOOL (WINAPI *readTouchpad)(UINT32, UINT32*, tagPOINTER_TOUCH_INFO*){};
    BOOL (WINAPI *readTouchpadHistory)(UINT32, UINT32*, UINT32*, tagPOINTER_TOUCH_INFO*){};
    BOOL (WINAPI *readCursor)(POINT*){};
};
}
