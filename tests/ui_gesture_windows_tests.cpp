#include "ui_gesture_source.hpp"
#include <cstdio>

// Replay the Win32 responses in this translation unit only. No hardware,
// synthetic OS input or foreground window is required.
namespace replay {
const HWND panel = reinterpret_cast<HWND>(1);
const HWND host = reinterpret_cast<HWND>(2);
const HANDLE device = reinterpret_cast<HANDLE>(3);
int digitizers = 0, touches = 1;
UINT32 count = 2;
POINTER_INPUT_TYPE type = PT_TOUCH;
POINTER_TOUCH_INFO touch[2]{};
POINTER_PEN_INFO pen{};
bool available = true;
bool mapped = true;
bool outside = false;
POINT cursorPoint{};
bool cursorAvailable = true;
int cursorReads{};
BOOL WINAPI cursor(POINT* point) {
    ++cursorReads;
    *point = cursorPoint;
    return cursorAvailable;
}

int metrics(int key) { return key == SM_DIGITIZER ? digitizers : key == SM_MAXIMUMTOUCHES ? touches : 0; }
BOOL pointerType(UINT32 id, POINTER_INPUT_TYPE* value) {
    *value = type;
    return id != 0;
}
BOOL WINAPI touchFrame(UINT32, UINT32* size, POINTER_TOUCH_INFO* out) {
    if (!available || *size != 2) return FALSE;
    out[0] = touch[0];
    out[1] = touch[1];
    *size = count;
    return TRUE;
}
BOOL penFrame(UINT32, UINT32* size, POINTER_PEN_INFO* out) {
    if (!available || *size != 1) return FALSE;
    *out = pen;
    *size = count;
    return TRUE;
}
BOOL logical(HWND window, POINT* p) {
    p->x /= 2;
    p->y /= 2;
    return !outside && window == host;
}
BOOL client(HWND window, POINT* p) {
    p->x -= 50;
    p->y -= 20;
    return mapped && window == host;
}
BOOL bounds(HWND window, RECT* r) {
    *r = {0, 0, 500, 300};
    return mapped && window == host;
}
BOOL screen(HWND window, POINT* p) {
    p->x += 50;
    p->y += 20;
    return window == host;
}
BOOL physical(HWND window, POINT* p) {
    p->x *= 2;
    p->y *= 2;
    return window == host;
}
POINTER_INFO sample(UINT32 id, POINTER_FLAGS flags) {
    POINTER_INFO value{};
    value.pointerId = id;
    value.pointerType = type;
    value.frameId = 77;
    value.sourceDevice = device;
    value.hwndTarget = panel;
    value.pointerFlags = flags;
    value.ptPixelLocation = {-20, 120};
    return value;
}
}

#define GetSystemMetrics replay::metrics
#define GetPointerType replay::pointerType
#define GetPointerFrameTouchInfo replay::touchFrame
#define GetPointerFramePenInfo replay::penFrame
#define PhysicalToLogicalPointForPerMonitorDPI replay::logical
#define ScreenToClient replay::client
#define GetClientRect replay::bounds
#define ClientToScreen replay::screen
#define LogicalToPhysicalPointForPerMonitorDPI replay::physical
#include "ui_gesture_windows.hpp"
#undef LogicalToPhysicalPointForPerMonitorDPI
#undef ClientToScreen
#undef GetClientRect
#undef ScreenToClient
#undef PhysicalToLogicalPointForPerMonitorDPI
#undef GetPointerFramePenInfo
#undef GetPointerFrameTouchInfo
#undef GetPointerType
#undef GetSystemMetrics

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); return 1; \
} } while (false)

