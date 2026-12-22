// Included in UiInputRouter::Impl. Panel, HUD and editor contacts share one
// recognizer, one physical frame filter and one cancellable logical owner.
    EditorGestures editor;
    HudOverlayResolver resolveOverlay;
    struct HudBinding {
        UiClient* owner;
        MmsHandle id;
        MmsUiHudBindingV1 desc;
    };
    std::vector<HudBinding> hudBindings;
    struct MouseSequence {
        MmsUiHudEventV1 event{};
        HudSurface surface{};
        uint32_t pending{};
    } hudMouse;
    struct MouseTail { HWND window{}; uint32_t button{}; } hudTail;

    MmsResult HudAccess(UiClient& c) const noexcept {
        if (auto r = Check(c)) return r;
        if (!c.hudAllowed) return MMS_E_UNSUPPORTED;
        return c.inputActive ? MMS_OK : MMS_E_NOT_READY;
    }
    MmsResult HudCaps(UiClient& c, MmsHandle overlay, MmsUiGestureCapsV1* out) {
        if (auto r = HudAccess(c)) return r;
        if (!out || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
        if (!Valid(out)) return MMS_E_VERSION;
        HudSurface surface{};
        if (overlay && (!resolveOverlay || !resolveOverlay(c, overlay, surface))) return MMS_E_NOT_FOUND;
        auto devices = c.gestureAllowed ? gestureSource.sources() & sources : 0u;
        if (!gestureSource.read && !(overlay ? surface.touchpad : editor.touchpad))
            devices &= ~MMS_UI_GESTURE_SOURCE_TOUCHPAD;
        *out = DeviceCaps(devices);
        return MMS_OK;
    }
    MmsResult BindHud(UiClient& c, const MmsUiHudBindingV1* d, MmsHandle* out) {
        if (auto r = HudAccess(c)) return r;
        if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
        if (!d || !out || d->h.size != sizeof(*d)) return MMS_E_ARGUMENT;
        if (!Valid(d)) return MMS_E_VERSION;
        constexpr uint32_t mouse = MMS_UI_HUD_LEFT | MMS_UI_HUD_RIGHT | MMS_UI_HUD_MIDDLE |
                                   MMS_UI_HUD_WHEEL | MMS_UI_HUD_HOVER;
        if (!d->onInput || d->reserved || (d->mouse & ~mouse) || (!d->mouse && !d->sources) ||
            (!d->sources != !d->gestures) || (d->sources & ~sources) || (d->flags & ~MMS_UI_HUD_PICK_MODEL) ||
            (d->gestures & ~(singleActions | pairActions | MMS_UI_GESTURE_DOUBLE_TAP)) ||
            (d->overlay && d->flags)) return MMS_E_ARGUMENT;
        MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
        if (auto r = HudCaps(c, d->overlay, &caps)) return r;
        if (!CanBind(d->sources, d->gestures, caps)) return MMS_E_UNSUPPORTED;
        if (hudBindings.size() >= maxRegions || std::count_if(hudBindings.begin(), hudBindings.end(),
            [&](const HudBinding& b) { return b.owner == &c; }) >= maxRegionsPerClient) return MMS_E_MEMORY;
        MmsHandle id{};
        if (auto r = registry.Catalog().ReservePresentationHandle(id)) return r;
        const auto at = std::find_if(hudBindings.begin(), hudBindings.end(),
            [&](const HudBinding& b) { return b.desc.priority < d->priority; });
        hudBindings.insert(at, {&c, id, *d});
        *out = id;
        return MMS_OK;
    }
    const HudBinding* FindHud(MmsHandle id) const noexcept {
        for (const auto& b : hudBindings) if (b.id == id) return &b;
        return nullptr;
    }
    void StopHud(MmsHandle binding, uint32_t reason) noexcept {
        if (gesture.target == Destination::hud && gesture.binding == binding) CancelGesture(reason);
        if (hudMouse.event.binding == binding) CancelHudMouse(reason);
    }
    void RetireHud(UiClient* client, MmsHandle overlay, bool destroyed) noexcept {
        for (auto it = hudBindings.begin(); it != hudBindings.end();) {
            if (client ? it->owner != client : it->desc.overlay != overlay) { ++it; continue; }
            StopHud(it->id, destroyed ? MMS_UI_CANCEL_STOPPING : MMS_UI_CANCEL_STALE);
            if (destroyed) it = hudBindings.erase(it);
            else ++it;
        }
    }
    MmsResult ReleaseHud(UiClient& c, MmsHandle id, uint64_t seq, bool unbind) {
        if (auto r = HudAccess(c)) return r;
        if (!id || (!unbind && !seq)) return MMS_E_ARGUMENT;
        if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
        const auto* b = FindHud(id);
        if (!b || b->owner != &c) return MMS_E_NOT_FOUND;
        if (!unbind && !(gesture.target == Destination::hud && gesture.binding == id && gesture.event.sequenceId == seq)
            && !(hudMouse.event.binding == id && hudMouse.event.sequenceId == seq)) return MMS_E_STALE;
        const auto index = b - hudBindings.data();
        StopHud(id, MMS_UI_CANCEL_RELEASE);
        if (unbind) hudBindings.erase(hudBindings.begin() + index);
        return MMS_OK;
    }

    static bool Inside(const HudSurface& s, MmsUiGeometryPointV1 p) noexcept {
        const double x = p.x - s.x, y = p.y - s.y;
        if (!s.window || !s.dpi || !(x >= 0 && y >= 0 && x < s.width && y < s.height)) return false;
        return !s.pixels || s.pixels[size_t(y) * s.stride + size_t(x) * 4 + 3] != 0;
    }
    static MmsUiGeometryPointV1 Local(const HudSurface& s, MmsUiGeometryPointV1 px) noexcept {
        return {(px.x - s.x) * 96.0 / s.dpi, (px.y - s.y) * 96.0 / s.dpi};
    }
    static bool SameSurface(const HudSurface& a, const HudSurface& b, bool overlay) noexcept {
        return a.window && a.window == b.window && a.dpi == b.dpi && a.width == b.width &&
            a.height == b.height && a.x == b.x && a.y == b.y && (overlay || a.revision == b.revision);
    }
    bool Resolve(const HudBinding& b, HudSurface& s) const {
        if (HudAccess(*b.owner)) return false;
        if (b.desc.overlay) return resolveOverlay && resolveOverlay(*b.owner, b.desc.overlay, s) && s.window;
        return editor.viewport && editor.viewport(s);
    }
    bool LiveHud(MmsHandle binding, const HudSurface& start, HudSurface& now) const {
        const auto* b = FindHud(binding);
        return b && Resolve(*b, now) && SameSurface(start, now, b->desc.overlay != 0);
    }
    // The first request at a press point populates this dispatch-only cache.
    // PASS, overlapping tools and an inline pick() never rescan that mesh.
    struct PickSample {
        int x{}, y{};
        bool ready{}, hit{};
        MmsUiHudHitV1 value{};
    } sample;
    UiClient* hudNotifying{};
    bool SamplePick(int x, int y, MmsUiHudHitV1& out) {
        if (sample.ready && sample.x == x && sample.y == y) {
            if (sample.hit) out = sample.value;
            return sample.hit;
        }
        MmsUiHudHitV1 result{Header<MmsUiHudHitV1>()};
        const bool hit = editor.pick && editor.pick(x, y, result);
        if (busy && !sample.ready) sample = {x, y, true, hit, result};
        if (hit) out = result;
        return hit;
    }
    MmsResult HudPick(UiClient& c, int x, int y, MmsUiHudHitV1* out) {
        if (auto r = HudAccess(c)) return r;
        if (!out || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
        if (!Valid(out)) return MMS_E_VERSION;
        if (busy && (hudNotifying != &c || !registry.DirectCallback())) return MMS_E_BUSY;
        HudSurface s{};
        if (!editor.viewport || !editor.pick || !editor.viewport(s) ||
            (editor.available && !editor.available())) return MMS_E_NOT_READY;
        if (!Inside(s, {double(x),double(y)})) return MMS_E_NOT_FOUND;
        return SamplePick(x, y, *out) ? MMS_OK : MMS_E_NOT_FOUND;
    }
    static uint32_t Mods() noexcept {
        return ((GetKeyState(VK_MENU) & 0x8000) ? MMS_UI_HUD_ALT : 0u) |
               ((GetKeyState(VK_CONTROL) & 0x8000) ? MMS_UI_POINTER_CONTROL : 0u) |
               ((GetKeyState(VK_SHIFT) & 0x8000) ? MMS_UI_POINTER_SHIFT : 0u);
    }
    MmsResult NotifyHud(const HudBinding& b, MmsUiHudEventV1& e, uint32_t& disposition) noexcept {
        if (b.owner->stopping || !b.owner->inputActive) return MMS_E_NOT_READY;
        if ((b.desc.flags & MMS_UI_HUD_PICK_MODEL) && (e.kind == MMS_UI_POINTER_DOWN ||
            (e.gesture && e.gesture->phase == MMS_UI_GESTURE_BEGIN))) {
            MmsUiHudHitV1 hit{};
            if (SamplePick(int(e.clientPx.x), int(e.clientPx.y), hit)) e.model = hit.model;
        }
        struct Call {
            const HudBinding& b;
            const MmsUiHudEventV1& event;
            uint32_t disposition = MMS_UI_INPUT_PASS;
            static MmsResult Invoke(void* p) {
                auto& c = *static_cast<Call*>(p);
                return c.b.desc.onInput(c.b.desc.user, &c.event, &c.disposition);
            }
        } call{b, e};
        hudNotifying = b.owner;
        const auto result = registry.WithReadOnlyCallback(Call::Invoke, &call);
        hudNotifying = nullptr;
        disposition = call.disposition;
        return result ? result : disposition > MMS_UI_INPUT_HANDLED ? MMS_E_ARGUMENT : MMS_OK;
    }

    bool NativeSurface(HWND root, bool timeline, HudSurface& s) const {
        if (!editor.action || !editor.hit) return false;
        if (!timeline) return editor.viewport && editor.viewport(s) && s.window == root;
        RECT r{};
        if (!GetClientRect(root, &r)) return false;
        s.window = root;
        s.width = r.right; s.height = r.bottom;
        using DpiFn = UINT(WINAPI*)(HWND);
        static const auto dpi = reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        s.dpi = dpi ? dpi(root) : 96;
        return s.dpi != 0;
    }
    bool NativeContact(bool timeline, MmsUiGeometryPointV1 px) const {
        const int x = int(px.x), y = int(px.y);
        return editor.hit && !CanvasHit(MAKELPARAM(x,y)) && editor.hit(timeline, x, y);
    }
    bool CurveSurface(HWND root, uint32_t source, HudSurface& s) const noexcept {
        RECT plot{};
        if (!editor.curveAction || !editor.curveBounds || !editor.curveBounds(root, source, plot, s.dpi)) return false;
        s.window = root;
        s.x = plot.left; s.y = plot.top;
        s.width = plot.right - plot.left; s.height = plot.bottom - plot.top;
        return s.dpi && !IsRectEmpty(&plot);
    }
    bool SurfaceCandidate(HWND root, MmsHandle overlay, const mms_gesture::WindowsFrame& frame, bool curve) const {
        const auto p = frame.contacts[0].clientPx;
        if (curve) {
            // A modeless editor has its own client coordinates. Never offer
            // its points to the main window's HUD or timeline.
            HudSurface s{};
            return (frame.source & sources) && CurveSurface(root, frame.source, s) && Inside(s, p);
        }
        if (!overlay && CanvasHit(MAKELPARAM(int(p.x), int(p.y)))) {
            runtime_log::Trace("GESTURE surface reserved by canvas");
            return false;
        }
        if (!overlay && (NativeContact(false, p) || NativeContact(true, p))) return true;
        for (const auto& b : hudBindings) {
            if (b.desc.overlay != overlay || !Accepts(b.desc.sources, b.desc.gestures, frame.source)) continue;
            HudSurface s{};
            if (Resolve(b, s) && s.window == root && Inside(s, p)) return true;
        }
        return false;
    }
    bool SurfaceCurrent() const {
        HudSurface now{};
        if (gesture.target == Destination::curve)
            return CurveSurface(gesture.root, gesture.event.source, now) && SameSurface(gesture.surface, now, false);
        if (gesture.target == Destination::hud) return LiveHud(gesture.binding, gesture.surface, now);
        return NativeSurface(gesture.root, gesture.target == Destination::timeline, now) &&
               SameSurface(gesture.surface, now, false);
    }
    MmsResult NotifySurfaceGesture(uint32_t& disposition) noexcept {
        if (gesture.target == Destination::curve) {
            disposition = editor.curveAction && editor.curveAction(gesture.root, gesture.event, gesture.surface.dpi)
                ? MMS_UI_INPUT_HANDLED : MMS_UI_INPUT_PASS;
            return MMS_OK;
        }
        if (gesture.target != Destination::hud) {
            disposition = editor.action && editor.action(gesture.target == Destination::timeline, gesture.event, gesture.surface.dpi)
                ? MMS_UI_INPUT_HANDLED : MMS_UI_INPUT_PASS;
            return MMS_OK;
        }
        const auto* b = FindHud(gesture.binding);
        if (!b) return MMS_E_STALE;
        auto& e = gesture.hud;
        e.gesture = &gesture.event;
        e.modifiers = Mods();
        e.localDip = gesture.event.centerDip;
        // Preserve the sampled pixel at fractional DPI. A DIP round trip can
        // land just below an integer and pick the neighbouring triangle.
        e.clientPx = gesture.contacts[0].clientPx;
        if (gesture.event.contacts.count == 2) {
            const auto& second = gesture.contacts[1].clientPx;
            e.clientPx = {(e.clientPx.x + second.x) * .5, (e.clientPx.y + second.y) * .5};
        }
        e.cancelReason = gesture.event.cancelReason;
        return NotifyHud(*b, e, disposition);
    }
    bool SurfacePoints(mms_gesture::WindowsFrame& frame, const HudSurface& s) const {
        for (uint32_t i = 0; i < frame.count; ++i) {
            auto& c = frame.contacts[i];
            if (c.phase == MMS_UI_CONTACT_DOWN) {
                if (!Inside(s, c.clientPx)) return false;
                if ((gesture.target == Destination::viewport || gesture.target == Destination::timeline) &&
                    !NativeContact(gesture.target == Destination::timeline, c.clientPx))
                    return false;
            }
            c.localDip = Local(s, c.clientPx);
        }
        return true;
    }
    void BeginSurface(HWND root, MmsHandle overlay, mms_gesture::WindowsFrame frame, bool curve) noexcept {
        auto begin = [&](Destination target, const HudBinding* b, const HudSurface& s) {
            gesture.target = target;
            if (!SurfacePoints(frame, s)) { gesture = {}; return false; }
            gesture.root = root;
            gesture.device = frame.device;
            gesture.surface = s;
            gesture.surface.pixels = nullptr;
            gesture.binding = b ? b->id : UINT64_MAX;
            gesture.owner = b ? b->owner : nullptr;
            gesture.desc.gestures = b ? b->desc.gestures :
                (target == Destination::curve ? MMS_UI_GESTURE_DRAG : singleActions) | padActions;
            auto& e = gesture.event;
            e.h = Header<MmsUiGestureEventV1>();
            e.source = frame.source;
            e.sequenceId = NextSequence();
            e.geometryRevision = s.revision;
            if (b) gesture.hud = {Header<MmsUiHudEventV1>(), b->id, overlay, s.revision, e.sequenceId};
            return ProcessGesture(frame, MMS_UI_GESTURE_BEGIN, true);
        };
        if (curve) {
            HudSurface s{};
            if (CurveSurface(root, frame.source, s)) begin(Destination::curve, nullptr, s);
            return;
        }
        for (const auto& b : hudBindings) {
            if (b.desc.overlay != overlay || !Accepts(b.desc.sources, b.desc.gestures, frame.source)) continue;
            HudSurface s{};
            if (Resolve(b, s) && s.window == root && begin(Destination::hud, &b, s)) return;
        }
        if (overlay) return;
        for (const bool timeline : {false, true}) {
            HudSurface s{};
            if (NativeSurface(root, timeline, s) && begin(timeline ? Destination::timeline : Destination::viewport, nullptr, s))
                return;
        }
    }
    void ContinueSurface(mms_gesture::WindowsFrame frame, uint32_t phase) noexcept {
        if (frame.count == 2 && frame.contacts[1].contactId == gesture.contacts[0].contactId)
            std::swap(frame.contacts[0], frame.contacts[1]);
        auto s = gesture.surface;
        if (gesture.target == Destination::hud && !LiveHud(gesture.binding, gesture.surface, s)) {
            FinishGesture(MMS_UI_CANCEL_STALE);
            return;
        }
        ProcessGesture(frame, phase, SurfacePoints(frame, s));
    }

    static uint32_t MouseButton(UINT msg) noexcept {
        switch (msg) {
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: return MMS_UI_HUD_LEFT;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: return MMS_UI_HUD_RIGHT;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: return MMS_UI_HUD_MIDDLE;
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: return MMS_UI_HUD_WHEEL;
        case WM_MOUSEMOVE: return MMS_UI_HUD_HOVER;
        default: return 0;
        }
    }
    static void MousePoint(MmsUiHudEventV1& e, const HudSurface& s, POINT pt, UINT msg, WPARAM wp) noexcept {
        e.clientPx = {double(pt.x), double(pt.y)};
        e.localDip = Local(s, e.clientPx);
        e.modifiers = Mods() | ((wp & MK_SHIFT) ? MMS_UI_POINTER_SHIFT : 0u) |
            ((wp & MK_CONTROL) ? MMS_UI_POINTER_CONTROL : 0u) |
            ((msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK || msg == WM_MBUTTONDBLCLK)
                ? MMS_UI_POINTER_DOUBLE : 0u);
        e.wheelX = msg == WM_MOUSEHWHEEL ? GET_WHEEL_DELTA_WPARAM(wp) : 0;
        e.wheelY = msg == WM_MOUSEWHEEL ? GET_WHEEL_DELTA_WPARAM(wp) : 0;
    }
    bool MouseCurrent() const {
        HudSurface s{};
        return LiveHud(hudMouse.event.binding, hudMouse.surface, s) && GetCapture() == s.window;
    }
    void FinishHudMouse(uint32_t reason) noexcept {
        const auto state = hudMouse;
        hudMouse = {};
        if (reason) {
            hudTail = {state.surface.window, state.event.button};
            if (const auto* b = FindHud(state.event.binding)) {
                auto e = state.event;
                e.kind = MMS_UI_POINTER_CANCEL;
                e.cancelReason = reason;
                uint32_t ignored{};
                NotifyHud(*b, e, ignored);
            }
        }
        if (GetCapture() == state.surface.window) ReleaseCapture();
    }
    void CancelHudMouse(uint32_t reason) noexcept {
        if (!hudMouse.event.binding) return;
        if (!hudMouse.pending) hudMouse.pending = reason;
        if (busy || registry.InCallback()) {
            if (!busy) registry.RequestPresentation();
            return;
        }
        busy = true;
        FinishHudMouse(hudMouse.pending);
        EndDispatch();
    }
    bool HudMouseMessage(HWND root, MmsHandle overlay, UINT msg, WPARAM wp, LPARAM lp, bool allowed) noexcept {
        if (hudBindings.empty() && !hudTail.window) return false;
        const auto button = MouseButton(msg);
        const bool up = msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP;
        const bool down = button && !up && button < MMS_UI_HUD_WHEEL;
        if (hudTail.window == root && hudTail.button == button && (down || up)) {
            hudTail = {};
            if (up && GetCapture() != root) return true;
        }
        auto& e = hudMouse.event;
        if (e.binding) {
            if (root != hudMouse.surface.window && msg != WM_ACTIVATEAPP && msg != WM_COMMAND &&
                !(msg == WM_KEYDOWN && wp == VK_ESCAPE)) return false;
            if (!button) {
                if (const auto reason = GestureInterruption(msg, wp, lp)) {
                    CancelHudMouse(reason);
                    return reason == MMS_UI_CANCEL_ESCAPE || msg == WM_CAPTURECHANGED;
                }
                return false;
            }
            if (busy || registry.InCallback() || !allowed || hudMouse.pending || !MouseCurrent()) {
                CancelHudMouse(allowed ? MMS_UI_CANCEL_STALE : MMS_UI_CANCEL_HOST);
                return true;
            }
            if (button != MMS_UI_HUD_HOVER && !(up && button == e.button)) return true;
            busy = true;
            e.kind = up ? MMS_UI_POINTER_UP : MMS_UI_POINTER_MOVE;
            MousePoint(e, hudMouse.surface, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, msg, wp);
            uint32_t disposition{};
            const auto result = NotifyHud(*FindHud(e.binding), e, disposition);
            if (up) FinishHudMouse(0);
            else if (hudMouse.pending || result || disposition != MMS_UI_INPUT_HANDLED || !MouseCurrent())
                FinishHudMouse(hudMouse.pending ? hudMouse.pending : result ? MMS_UI_CANCEL_ERROR :
                    disposition != MMS_UI_INPUT_HANDLED ? MMS_UI_CANCEL_RELEASE : MMS_UI_CANCEL_CAPTURE);
            EndDispatch();
            return true;
        }
        if (!button || up || !allowed || busy || completing || last.region || draft.owner || gesture.binding ||
            registry.InCallback() || GetCapture() || !IsWindowEnabled(root)) return false;
        if (msg == WM_MOUSEMOVE && (wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) return false;
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (button == MMS_UI_HUD_WHEEL && !ScreenToClient(root, &pt)) return false;
        if (!overlay && CanvasHit(MAKELPARAM(pt.x, pt.y))) return false;
        busy = true;
        struct Reset { Impl& self; ~Reset() { self.EndDispatch(); } } reset{*this};
        for (const auto& b : hudBindings) {
            if (b.desc.overlay != overlay || !(b.desc.mouse & button)) continue;
            HudSurface s{};
            if (!Resolve(b, s) || s.window != root || !Inside(s, {double(pt.x), double(pt.y)})) continue;
            MmsUiHudEventV1 press{Header<MmsUiHudEventV1>(), b.id, overlay, s.revision, NextSequence()};
            press.kind = down ? MMS_UI_POINTER_DOWN :
                button == MMS_UI_HUD_WHEEL ? MMS_UI_HUD_MOUSE_WHEEL : MMS_UI_HUD_MOUSE_HOVER;
            press.button = button;
            MousePoint(press, s, pt, msg, wp);
            s.pixels = nullptr;
            if (down) hudMouse = {press, s};
            uint32_t disposition{};
            const auto result = NotifyHud(b, press, disposition);
            if (result || disposition != MMS_UI_INPUT_HANDLED) {
                hudMouse = {};
                if (result) {
                    if (down) hudTail = {root, button};
                    return true;
                }
                continue;
            }
            if (down) {
                e = press;
                if (!hudMouse.pending && !GetCapture()) SetCapture(root);
                if (hudMouse.pending || !MouseCurrent())
                    FinishHudMouse(hudMouse.pending ? hudMouse.pending : MMS_UI_CANCEL_CAPTURE);
            }
            return true;
        }
        return false;
    }
