// Real layered windows owned by the test's UI thread, off the visible desktop.
// Replay only the hardware sample source. Window messages still enter the
// actual overlay WndProc and use the negotiated DLL tables.
#include <mms/ui_overlay.h>
#include <cmath>

namespace overlay_test {
constexpr uint32_t touch = MMS_UI_GESTURE_SOURCE_TOUCH;
constexpr uint32_t pen = MMS_UI_GESTURE_SOURCE_PEN;
constexpr uint32_t pad = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
constexpr uint32_t width = 160, height = 48, stride = 4 * width + 12;
constexpr int x = -19756, y = -19321;

struct Device {
    static inline mms_gesture::WindowsFrame frame{};
    static uint32_t Sources() noexcept { return touch | pen | pad; }
    static bool Read(HWND window, HWND host, WPARAM, mms_gesture::WindowsFrame& out) noexcept {
        if (window != host) return false;
        out = frame;
        return true;
    }
    static uint32_t Classify(WPARAM) noexcept { return frame.source; }
    static bool Multi() noexcept { return true; }
    struct Sample { uint32_t phase, x; };
    static void Send(HWND w, uint32_t source, Sample a, Sample b = {}, double dx = 0) {
        frame.device = &frame;
        frame.padTranslationPx = {dx, 0};
        frame.source = source;
        ++frame.frameId;
        frame.count = b.phase ? 2 : 1;
        for (uint32_t k = 0; k < frame.count; ++k) {
            const auto& s = k ? b : a;
            auto& c = frame.contacts[k];
            c = {Header<MmsUiContactV1>(), k + 21u, s.phase};
            c.clientPx = {double(s.x), 10.0};
            if (!k) c.flags = MMS_UI_CONTACT_PRIMARY;
        }
        for (uint32_t k = 0; k < frame.count; ++k) {
            const auto& c = frame.contacts[k];
            if (c.phase == MMS_UI_CONTACT_STATIONARY) continue;
            const auto msg = c.phase == MMS_UI_CONTACT_DOWN ? WM_POINTERDOWN :
                             c.phase == MMS_UI_CONTACT_UP ? WM_POINTERUP : WM_POINTERUPDATE;
            SendMessageW(w, msg, WPARAM(c.contactId), 0);
        }
    }
};

struct Probe {
    MmsUiOverlayApiV1 api{};
    MmsHandle id{}, binding{};
    uint32_t restored{}, calls{}, contactPhase{}, gesture{}, source{};
    double scale{}, shift{};
    MmsUiHudEventV1 event{};
    bool valid = true;
    ~Probe() { if (id) api.destroyOverlay(api.context, id); }
    static MmsResult MMS_CALL OnInput(void* ctx, const MmsUiHudEventV1* event, uint32_t* disposition) {
        auto& p = *static_cast<Probe*>(ctx);
        if (!event || !disposition) { p.valid = false; return MMS_E_ARGUMENT; }
        p.valid &= event->overlay == p.id && event->binding == p.binding && event->revision && event->sequenceId;
        p.valid &= p.api.destroyOverlay(p.api.context, p.id) == MMS_E_BUSY;
        ++p.calls;
        p.event = *event;
        p.event.gesture = nullptr;
        if (const auto* g = event->gesture) {
            p.valid &= !event->kind && !event->button && g->sequenceId == event->sequenceId;
            p.contactPhase = g->phase;
            p.gesture = g->gesture;
            p.source = g->source;
            p.scale = g->scale;
            p.shift = g->translationDip.x;
        }
        *disposition = MMS_UI_INPUT_HANDLED;
        return MMS_OK;
    }
    static void MMS_CALL Restore(void* ctx, uint32_t reason) { static_cast<Probe*>(ctx)->restored = reason; }
    static HWND Window() {
        HWND result{};
        EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM lp) -> BOOL {
            wchar_t name[64]{};
            if (!GetClassNameW(w, name, 64) || lstrcmpW(name, L"MMS.PluginAbi.Overlay.V1")) return TRUE;
            *reinterpret_cast<HWND*>(lp) = w;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&result));
        return result;
    }
};
} // namespace overlay_test

