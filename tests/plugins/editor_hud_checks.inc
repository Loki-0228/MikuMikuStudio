// Exercise the DLL service and the same root dispatcher used by MainWndProc.
// Only the digitizer and model hit are deterministic fixtures.
namespace editor_hud {
struct Probe {
    MmsUiHudApiV1 api{};
    MmsUiHudEventV1 last{};
    uint32_t count{}, phase{}, action{}, accept{MMS_UI_INPUT_HANDLED};
    bool inlinePick{};
    double zoom{}, shift{};
    static MmsResult MMS_CALL Input(void* p, const MmsUiHudEventV1* e, uint32_t* disposition) {
        auto& self = *static_cast<Probe*>(p);
        ++self.count;
        self.last = *e;
        self.last.gesture = nullptr;
        if (e->gesture) {
            self.phase = e->gesture->phase;
            self.action = e->gesture->gesture;
            self.zoom = e->gesture->scale;
            self.shift = e->gesture->translationDip.x;
        }
        if (e->kind == MMS_UI_POINTER_DOWN) {
            MmsUiHudHitV1 hit{Header<MmsUiHudHitV1>()};
            self.inlinePick = self.api.pick(self.api.context, int(e->clientPx.x), int(e->clientPx.y), &hit) == MMS_OK &&
                hit.triangle == 5 && hit.model.id.lo == e->model.id.lo &&
                self.api.unbind(self.api.context, e->binding) == MMS_E_BUSY;
        }
        *disposition = self.accept;
        return MMS_OK;
    }
};
static mms_gesture::WindowsFrame frame;
static bool Read(HWND root, HWND host, WPARAM, mms_gesture::WindowsFrame& out) noexcept {
    out = frame;
    return root == host;
}
static uint32_t Sources() noexcept { return MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_PEN; }
static uint32_t Classify(WPARAM) noexcept { return frame.source; }
static bool Multi() noexcept { return true; }
}

