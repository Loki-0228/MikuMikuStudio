#pragma once
#include "ui_gesture_source.hpp"
#include "ui_touchpad_context.hpp"

namespace mms_gesture {

inline uint32_t windowsPointerSource(WPARAM wp) noexcept {
    POINTER_INPUT_TYPE type{};
    if (!GetPointerType(GET_POINTERID_WPARAM(wp), &type)) return 0;
    return type == PT_TOUCH ? MMS_UI_GESTURE_SOURCE_TOUCH : type == PT_PEN ? MMS_UI_GESTURE_SOURCE_PEN :
           type == PT_TOUCHPAD ? MMS_UI_GESTURE_SOURCE_TOUCHPAD : 0u;
}

// Resolve both APIs together. Older systems must keep the system's wheel
// promotion, including high-resolution wheels and Ctrl+wheel.
struct WindowsTouchpad {
    using Register = BOOL (WINAPI *)(HWND, BOOL);
    using Read = BOOL (WINAPI *)(UINT32, UINT32*, POINTER_TOUCH_INFO*);
    Register enable{};
    Read read{};
    TouchpadContext::ReadHistory history{};

    static const WindowsTouchpad& api() noexcept {
        static const auto pad = [] {
            const auto user = GetModuleHandleW(L"user32.dll");
            return WindowsTouchpad{
                reinterpret_cast<Register>(GetProcAddress(user, "RegisterTouchpadCapableWindow")),
                reinterpret_cast<Read>(GetProcAddress(user, "GetPointerFrameTouchpadInfo")),
                reinterpret_cast<TouchpadContext::ReadHistory>(GetProcAddress(user, "GetPointerFrameTouchpadInfoHistory"))};
        }();
        return pad;
    }
    static bool attach(HWND window) noexcept {
        const auto& pad = api();
        // Register independently of device presence. A pad can be enabled or
        // attached after the main window has been created.
        return window && pad.enable && pad.read && TouchpadContext::supported() && pad.enable(window, TRUE);
    }
    static uint32_t actions() noexcept {
#ifdef TOUCHPAD_PARAMETERS_VERSION_1
        const auto& pad = api();
        TOUCHPAD_PARAMETERS_V1 prefs{};
        prefs.versionNumber = TOUCHPAD_PARAMETERS_VERSION_1;
        if (pad.enable && pad.read && SystemParametersInfoW(0x00AE /* SPI_GETTOUCHPADPARAMETERS */,
            sizeof(prefs), &prefs, 0) && prefs.touchpadActive && prefs.maxSupportedContacts >= 2 &&
            TouchpadContext::supported())
            return (prefs.panEnabled ? MMS_UI_GESTURE_PAN : 0u) | (prefs.zoomEnabled ? MMS_UI_GESTURE_PINCH : 0u);
#endif
        return 0;
    }
};

inline bool windowsMultitouch() noexcept {
    return GetSystemMetrics(SM_MAXIMUMTOUCHES) >= 2;
}

inline uint32_t windowsGestureSources() noexcept {
    const int devices = GetSystemMetrics(SM_DIGITIZER);
    if (!(devices & NID_READY)) return 0;
    uint32_t sources = 0;
    if (devices & (NID_INTEGRATED_TOUCH | NID_EXTERNAL_TOUCH)) sources |= MMS_UI_GESTURE_SOURCE_TOUCH;
    if (devices & (NID_INTEGRATED_PEN | NID_EXTERNAL_PEN)) sources |= MMS_UI_GESTURE_SOURCE_PEN;
    return sources;
}

inline uint32_t windowsInputSources() noexcept {
    return windowsGestureSources() | (WindowsTouchpad::actions() ? MMS_UI_GESTURE_SOURCE_TOUCHPAD : 0u);
}

namespace windows_detail {

inline void pressure(MmsUiContactV1& contact, UINT32 value) noexcept {
    if (value > 1024) return;
    contact.fields |= MMS_UI_CONTACT_FIELD_PRESSURE;
    contact.pressure = value / 1024.0f;
}

inline void attributes(MmsUiContactV1& contact, const POINTER_TOUCH_INFO& touch) noexcept {
    // The Windows default of 512 without TOUCH_MASK_PRESSURE is not a sample.
    if (touch.touchMask & TOUCH_MASK_PRESSURE) pressure(contact, touch.pressure);
}

inline void attributes(MmsUiContactV1& contact, const POINTER_PEN_INFO& pen) noexcept {
    if (pen.penFlags & PEN_FLAG_BARREL) contact.flags |= MMS_UI_CONTACT_BARREL;
    if (pen.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) contact.flags |= MMS_UI_CONTACT_ERASER;
    if (pen.penMask & PEN_MASK_PRESSURE) pressure(contact, pen.pressure);
    constexpr auto both = PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
    if ((pen.penMask & both) == both && pen.tiltX >= -90 && pen.tiltX <= 90 && pen.tiltY >= -90 && pen.tiltY <= 90) {
        contact.fields |= MMS_UI_CONTACT_FIELD_TILT;
        contact.tiltXDeg = static_cast<float>(pen.tiltX);
        contact.tiltYDeg = static_cast<float>(pen.tiltY);
    }
}

// Measure the window's client units per physical pixel once at gesture start.
// NInput screen units include display scaling even for DPI-virtualized HWNDs.
inline bool clientMapping(HWND host, POINT& origin, MmsUiGeometryPointV1& units) noexcept {
    RECT r{};
    if (!GetClientRect(host, &r) || r.right <= 1 || r.bottom <= 1) return false;
    origin = {};
    POINT last{r.right - 1, r.bottom - 1};
    if (!ClientToScreen(host, &origin) || !ClientToScreen(host, &last) ||
        !LogicalToPhysicalPointForPerMonitorDPI(host, &origin) ||
        !LogicalToPhysicalPointForPerMonitorDPI(host, &last) ||
        last.x <= origin.x || last.y <= origin.y) return false;
    units = {(r.right - 1) / (double(last.x) - origin.x), (r.bottom - 1) / (double(last.y) - origin.y)};
    return true;
}

inline bool clientPoint(HWND host, POINT screen, MmsUiGeometryPointV1& client) noexcept {
    POINT p = screen;
    if (PhysicalToLogicalPointForPerMonitorDPI(host, &p)) {
        if (!ScreenToClient(host, &p)) return false;
        client = {double(p.x), double(p.y)};
        return true;
    }
    // Extend the mapping for captured contacts outside the window.
    POINT origin{};
    MmsUiGeometryPointV1 units{};
    if (!clientMapping(host, origin, units)) return false;
    client = {(double(screen.x) - origin.x) * units.x, (double(screen.y) - origin.y) * units.y};
    return true;
}

template<class Sample, size_t Capacity>
inline bool decode(HWND panel, HWND host, UINT32 id, POINTER_INPUT_TYPE type,
                   const Sample (&samples)[Capacity], UINT32 count, WindowsFrame& out,
                   const MmsUiGeometryPointV1* padAnchor = nullptr) noexcept {
    // The returned count is the full size, even if the buffer was smaller.
    if (!count || count > Capacity) return false;
    WindowsFrame frame{};
    frame.frameId = samples[0].pointerInfo.frameId;
    frame.device = samples[0].pointerInfo.sourceDevice;
    frame.source = type == PT_TOUCHPAD ? MMS_UI_GESTURE_SOURCE_TOUCHPAD :
                   type == PT_TOUCH ? MMS_UI_GESTURE_SOURCE_TOUCH : MMS_UI_GESTURE_SOURCE_PEN;
    frame.count = count;
    bool found = false;
    for (UINT32 i = 0; i < count; ++i) {
        const auto& p = samples[i].pointerInfo;
        const auto flags = p.pointerFlags;
        if (p.hwndTarget != panel || p.pointerType != type || p.frameId != frame.frameId ||
            p.sourceDevice != frame.device || !p.pointerId || (i && p.pointerId == frame.contacts[0].contactId) ||
            (flags & (POINTER_FLAG_CANCELED | POINTER_FLAG_CAPTURECHANGED | POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL)) ||
            (type == PT_TOUCH && !(flags & POINTER_FLAG_CONFIDENCE))) return false;

        const auto transition = flags & (POINTER_FLAG_DOWN | POINTER_FLAG_UPDATE | POINTER_FLAG_UP);
        const bool touching = (flags & POINTER_FLAG_INCONTACT) != 0;
        auto& c = frame.contacts[i];
        if (transition == POINTER_FLAG_DOWN && touching) c.phase = MMS_UI_CONTACT_DOWN;
        else if (transition == POINTER_FLAG_UPDATE && touching) c.phase = MMS_UI_CONTACT_MOVE;
        else if (transition == POINTER_FLAG_UP && !touching) c.phase = MMS_UI_CONTACT_UP;
        else if (!transition && touching && p.pointerId != id) c.phase = MMS_UI_CONTACT_STATIONARY;
        else return false;

        if (type == PT_TOUCHPAD && padAnchor) c.clientPx = *padAnchor;
        else if (!clientPoint(host, p.ptPixelLocation, c.clientPx)) return false;
        c.h = {sizeof(c), 1, 0};
        c.contactId = p.pointerId;
        if (flags & POINTER_FLAG_PRIMARY) c.flags |= MMS_UI_CONTACT_PRIMARY;
        if (type != PT_TOUCHPAD) attributes(c, samples[i]);
        found |= p.pointerId == id;
    }
    if (!found) return false;
    out = frame;
    return true;
}

} // namespace windows_detail

// Call on the window thread before retrieving another message or calling a
// plugin. Leave sibling messages in the queue for other thread observers.
inline bool readWindowsFrame(HWND panel, HWND host, WPARAM wp, WindowsFrame& out,
                             POINTER_TOUCH_INFO (&samples)[2], WindowsTouchpad::Read replay = nullptr,
                             const MmsUiGeometryPointV1* padAnchor = nullptr,
                             BOOL (WINAPI *replayCursor)(POINT*) = nullptr) noexcept {
    const UINT32 id = GET_POINTERID_WPARAM(wp);
    POINTER_INPUT_TYPE type = PT_TOUCHPAD;
    if (!panel || !host || !id || IS_POINTER_CANCELED_WPARAM(wp) || (!replay && !GetPointerType(id, &type))) return false;
    if (type == PT_TOUCH || type == PT_TOUCHPAD) {
        const auto read = replay ? replay : type == PT_TOUCH ? GetPointerFrameTouchInfo : WindowsTouchpad::api().read;
        UINT32 count = _countof(samples);
        if (!read || !read(id, &count, samples) || !count || count > _countof(samples)) return false;
        // A precision pad targets the mouse cursor. GetCursorPos and
        // ScreenToClient share this window's DPI context. Treating an
        // already virtualized pad position as a physical touch moves the
        // anchor outside the viewport on scaled displays.
        MmsUiGeometryPointV1 start{};
        if (type == PT_TOUCHPAD && !padAnchor &&
            ((samples[0].pointerInfo.pointerFlags & POINTER_FLAG_DOWN) ||
             (count == 2 && (samples[1].pointerInfo.pointerFlags & POINTER_FLAG_DOWN)))) {
            POINT cursor{};
            const auto query = replay ? replayCursor : GetCursorPos;
            if (query && query(&cursor) && ScreenToClient(host, &cursor)) {
                start = {double(cursor.x), double(cursor.y)};
                padAnchor = &start;
            }
        }
        return windows_detail::decode(panel, host, id, type, samples, count, out, padAnchor);
    }
    if (type == PT_PEN) {
        POINTER_PEN_INFO pen[1]{};
        UINT32 count = _countof(pen);
        return GetPointerFramePenInfo(id, &count, pen) &&
               windows_detail::decode(panel, host, id, type, pen, count, out);
    }
    return false;
}

} // namespace mms_gesture