int main() {
    using namespace replay;
    using namespace mms_gesture;
    CHECK(!windowsMultitouch());
    touches = 2;
    CHECK(windowsMultitouch());
    type = PT_MOUSE;
    CHECK(!windowsPointerSource(1));
    type = PT_TOUCHPAD;
    CHECK(windowsPointerSource(1) == MMS_UI_GESTURE_SOURCE_TOUCHPAD);
    type = PT_PEN;
    CHECK(windowsPointerSource(1) == MMS_UI_GESTURE_SOURCE_PEN);
    type = PT_TOUCH;
    CHECK(windowsPointerSource(1) == MMS_UI_GESTURE_SOURCE_TOUCH);
    digitizers = NID_INTEGRATED_TOUCH;
    CHECK(!windowsGestureSources());
    digitizers |= NID_READY;
    CHECK(windowsGestureSources() == MMS_UI_GESTURE_SOURCE_TOUCH);
    digitizers |= NID_EXTERNAL_PEN;
    CHECK(windowsGestureSources() == (MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_PEN));
    digitizers = NID_READY | NID_INTEGRATED_PEN;
    CHECK(windowsGestureSources() == MMS_UI_GESTURE_SOURCE_PEN);

    WindowsFrame result{};
    POINTER_TOUCH_INFO samples[2]{};
    const auto read = [&](WPARAM wp) { return readWindowsFrame(panel, host, wp, result, samples); };
    constexpr auto contact = POINTER_FLAG_INCONTACT | POINTER_FLAG_CONFIDENCE;
    touch[0].pointerInfo = sample(9, contact | POINTER_FLAG_PRIMARY);
    touch[0].pressure = 512;
    touch[1].pointerInfo = sample(4, contact | POINTER_FLAG_DOWN);
    touch[1].touchMask = TOUCH_MASK_PRESSURE;
    touch[1].pressure = 0;
    CHECK(read(MAKEWPARAM(4, POINTER_MESSAGE_FLAG_INCONTACT)));
    CHECK(result.source == MMS_UI_GESTURE_SOURCE_TOUCH && result.frameId == 77 && result.device == device && result.count == 2);
    const auto& first = result.contacts[0];
    const auto& second = result.contacts[1];
    CHECK(first.h.size == sizeof(first) && first.h.major == 1 && first.h.minor == 0);
    CHECK(first.contactId == 9 && first.phase == MMS_UI_CONTACT_STATIONARY && first.flags == MMS_UI_CONTACT_PRIMARY);
    CHECK(first.clientPx.x == -60 && first.clientPx.y == 40 && first.localDip.x == 0 && first.localDip.y == 0);
    CHECK(!first.fields && !first.pressure && second.fields == MMS_UI_CONTACT_FIELD_PRESSURE && !second.pressure);
    CHECK(second.phase == MMS_UI_CONTACT_DOWN && second.contactId == 4);
    touch[0].pointerInfo.pointerFlags |= POINTER_FLAG_UPDATE;
    touch[1].pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CONFIDENCE;
    CHECK(read(9) && first.phase == MMS_UI_CONTACT_MOVE && second.phase == MMS_UI_CONTACT_UP);

    CHECK(!read(0) && !read(7) && !read(MAKEWPARAM(4, POINTER_MESSAGE_FLAG_CANCELED)));
    auto& p = touch[1].pointerInfo;
    const auto saved = p;
    p.hwndTarget = host; CHECK(!read(4)); p = saved;
    p.pointerId = 9; CHECK(!read(9)); p = saved;
    p.sourceDevice = nullptr; CHECK(!read(4)); p = saved;
    p.frameId++; CHECK(!read(4)); p = saved;
    p.pointerType = PT_PEN; CHECK(!read(4)); p = saved;
    p.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT; CHECK(!read(4)); p = saved;
    p.pointerFlags |= POINTER_FLAG_CANCELED; CHECK(!read(4)); p = saved;
    p.pointerFlags |= POINTER_FLAG_CAPTURECHANGED; CHECK(!read(4)); p = saved;
    p.pointerFlags |= POINTER_FLAG_INCONTACT; CHECK(!read(4)); p = saved;
    count = 3; CHECK(!read(4));
    count = 0; CHECK(!read(4));
    count = 1;
    available = false; CHECK(!read(9)); available = true;
    mapped = false; CHECK(!read(9)); mapped = true;
    CHECK(result.count == 2 && second.phase == MMS_UI_CONTACT_UP);
    CHECK(read(9) && result.count == 1 && !second.contactId);
    outside = true;
    touch[0].pointerInfo.ptPixelLocation = {-512, 800};
    CHECK(read(9) && first.clientPx.x == -306 && first.clientPx.y == 380);
    mapped = false; CHECK(!read(9)); mapped = true;
    outside = false;

    type = PT_MOUSE; CHECK(!read(9));
    type = PT_PEN;
    pen.pointerInfo = sample(5, POINTER_FLAG_UPDATE);
    CHECK(!read(5));
    pen.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT;
    pen.penFlags = PEN_FLAG_BARREL | PEN_FLAG_ERASER;
    pen.penMask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
    pen.pressure = 768;
    pen.tiltX = -90;
    pen.tiltY = 90;
    CHECK(read(5) && result.source == MMS_UI_GESTURE_SOURCE_PEN && first.flags == (MMS_UI_CONTACT_BARREL | MMS_UI_CONTACT_ERASER));
    CHECK(first.fields == (MMS_UI_CONTACT_FIELD_TILT | MMS_UI_CONTACT_FIELD_PRESSURE));
    CHECK(first.pressure == 0.75f && first.tiltXDeg == -90 && first.tiltYDeg == 90);
    pen.pressure = 1025;
    pen.tiltY = 91;
    CHECK(read(5) && !first.fields && !first.pressure && !first.tiltXDeg && !first.tiltYDeg);
    pen.tiltY = 0;
    pen.penMask = PEN_MASK_TILT_X;
    CHECK(read(5) && !first.fields);
    count = 2; CHECK(!read(5));

    // Both fingers target the cursor. Only the interaction context should
    // interpret changes in the device's HIMETRIC positions.
    type = PT_TOUCHPAD;
    touches = 1;
    CHECK(!windowsMultitouch() && windowsGestureSources() == MMS_UI_GESTURE_SOURCE_PEN);
    POINT origin{};
    MmsUiGeometryPointV1 units{};
    CHECK(windows_detail::clientMapping(host, origin, units));
    CHECK(origin.x == 100 && origin.y == 40 && units.x == .5 && units.y == .5);
    POINTER_TOUCH_INFO pad[2]{};
    pad[0].pointerInfo = sample(6, POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN);
    pad[1].pointerInfo = sample(7, POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN);
    pad[0].pointerInfo.ptHimetricLocation = {1000, 2000};
    pad[1].pointerInfo.ptHimetricLocation = {5000, 2100};
    pad[0].touchMask = TOUCH_MASK_PRESSURE;
    pad[0].pressure = 512;
    const auto decodePad = [&](UINT32 size) {
        return windows_detail::decode(panel, host, 7, PT_TOUCHPAD, pad, size, result);
    };
    CHECK(decodePad(2) && result.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD && result.count == 2);
    CHECK(first.contactId == 6 && second.contactId == 7 && !first.fields && !second.fields && !first.pressure);
    CHECK(first.clientPx.x == -60 && first.clientPx.y == 40);
    // The cursor is already in the window's screen units. The simulated
    // 200% conversion for physical touch coordinates must not run again.
    count = 2;
    touch[0] = pad[0];
    touch[1] = pad[1];
    cursorPoint = {250, 120};
    CHECK(readWindowsFrame(panel, host, 7, result, samples, touchFrame, nullptr, cursor));
    CHECK(first.clientPx.x == 200 && first.clientPx.y == 100 && cursorReads == 1);
    CHECK(second.clientPx.x == 200 && second.clientPx.y == 100);
    const auto fixed = first.clientPx;
    cursorPoint = {-600, -400};
    CHECK(readWindowsFrame(panel, host, 6, result, samples, touchFrame, &fixed, cursor));
    CHECK(first.clientPx.x == 200 && second.clientPx.y == 100 && cursorReads == 1);
    cursorAvailable = false;
    CHECK(readWindowsFrame(panel, host, 7, result, samples, touchFrame, nullptr, cursor));
    CHECK(first.clientPx.x == -60 && first.clientPx.y == 40 && cursorReads == 2);
    touch[1].pointerInfo.hwndTarget = host;
    CHECK(!readWindowsFrame(panel, host, 7, result, samples, touchFrame, &fixed, cursor));
    std::puts("PASS touchpad cursor anchor, fixed target, unavailable cursor and mismatched window");
    for (auto& finger : pad) {
        ++finger.pointerInfo.frameId;
        finger.pointerInfo.pointerFlags = POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
        finger.pointerInfo.ptHimetricLocation.x += 300;
    }
    CHECK(decodePad(2) && result.frameId == 78);
    CHECK(first.phase == MMS_UI_CONTACT_MOVE && second.phase == MMS_UI_CONTACT_MOVE);
    CHECK(first.clientPx.x == -60 && first.clientPx.y == 40 &&
          second.clientPx.x == first.clientPx.x && second.clientPx.y == first.clientPx.y);
    CHECK(!decodePad(3));
    pad[1].pointerInfo.pointerType = PT_TOUCH;
    CHECK(!decodePad(2));
    std::puts("PASS Windows gesture frame sampling");
}
