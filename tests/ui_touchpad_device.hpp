#pragma once
#include <windows.h>
#include <vector>

namespace gesture_fixture {
inline HANDLE FindTouchpad() {
    // Device enumeration includes touchpads only when the calling thread
    // opts in, even if an individual window has already registered.
    using Register = BOOL (WINAPI *)(BOOL);
    const auto user = GetModuleHandleW(L"user32.dll");
    auto reg = reinterpret_cast<Register>(GetProcAddress(user, "RegisterTouchpadCapableThread"));
    if (!reg) reg = reinterpret_cast<Register>(GetProcAddress(user, MAKEINTRESOURCEA(2688)));
    if (!reg || !reg(TRUE)) return nullptr;
    struct Guard {
        Register undo;
        ~Guard() { undo(FALSE); }
    } guard{reg};
    UINT32 count{};
    if (!GetPointerDevices(&count, nullptr) || !count) return nullptr;
    std::vector<POINTER_DEVICE_INFO> devices(count);
    if (!GetPointerDevices(&count, devices.data())) return nullptr;
    for (UINT32 i = 0; i < count; ++i) {
        if (devices[i].pointerDeviceType == POINTER_DEVICE_TYPE_TOUCH_PAD && devices[i].maxActiveContacts >= 2)
            return devices[i].device;
    }
    return nullptr;
}
} // namespace gesture_fixture