static void RunEditorHud(Manager& manager, Query query, Query mouseOnly, Query other) {
    using namespace editor_hud;
    auto& router = manager.Ui().Input();
    router.SetGestureSource({Sources, Read, Classify, Multi});
    HWND root = CreateWindowExW(0, L"STATIC", L"hud-input", WS_POPUP, -1800, -1800, 800, 600,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(root);
    unsigned scans = 0, viewport = 0, timeline = 0;
    uint32_t phase{}, action{};
    uint64_t revision = 42;
    bool available = true;
    EditorGestures editor{};
    editor.viewport = [&](HudSurface& s) {
        s = {root, 144, 500, 400, revision};
        s.x = 150; s.y = 30;
        return available;
    };
    editor.pick = [&](int x, int, MmsUiHudHitV1& h) {
        ++scans;
        if (x == 501) return false;
        h.model.id.lo = 733;
        h.triangle = 5;
        h.revision = revision;
        return true;
    };
    editor.hit = [&](bool t, int x, int) { return available && (t ? x < 120 : x >= 150 && x < 650); };
    editor.action = [&](bool t, const MmsUiGestureEventV1& e, uint32_t dpi) {
        CHECK(dpi != 0);
        ++(t ? timeline : viewport);
        phase = e.phase; action = e.gesture;
        return true;
    };
    router.SetEditorGestures(std::move(editor));
    Probe a{}, pass{}, b{};
    auto& api = a.api;
    constexpr uint32_t size = sizeof(MmsUiHudApiV1);
    CHECK(query(MMS_UI_HUD_SERVICE, 1, 1, size, &api) == MMS_E_VERSION);
    CHECK(query(MMS_UI_HUD_SERVICE, 1, 0, size-1, &api) == MMS_E_ARGUMENT && !api.context);
    CHECK(query(MMS_UI_HUD_SERVICE, 1, 0, size, &api) == MMS_OK);
    CHECK(api.h.size == size && api.h.major == 1 && api.h.minor == 0);
    CHECK(mouseOnly(MMS_UI_HUD_SERVICE, 1, 0, size, &b.api) == MMS_OK);
    CHECK(other(MMS_UI_HUD_SERVICE, 1, 0, size, &pass.api) == MMS_OK);
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(api.queryCaps(b.api.context, 0, &caps) == MMS_OK && !caps.sources);
    CHECK(api.queryCaps(api.context, 0, &caps) == MMS_OK && caps.maxContacts == 2);
    MmsUiHudBindingV1 d{Header<MmsUiHudBindingV1>()};
    d.mouse = MMS_UI_HUD_LEFT | MMS_UI_HUD_RIGHT | MMS_UI_HUD_MIDDLE | MMS_UI_HUD_HOVER | MMS_UI_HUD_WHEEL;
    d.sources = Sources();
    d.gestures = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_TAP;
    d.flags = MMS_UI_HUD_PICK_MODEL;
    d.onInput = Probe::Input;
    d.user = &a;
    MmsHandle owner{}, high{};
    CHECK(api.bind(b.api.context, &d, &owner) == MMS_E_UNSUPPORTED && !owner);
    CHECK(api.bind(api.context, &d, &owner) == MMS_OK && owner);
    d.priority = 3; d.user = &pass; pass.accept = MMS_UI_INPUT_PASS;
    CHECK(api.bind(pass.api.context, &d, &high) == MMS_OK);
    CHECK(api.unbind(api.context, high) == MMS_E_NOT_FOUND);
    MmsUiHudHitV1 hit{Header<MmsUiHudHitV1>()};
    MmsResult worker{};
    std::thread([&] {worker = api.pick(api.context, 180, 90, &hit);}).join();
    CHECK(worker == MMS_E_THREAD && !hit.model.id.lo);
    CHECK(api.pick(api.context, 501, 90, &hit) == MMS_E_NOT_FOUND && !hit.model.id.lo);
    CHECK(api.pick(api.context, 100, 90, &hit) == MMS_E_NOT_FOUND && scans == 1);
    const auto dispatch = [&](UINT msg, WPARAM wp = 0, LPARAM lp = 0, bool allow = true) {
        return router.Dispatch(root, msg, wp, lp, allow);
    };
    CHECK(!dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(140, 90)));
    CHECK(dispatch(WM_MOUSEMOVE, 0, MAKELPARAM(180, 90)) && scans == 1);
    CHECK(dispatch(WM_RBUTTONDOWN, MK_RBUTTON|MK_SHIFT, MAKELPARAM(180, 90)));
    CHECK(router.Active() && GetCapture() == root && a.inlinePick && pass.inlinePick && scans == 2);
    CHECK(a.last.localDip.x == 20 && a.last.localDip.y == 40 && a.last.model.id.lo == 733);
    CHECK(a.last.button == MMS_UI_HUD_RIGHT && (a.last.modifiers & MMS_UI_POINTER_SHIFT));
    CHECK(api.cancel(api.context, owner, a.last.sequenceId + 1) == MMS_E_STALE);
    CHECK(dispatch(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(120, 20)) && a.last.localDip.x == -20);
    CHECK(dispatch(WM_RBUTTONUP, 0, MAKELPARAM(120,20)) && a.last.kind == MMS_UI_POINTER_UP);
    CHECK(!router.Active() && !GetCapture() && scans == 2 && pass.count == 2);
    POINT screen{180, 90};
    CHECK(ClientToScreen(root, &screen));
    CHECK(dispatch(WM_MOUSEHWHEEL, MAKEWPARAM(0, -120), MAKELPARAM(screen.x, screen.y)));
    CHECK(a.last.wheelX == -120 && !a.last.wheelY && scans == 2);
    CHECK(dispatch(WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(180,90)));
    CHECK(a.last.modifiers & MMS_UI_POINTER_DOUBLE);
    CHECK(dispatch(WM_KEYDOWN, VK_ESCAPE) && a.last.cancelReason == MMS_UI_CANCEL_ESCAPE);
    CHECK(dispatch(WM_LBUTTONUP) && !router.Active());
    CHECK(dispatch(WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(180,90)));
    ++revision;
    router.Validate();
    CHECK(a.last.cancelReason == MMS_UI_CANCEL_STALE && !GetCapture());
    CHECK(dispatch(WM_MBUTTONUP));
    CHECK(!dispatch(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(180,90), false));
    const auto contact = [&](UINT msg, WORD id, int x, int x2 = 0, bool allow = true) {
        ++frame.frameId;
        frame.source = MMS_UI_GESTURE_SOURCE_TOUCH;
        frame.count = x2 ? 2 : 1;
        for (uint32_t i=0; i<frame.count; ++i) {
            auto& c = frame.contacts[i];
            c = {Header<MmsUiContactV1>()};
            c.contactId = i+1;
            c.phase = c.contactId == id && msg == WM_POINTERDOWN ? MMS_UI_CONTACT_DOWN :
                      c.contactId == id && msg == WM_POINTERUP ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
            c.clientPx = {double(i ? x2 : x), 90};
        }
        return dispatch(msg, id, 0, allow);
    };
    CHECK(contact(WM_POINTERDOWN,1,210) && a.phase == MMS_UI_GESTURE_BEGIN);
    CHECK(contact(WM_POINTERDOWN,2,210,300));
    CHECK(contact(WM_POINTERUPDATE,1,240,330));
    CHECK(a.action == MMS_UI_GESTURE_PAN && a.zoom == 1 && a.shift == 20 && !viewport && !timeline);
    const auto before = a.count;
    CHECK(dispatch(WM_POINTERUPDATE,2) && a.count == before);
    CHECK(contact(WM_POINTERUP,1,240,330) && a.phase == MMS_UI_GESTURE_END);
    CHECK(dispatch(WM_POINTERUP,2) && !router.Active());
    CHECK(contact(WM_POINTERDOWN,1,210));
    CHECK(api.cancel(api.context, owner, a.last.sequenceId) == MMS_OK && a.phase == MMS_UI_GESTURE_CANCEL);
    CHECK(dispatch(WM_POINTERUP,1));
    a.accept = MMS_UI_INPUT_PASS;
    CHECK(contact(WM_POINTERDOWN,1,210) && viewport == 1);
    CHECK(contact(WM_POINTERDOWN,2,210,300));
    CHECK(contact(WM_POINTERUPDATE,1,240,330) && action == MMS_UI_GESTURE_PAN);
    CHECK(contact(WM_POINTERUP,1,240,330) && phase == MMS_UI_GESTURE_END && viewport == 4);
    CHECK(dispatch(WM_POINTERUP,2));
    CHECK(api.unbind(api.context, owner) == MMS_OK && api.unbind(pass.api.context, high) == MMS_OK);
    CHECK(contact(WM_POINTERDOWN,1,30) && timeline == 1);
    CHECK(contact(WM_POINTERUP,1,30) && phase == MMS_UI_GESTURE_END && action == MMS_UI_GESTURE_TAP);
    CHECK(contact(WM_POINTERDOWN,1,30));
    CHECK(contact(WM_POINTERUPDATE,1,40,0,false) && phase == MMS_UI_GESTURE_CANCEL);
    CHECK(dispatch(WM_POINTERUP,1));
    CHECK(!contact(WM_POINTERDOWN,1,130) && !router.Active() && !router.HasRegions());
    available = false;
    CHECK(api.pick(api.context, 180, 90, &hit) == MMS_E_NOT_READY);
    router.SetEditorGestures({});
    CHECK(DestroyWindow(root));
    std::cout << "PASS HUD dispatch, shared picks, mouse, editor handoff, two-finger translation and cancellation\n";
}