static void RunOverlayHud(Manager& manager, Query query, Query other) {
    using namespace overlay_test;
    auto& input = manager.Ui().Input();
    input.SetEditorGestures({});
    input.SetGestureSource({Device::Sources, Device::Read, Device::Classify, Device::Multi});
    Probe p;
    MmsUiHudApiV1 hud{}, stranger{};
    CHECK(query(MMS_UI_OVERLAY_SERVICE, 1, 0, sizeof p.api, &p.api) == MMS_OK);
    CHECK(query(MMS_UI_HUD_SERVICE, 1, 0, sizeof hud, &hud) == MMS_OK);
    CHECK(other(MMS_UI_HUD_SERVICE, 1, 0, sizeof stranger, &stranger) == MMS_OK);
    const auto visible = MMS_UI_OVERLAY_FLAG_PREMULTIPLIED_ARGB | MMS_UI_OVERLAY_FLAG_VISIBLE;
    MmsUiOverlayDescV1 desc{Header<MmsUiOverlayDescV1>(), MMS_UI_OVERLAY_DESKTOP_PET, visible,
                            x, y, width, height, 0, 0, &p, Probe::Restore};
    auto& api = p.api;
    CHECK(api.createOverlay(api.context, &desc, &p.id) == MMS_OK && p.id);
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(hud.queryCaps(hud.context, p.id, &caps) == MMS_OK && caps.sources == (touch | pen | pad));
    CHECK(stranger.queryCaps(stranger.context, p.id, &caps) == MMS_E_NOT_FOUND);
    MmsUiHudBindingV1 bind{Header<MmsUiHudBindingV1>(), p.id, MMS_UI_HUD_LEFT | MMS_UI_HUD_WHEEL,
        touch | pen | pad, MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_DRAG | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_PAN,
        0, 0, 0, &p, Probe::OnInput};
    CHECK(stranger.bind(stranger.context, &bind, &p.binding) == MMS_E_NOT_FOUND && !p.binding);
    CHECK(hud.bind(hud.context, &bind, &p.binding) == MMS_OK && p.binding);
    std::array<uint8_t, stride * height> pixels{};
    for (unsigned col = 10; col < width; ++col) pixels[stride * 10 + col * 4 + 3] = 200;
    MmsUiOverlayFrameV1 frame{Header<MmsUiOverlayFrameV1>(), width, height, stride, 0,
                              pixels.data(), uint32_t(pixels.size())};
    CHECK(api.submitPremultipliedFrame(api.context, p.id, &frame) == MMS_OK);
    MmsUiOverlayStateV1 state{Header<MmsUiOverlayStateV1>()};
    CHECK(api.queryOverlayState(api.context, p.id, &state) == MMS_OK && state.dpi && state.frameRevision == 2);
    auto w = Probe::Window();
    CHECK(w && IsWindowVisible(w));
    const auto style = GetWindowLongPtrW(w, GWL_EXSTYLE);
    CHECK((style & WS_EX_LAYERED) && (style & WS_EX_NOACTIVATE) && !(style & WS_EX_TRANSPARENT));
    auto hit = [&](int col, int row) {
        POINT point{col, row};
        CHECK(ClientToScreen(w, &point));
        return SendMessageW(w, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
    };
    const auto press = [&] { SendMessageW(w, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10)); };
    const auto release = [&] { SendMessageW(w, WM_LBUTTONUP, 0, MAKELPARAM(10, 10)); };
    constexpr auto down = MMS_UI_CONTACT_DOWN, move = MMS_UI_CONTACT_MOVE;
    constexpr auto up = MMS_UI_CONTACT_UP, still = MMS_UI_CONTACT_STATIONARY;
    pixels.fill(0);  // Submission never borrows caller storage after return.
    CHECK(hit(9, 10) == HTTRANSPARENT && hit(10, 10) == HTCLIENT && hit(10, 11) == HTTRANSPARENT);
    CHECK(hit(-1, 10) == HTTRANSPARENT && hit(width, 10) == HTTRANSPARENT);
    SendMessageW(w, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(9, 10));
    release();
    Device::Send(w, touch, {down, 9});
    Device::Send(w, touch, {up, 9});
    Device::Send(w, pad, {down, 9}, {down, 9});
    Device::Send(w, pad, {up, 9}, {up, 9});
    CHECK(!p.calls && !GetCapture());
    press();
    CHECK(p.calls == 1 && p.event.kind == MMS_UI_POINTER_DOWN && p.valid && GetCapture() == w);
    CHECK(p.event.clientPx.x == 10 && std::abs(p.event.localDip.x - 960.0 / state.dpi) < 1e-8);
    const auto sequence = p.event.sequenceId;
    CHECK(api.submitPremultipliedFrame(api.context, p.id, &frame) == MMS_OK);
    CHECK(hit(10, 10) == HTTRANSPARENT && GetCapture() == w);
    CHECK(api.setOverlayBounds(api.context, p.id, x + 7, y, width, height, visible) == MMS_OK);
    SendMessageW(w, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-4, 10));
    CHECK(p.calls == 2 && p.event.kind == MMS_UI_POINTER_MOVE && p.event.clientPx.x == -4);
    CHECK(p.event.sequenceId == sequence && p.event.revision == 2);
    release();
    CHECK(p.calls == 3 && p.event.kind == MMS_UI_POINTER_UP && !GetCapture());
    press();
    CHECK(p.calls == 3);

    pixels.fill(0xff);
    CHECK(api.submitPremultipliedFrame(api.context, p.id, &frame) == MMS_OK);
    press();
    CHECK(GetCapture() == w);
    CHECK(api.setOverlayBounds(api.context, p.id, x, y, width, height,
                                visible | MMS_UI_OVERLAY_FLAG_CLICK_THROUGH) == MMS_OK);
    CHECK(p.event.kind == MMS_UI_POINTER_CANCEL && p.event.cancelReason && !GetCapture());
    CHECK((GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT) && hit(10, 10) == HTTRANSPARENT);
    auto before = p.calls;
    release();
    press();
    release();
    Device::Send(w, pen, {down, 10});
    Device::Send(w, pen, {up, 10});
    CHECK(p.calls == before);
    CHECK(api.setOverlayBounds(api.context, p.id, x, y, width, height, visible) == MMS_OK);
    CHECK(hit(10, 10) == HTCLIENT);
    Device::Send(w, touch, {down, 20});
    CHECK(p.calls == before + 1 && p.contactPhase == MMS_UI_GESTURE_BEGIN);
    Device::Send(w, touch, {still, 20}, {down, 70});
    Device::Send(w, touch, {move, 10}, {move, 110});
    CHECK(p.contactPhase == MMS_UI_GESTURE_UPDATE && (p.gesture & MMS_UI_GESTURE_PINCH));
    CHECK(p.calls == before + 3 && std::abs(p.scale - 2.0) < 1e-8);
    Device::Send(w, touch, {up, 10}, {up, 110});
    CHECK(p.calls == before + 4 && p.contactPhase == MMS_UI_GESTURE_END);
    Device::Send(w, pen, {down, 20});
    Device::Send(w, pen, {up, 20});
    CHECK(p.source == pen && p.gesture == MMS_UI_GESTURE_TAP && p.contactPhase == MMS_UI_GESTURE_END);
    Device::Send(w, pad, {down, 20}, {down, 20});
    Device::Send(w, pad, {move, 20}, {move, 20}, -24);
    CHECK(p.source == pad && p.gesture == MMS_UI_GESTURE_PAN && p.scale == 1 && p.event.clientPx.x == 20);
    CHECK(std::abs(p.shift + 24.0 * 96 / state.dpi) < 1e-8);
    Device::Send(w, pad, {up, 20}, {up, 20}, -24);
    CHECK(p.contactPhase == MMS_UI_GESTURE_END);

    Device::Send(w, touch, {down, 20});
    CHECK(api.setOverlayBounds(api.context, p.id, x, y, width + 1, height, visible) == MMS_OK);
    CHECK(p.contactPhase == MMS_UI_GESTURE_CANCEL && !IsWindowVisible(w));
    // Hiding the surface can lose the physical UP. A fresh contact must
    // work even if it reuses the same digitizer id.
    CHECK(api.submitPremultipliedFrame(api.context, p.id, &frame) == MMS_OK && IsWindowVisible(w));
    Device::Send(w, touch, {down, 20});
    CHECK(p.contactPhase == MMS_UI_GESTURE_BEGIN);
    Device::Send(w, touch, {up, 20});
    CHECK(p.contactPhase == MMS_UI_GESTURE_END && p.gesture == MMS_UI_GESTURE_TAP);
    SendMessageW(w, WM_CLOSE, 0, 0);
    CHECK(p.restored == MMS_UI_OVERLAY_RESTORE_USER && !IsWindowVisible(w));
    CHECK(api.setOverlayBounds(api.context, p.id, x, y, width, height, visible) == MMS_OK);
    press();
    CHECK(GetCapture() == w);
    CHECK(api.destroyOverlay(api.context, p.id) == MMS_OK);
    CHECK(p.valid && p.event.kind == MMS_UI_POINTER_CANCEL && !GetCapture() && !IsWindow(w));
    CHECK(hud.unbind(hud.context, p.binding) == MMS_E_NOT_FOUND);
    CHECK(hud.queryCaps(hud.context, p.id, &caps) == MMS_E_NOT_FOUND);
    p.id = 0;
    std::cout << "PASS desktop pet alpha, mouse, touch, pen, touchpad, visibility and cancellation\n";
}
