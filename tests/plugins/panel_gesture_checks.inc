// Replay complete physical frames through the mounted panel subclass. Only
// the Windows digitizer is replaced. The host still maps and routes samples.
namespace {
constexpr uint32_t touch = MMS_UI_GESTURE_SOURCE_TOUCH;
constexpr uint32_t pen = MMS_UI_GESTURE_SOURCE_PEN;
constexpr uint32_t touchpad = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
constexpr uint32_t padActions = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH;
constexpr uint32_t navigation = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_ROTATE;
constexpr uint32_t actions = MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_LONG_PRESS | MMS_UI_GESTURE_DRAG | navigation;
constexpr uint32_t down = MMS_UI_CONTACT_DOWN, move = MMS_UI_CONTACT_MOVE, up = MMS_UI_CONTACT_UP;
constexpr uint32_t still = MMS_UI_CONTACT_STATIONARY;
constexpr WORD firstId = 41, secondId = 7;

struct Digitizer {
    inline static thread_local mms_gesture::WindowsFrame frame{};
    inline static thread_local bool readable = true;
    inline static thread_local uint32_t sources = touch;
    inline static thread_local bool paired = true;
    static uint32_t Classify(WPARAM) noexcept { return frame.source; }
    static bool Multitouch() noexcept { return paired; }
    static uint32_t Sources() noexcept { return sources; }
    static bool Read(HWND panel, HWND host, WPARAM wp, mms_gesture::WindowsFrame& out) noexcept {
        if (!readable || !IsChild(host, panel)) return false;
        for (uint32_t i = 0; i < frame.count; ++i) {
            if (frame.contacts[i].contactId != LOWORD(wp)) continue;
            out = frame;
            return true;
        }
        return false;
    }
    struct Sample { uint32_t phase; LONG x, y; WORD id; };
    static void Send(HWND panel, HWND host, Sample a, Sample b = {}, uint32_t source = touch,
                     MmsUiGeometryPointV1 translationPx = {}, double scale = 1) {
        ++frame.frameId;
        frame.device = &frame;
        frame.source = source;
        frame.count = b.id ? 2 : 1;
        frame.padTranslationPx = translationPx;
        frame.padScale = scale;
        const Sample samples[]{a, b};
        for (uint32_t i = 0; i < frame.count; ++i) {
            const auto& sample = samples[i];
            auto& c = frame.contacts[i];
            c = {};
            c.h = Header<MmsUiContactV1>();
            c.phase = sample.phase;
            c.contactId = sample.id;
            if (sample.id == firstId) c.flags = MMS_UI_CONTACT_PRIMARY;
            if (source == pen && sample.phase == move) {
                c.fields = MMS_UI_CONTACT_FIELD_PRESSURE | MMS_UI_CONTACT_FIELD_TILT;
                c.pressure = 0.375f;
                c.tiltXDeg = -20;
                c.tiltYDeg = 15;
                c.flags |= MMS_UI_CONTACT_BARREL;
            } else if (source == pen && sample.phase == up) {
                c.fields = MMS_UI_CONTACT_FIELD_PRESSURE; // Measured zero
            }
            POINT p{sample.x, sample.y};
            MapWindowPoints(panel, host, &p, 1);
            c.clientPx = {double(p.x), double(p.y)};
        }
        // These WM_POINTER and POINTER_MESSAGE_FLAG constants are absent
        // when this test is compiled with the Windows 7 SDK target macros.
        for (uint32_t i = 0; i < frame.count && IsWindow(panel); ++i) {
            const auto& sample = samples[i];
            if (sample.phase == still) continue;
            const UINT msg = sample.phase == down ? 0x246u : sample.phase == up ? 0x247u : 0x245u;
            WORD flags = 0x4000; // Confidence
            if (sample.id == firstId) flags |= 0x2000;
            if (sample.phase == down) flags |= 0x0001;
            if (sample.phase != up) flags |= source == touchpad ? 0x0006 : 0x0016; // No button on a two-finger slide.
            SendMessageW(panel, msg, MAKEWPARAM(sample.id, flags), 0);
        }
    }
    static void Pad(HWND panel, HWND host, POINT cursor, uint32_t phase,
                    MmsUiGeometryPointV1 translationPx = {}, double scale = 1) {
        // Both contacts stay at the initial cursor. The system reports
        // cumulative pan and pinch separately from pointer positions.
        Send(panel, host, {phase, cursor.x, cursor.y, firstId}, {phase, cursor.x, cursor.y, secondId},
             touchpad, translationPx, scale);
    }
};

struct GestureProbe {
    enum class Mode { Accept, PassBegin, CancelUpdate, PassUpdate, FailUpdate, BadDisposition, FailEnd };
    Mode mode = Mode::Accept;
    MmsUiGestureApiV1 api{};
    MmsUiGestureBindingV1 desc{};
    MmsHandle binding = 0;
    MmsUiGestureEventV1 last{};
    MmsUiContactV1 contacts[2]{};
    unsigned calls = 0, terminals = 0;
    bool inside = false;
    void Setup(MmsUiGestureApiV1 service, MmsHandle region) {
        api = service;
        desc = {Header<MmsUiGestureBindingV1>(), region, touch, actions, this, Receive};
    }
    void Bind() {
        binding = 0;
        CHECK(api.bind(api.context, &desc, &binding) == MMS_OK && binding);
    }
    static MmsResult MMS_CALL Receive(void* user, const MmsUiGestureEventV1* event, uint32_t* disposition) {
        auto& p = *static_cast<GestureProbe*>(user);
        CHECK(!p.inside && event && disposition);
        if (p.inside || !event || !disposition) return MMS_E_FAILED;
        p.inside = true;
        ++p.calls;
        const auto& e = *event;
        CHECK(e.h.size == sizeof(e) && e.h.major == 1 && !e.h.minor);
        CHECK(e.region == p.desc.region && (e.source & p.desc.sources) && e.sequenceId && e.geometryRevision);
        CHECK(e.contacts.data && e.contacts.recordVersion == 1 && e.contacts.stride == sizeof(MmsUiContactV1));
        CHECK(e.contacts.count && e.contacts.count <= 2);
        CHECK(std::isfinite(e.scale) && e.scale > 0 && std::isfinite(e.rotationRad));
        CHECK((e.phase == MMS_UI_GESTURE_CANCEL) == !!e.cancelReason);
        if (e.phase == MMS_UI_GESTURE_BEGIN) {
            CHECK(!e.frameIndex && !e.gesture && e.sequenceId != p.last.sequenceId);
        } else {
            CHECK(e.sequenceId == p.last.sequenceId && e.source == p.last.source);
            CHECK(e.frameIndex > p.last.frameIndex && e.timeUs >= p.last.timeUs);
        }
        if (e.phase == MMS_UI_GESTURE_END || e.phase == MMS_UI_GESTURE_CANCEL) ++p.terminals;
        p.last = e;
        p.last.contacts.data = nullptr;
        if (e.contacts.data && e.contacts.count <= 2) {
            for (uint64_t i = 0; i < e.contacts.count; ++i) {
                const auto& c = static_cast<const MmsUiContactV1*>(e.contacts.data)[i];
                CHECK(c.h.size == sizeof(c) && c.h.major == 1 && !c.h.minor && c.contactId);
                p.contacts[i] = c;
            }
        }
        *disposition = MMS_UI_INPUT_HANDLED;
        MmsResult result = MMS_OK;
        if (e.phase == MMS_UI_GESTURE_BEGIN && p.mode == Mode::PassBegin) *disposition = MMS_UI_INPUT_PASS;
        if (e.phase == MMS_UI_GESTURE_END && p.mode == Mode::FailEnd) result = MMS_E_FAILED;
        if (e.phase == MMS_UI_GESTURE_UPDATE) {
            if (p.mode == Mode::PassUpdate) *disposition = MMS_UI_INPUT_PASS;
            if (p.mode == Mode::BadDisposition) *disposition = 99;
            if (p.mode == Mode::FailUpdate) result = MMS_E_FAILED;
            if (p.mode == Mode::CancelUpdate) {
                MmsHandle other = 99;
                CHECK(p.api.bind(p.api.context, &p.desc, &other) == MMS_E_BUSY && other == 99);
                CHECK(p.api.unbind(p.api.context, p.binding) == MMS_E_BUSY);
                CHECK(p.api.cancel(p.api.context, p.binding, e.sequenceId) == MMS_OK);
                CHECK(p.last.phase == MMS_UI_GESTURE_UPDATE);
            }
        }
        p.inside = false;
        return result;
    }
};

struct GesturePanel {
    PanelInputProbe pointer;
    GestureProbe pass, owner;
    Fixture f;
    UiInputRouter& input = f.registry.Input();
    HWND root = f.factory.child;
    MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
    MmsUiInputRegionV1 area{};
    MmsUiInputApiV1& regions = pointer.api;
    MmsUiGestureApiV1 api{};

    explicit GesturePanel(bool passFirst = false, uint32_t sources = touch) {
        Digitizer::sources = sources;
        f.owner.inputActive = f.owner.gestureAllowed = true;
        input.SetPanelDispatcher([this](HWND h, HWND p, UINT m, WPARAM w, LPARAM l) {
            return input.Dispatch(h, m, w, l, true, p);
        });
        input.SetGestureSource({Digitizer::Sources, Digitizer::Read, Digitizer::Classify, Digitizer::Multitouch});
        api = input.GestureApi(f.owner);
        regions = input.Api(f.owner);
        ShowWindow(f.host, SW_SHOWNA);
        SetActiveWindow(f.host);
        SetFocus(root);
        CHECK(IsWindowVisible(root) && GetFocus() == root);
        auto geometry = f.registry.Catalog().GeometryApi(f.owner);
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        CHECK(geometry.resolve(geometry.context, S("example.surfacefailure.panel"), &target) == MMS_OK);
        CHECK(geometry.acquire(geometry.context, &target, 0, &view) == MMS_OK && view.targetDpi);
        CHECK(geometry.releaseSnapshot(geometry.context, view.handle) == MMS_OK);
        area = pointer.Area(view);
        if (passFirst) {
            Register(pass);
            pass.mode = GestureProbe::Mode::PassBegin;
            pass.Bind();
        }
        Register(owner);
    }
    void Register(GestureProbe& p) {
        MmsHandle region = 0;
        CHECK(regions.registerRegion(regions.context, &area, &region) == MMS_OK && region);
        p.Setup(api, region);
    }
    void Send(uint32_t phase, LONG x = 170, LONG y = 35) {
        Digitizer::Send(root, f.host, {phase, x, y, firstId});
    }
    void Pair(Digitizer::Sample a, Digitizer::Sample b = {}) {
        Digitizer::Send(root, f.host, a, b);
    }
};

void GestureContracts() {
    GesturePanel s;
    auto& p = s.owner;
    const auto& api = s.api;
    const auto region = p.desc.region;
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(api.h.size == sizeof(api) && api.h.major == 1 && !api.h.minor);
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_OK);
    CHECK(caps.sources == touch && caps.gestures == actions && caps.maxContacts == 2 && caps.maxBindings);
    CHECK(!caps.reserved && !s.input.Active());
    CHECK(api.queryCaps(api.context, region, nullptr) == MMS_E_ARGUMENT);
    --caps.h.size;
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_E_ARGUMENT);
    caps.h = Header<MmsUiGestureCapsV1>();
    ++caps.h.minor;
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_E_VERSION);
    caps.h = Header<MmsUiGestureCapsV1>();
    s.f.owner.gestureAllowed = false;
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_E_UNSUPPORTED);
    s.f.owner.gestureAllowed = true;
    s.f.owner.inputActive = false;
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_E_NOT_READY);
    s.f.owner.inputActive = true;
    const auto reject = [&](MmsUiGestureBindingV1 desc, MmsResult expected) {
        MmsHandle output = 99;
        CHECK(api.bind(api.context, &desc, &output) == expected && output == 99);
    };
    auto bad = p.desc;
    bad.h.size--;
    reject(bad, MMS_E_ARGUMENT);
    bad = p.desc; ++bad.h.major;
    reject(bad, MMS_E_VERSION);
    bad = p.desc; bad.onGesture = nullptr;
    reject(bad, MMS_E_ARGUMENT);
    bad = p.desc; bad.gestures = 0;
    reject(bad, MMS_E_ARGUMENT);
    bad = p.desc; bad.sources = 0x80000000u;
    reject(bad, MMS_E_ARGUMENT);
    bad = p.desc; bad.sources = MMS_UI_GESTURE_SOURCE_PEN;
    reject(bad, MMS_E_UNSUPPORTED);
    bad = p.desc; bad.gestures |= MMS_UI_GESTURE_DOUBLE_TAP;
    reject(bad, MMS_E_UNSUPPORTED);
    Digitizer::paired = false;
    CHECK(api.queryCaps(api.context, region, &caps) == MMS_OK && caps.maxContacts == 1 && !(caps.gestures & navigation));
    reject(p.desc, MMS_E_UNSUPPORTED);
    Digitizer::paired = true;
    p.Bind();
    reject(p.desc, MMS_E_CONFLICT);
    UiClient alias{&s.f.registry, s.f.owner.id};
    alias.inputActive = alias.gestureAllowed = true;
    const auto other = s.input.GestureApi(alias);
    MmsHandle output = 99;
    CHECK(other.queryCaps(other.context, region, &caps) == MMS_E_NOT_FOUND);
    CHECK(other.bind(other.context, &p.desc, &output) == MMS_E_NOT_FOUND && output == 99);
    CHECK(other.unbind(other.context, p.binding) == MMS_E_NOT_FOUND);
    std::thread([&] {
        CHECK(api.queryCaps(api.context, region, &caps) == MMS_E_THREAD);
        CHECK(api.bind(api.context, &p.desc, &output) == MMS_E_THREAD && output == 99);
        CHECK(api.unbind(api.context, p.binding) == MMS_E_THREAD);
        CHECK(api.cancel(api.context, p.binding, 1) == MMS_E_THREAD);
    }).join();
    s.Send(down);
    CHECK(p.calls == 1 && p.last.phase == MMS_UI_GESTURE_BEGIN);
    CHECK(other.cancel(other.context, p.binding, p.last.sequenceId) == MMS_E_NOT_FOUND);
    CHECK(api.cancel(api.context, p.binding, p.last.sequenceId + 1) == MMS_E_STALE);
    CHECK(api.cancel(api.context, p.binding, p.last.sequenceId) == MMS_OK);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.terminals == 1);
    s.Send(up);
    CHECK(p.calls == 2 && !s.pointer.calls);
    s.Send(down);
    CHECK(api.unbind(api.context, p.binding) == MMS_OK);
    CHECK(p.terminals == 2 && p.last.phase == MMS_UI_GESTURE_CANCEL);
    CHECK(api.unbind(api.context, p.binding) == MMS_E_NOT_FOUND);
    s.Send(up);
    CHECK(p.calls == 4 && !s.input.Active());
}

void GestureRouting() {
    GesturePanel s(true);
    auto& p = s.owner;
    p.Bind();
    // The edit control covers this point and owns its own input.
    s.Send(down, 10, 10);
    s.Send(up, 10, 10);
    CHECK(!p.calls && !s.pass.calls && !s.pointer.calls);
    s.Send(down);
    CHECK(s.pass.calls == 1 && p.calls == 1 && p.last.phase == MMS_UI_GESTURE_BEGIN && s.input.Active());
    CHECK(p.last.geometryRevision == s.view.geometryRevision && p.last.target.element == s.f.panel);
    const double dip = 96.0 / s.view.targetDpi;
    CHECK(std::abs(p.last.centerDip.x - 170 * dip) < 1e-8 && std::abs(p.last.centerDip.y - 35 * dip) < 1e-8);
    s.Send(up);
    CHECK(p.last.phase == MMS_UI_GESTURE_END && p.last.gesture == MMS_UI_GESTURE_TAP && !s.input.Active());
    const auto old = p.last.sequenceId;
    s.Send(down);
    CHECK(s.api.cancel(s.api.context, p.binding, old) == MMS_E_STALE && s.input.Active());
    s.Send(move, 220);
    CHECK(p.last.phase == MMS_UI_GESTURE_UPDATE && p.last.gesture == MMS_UI_GESTURE_DRAG);
    CHECK(std::abs(p.last.translationDip.x - 50 * dip) < 1e-8);
    s.Send(up, -20);
    CHECK(p.last.phase == MMS_UI_GESTURE_END && p.last.gesture == MMS_UI_GESTURE_DRAG);
    CHECK(std::abs(p.last.translationDip.x + 190 * dip) < 1e-8);

    // The driver can reorder IDs. Both WM_POINTER messages carry the
    // same physical frame and must produce only one subscriber notification.
    s.Send(down);
    const auto first = p.contacts[0].contactId;
    const auto before = p.calls;
    s.Pair({down, 230, 35, secondId}, {still, 170, 35, firstId});
    CHECK(p.calls == before + 1 && p.last.contacts.count == 2 && !p.last.gesture && p.last.scale == 1);
    CHECK(p.contacts[0].contactId == first && p.contacts[1].contactId != first);
    const auto second = p.contacts[1].contactId;
    s.Pair({move, 290, 35, secondId}, {move, 170, 35, firstId});
    CHECK(p.calls == before + 2 && p.contacts[0].contactId == first && p.contacts[1].contactId == second);
    CHECK(p.last.gesture == (MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH));
    CHECK(std::abs(p.last.scale - 2) < 1e-8 && std::abs(p.last.translationDip.x - 30 * dip) < 1e-8);
    s.Pair({up, 170, 35, firstId}, {still, 290, 35, secondId});
    CHECK(p.calls == before + 3 && p.last.phase == MMS_UI_GESTURE_END && p.terminals == 3 && !s.input.Active());
    s.Pair({move, 295, 35, secondId});
    s.Pair({up, 295, 35, secondId});
    CHECK(p.calls == before + 3 && s.pass.calls == 3 && !s.pointer.calls);
    s.Pair({down, 170, 35, firstId}, {down, 230, 35, secondId});
    CHECK(p.calls == before + 4 && p.last.phase == MMS_UI_GESTURE_BEGIN && p.last.contacts.count == 2);
    s.Pair({up, 200, 35, firstId}, {up, 260, 35, secondId});
    CHECK(p.calls == before + 5 && p.last.phase == MMS_UI_GESTURE_END && p.last.gesture == MMS_UI_GESTURE_PAN);
    CHECK(p.terminals == 4 && s.pass.calls == 4 && !s.pointer.calls && !s.input.Active());
}

void GestureInterruptionChecks() {
    GesturePanel s;
    auto& p = s.owner;
    p.Bind();
    using Mode = GestureProbe::Mode;
    for (auto mode : {Mode::CancelUpdate, Mode::PassUpdate, Mode::FailUpdate, Mode::BadDisposition}) {
        const auto calls = p.calls;
        p.mode = mode;
        s.Send(down);
        s.Send(move, 220);
        CHECK(p.calls == calls + 3 && p.last.phase == MMS_UI_GESTURE_CANCEL && !s.input.Active());
        s.Send(up);
        CHECK(p.calls == calls + 3);
    }
    p.mode = Mode::FailEnd;
    s.Send(down);
    s.Send(up);
    CHECK(p.last.phase == MMS_UI_GESTURE_END && p.terminals == 5 && !s.input.Active());
    p.mode = Mode::Accept;
    SetFocus(s.root);
    s.Send(down);
    SetFocus(s.f.host);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.last.cancelReason == MMS_UI_CANCEL_FOCUS);
    s.Send(up);
    CHECK(p.terminals == 6 && !s.input.Active());
    SetFocus(s.root);
    s.Send(down);
    Digitizer::readable = false;
    s.Send(move, 190);
    Digitizer::readable = true;
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && !s.input.Active());
    s.Send(up);
    CHECK(p.terminals == 7 && !s.pointer.calls);
    s.Send(down);
    SendMessageW(s.root, 0x24cu, firstId, 0); // WM_POINTERCAPTURECHANGED
    CHECK(p.terminals == 8 && p.last.cancelReason == MMS_UI_CANCEL_CAPTURE);
    s.Pair({down, 180, 35, secondId});
    const auto next = p.last.sequenceId;
    s.Send(up);
    SendMessageW(s.root, 0x24cu, firstId, 0);
    CHECK(p.last.phase == MMS_UI_GESTURE_BEGIN && p.last.sequenceId == next && s.input.Active());
    s.Pair({up, 180, 35, secondId});
    CHECK(p.terminals == 9 && p.last.gesture == MMS_UI_GESTURE_TAP);
}

void GestureRetirement() {
    GesturePanel s;
    auto& p = s.owner;
    const auto& r = s.regions;
    p.Bind();
    s.Send(down);
    CHECK(r.updateRegion(r.context, p.desc.region, &s.area) == MMS_OK);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.last.cancelReason == MMS_UI_CANCEL_STALE);
    CHECK(s.api.unbind(s.api.context, p.binding) == MMS_E_NOT_FOUND);
    s.Send(up);
    p.Bind();
    s.Send(down);
    CHECK(r.unregisterRegion(r.context, p.desc.region) == MMS_OK);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.last.cancelReason == MMS_UI_CANCEL_RELEASE);
    CHECK(s.api.unbind(s.api.context, p.binding) == MMS_E_NOT_FOUND);
    s.Send(up);
    s.Register(p);
    p.Bind();
    s.Send(down);
    CHECK(r.invalidatePanelMapping(r.context, &s.view.target, s.view.geometryRevision) == MMS_OK);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.last.cancelReason == MMS_UI_CANCEL_STALE);
    s.Send(up);
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(s.api.queryCaps(s.api.context, p.desc.region, &caps) == MMS_E_STALE);
    CHECK(!s.input.Active() && p.terminals == 3 && !s.pointer.calls);
}

void GestureDestruction() {
    GesturePanel s;
    auto& p = s.owner;
    p.Bind();
    s.Send(down);
    CHECK(s.input.Active() && p.calls == 1);
    CHECK(DestroyWindow(s.root));
    CHECK(!IsWindow(s.root) && p.last.phase == MMS_UI_GESTURE_CANCEL);
    CHECK(!s.input.Active() && p.terminals == 1 && !s.pointer.calls);
    CHECK(s.api.unbind(s.api.context, p.binding) == MMS_E_NOT_FOUND);
}

void GesturePenInput() {
    GesturePanel s(false, touch | pen);
    auto& p = s.owner;
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(s.api.queryCaps(s.api.context, p.desc.region, &caps) == MMS_OK);
    constexpr uint32_t fields = MMS_UI_CONTACT_FIELD_PRESSURE | MMS_UI_CONTACT_FIELD_TILT;
    CHECK(caps.sources == (touch | pen) && (caps.fields & fields) == fields);
    p.desc.sources = touch | pen;
    p.desc.gestures = MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_DRAG;
    p.Bind();
    const auto sendPen = [&](uint32_t phase, LONG x) {
        Digitizer::Send(s.root, s.f.host, {phase, x, 35, firstId}, {}, pen);
    };
    sendPen(down, 170);
    const auto& sample = p.contacts[0];
    CHECK(p.last.phase == MMS_UI_GESTURE_BEGIN && p.last.source == pen && p.last.contacts.count == 1);
    CHECK(!sample.fields && sample.pressure == 0 && sample.tiltXDeg == 0 && sample.tiltYDeg == 0);
    sendPen(move, 210);
    CHECK(p.last.gesture == MMS_UI_GESTURE_DRAG && (sample.flags & MMS_UI_CONTACT_BARREL));
    CHECK(sample.fields == fields && sample.pressure == 0.375f && sample.tiltXDeg == -20 && sample.tiltYDeg == 15);
    sendPen(up, 220);
    CHECK(p.last.phase == MMS_UI_GESTURE_END && p.terminals == 1 && !s.input.Active());
    CHECK(sample.fields == MMS_UI_CONTACT_FIELD_PRESSURE && sample.pressure == 0);

    // Even on the same digitizer, a second source cannot replace or join
    // the first source. Both late releases must leave the panel idle.
    s.Send(down);
    CHECK(p.last.source == touch && s.input.Active());
    Digitizer::Send(s.root, s.f.host, {down, 200, 35, secondId}, {}, pen);
    CHECK(p.last.phase == MMS_UI_GESTURE_CANCEL && p.last.source == touch && !s.input.Active());
    Digitizer::Send(s.root, s.f.host, {up, 200, 35, secondId}, {}, pen);
    s.Send(up);
    CHECK(p.calls == 5 && p.terminals == 2 && !s.pointer.calls);
    s.Send(down);
    s.Send(up);
    CHECK(p.terminals == 3 && p.last.gesture == MMS_UI_GESTURE_TAP);
}

void GestureTouchpadInput() {
    GesturePanel s(false, touchpad);
    Digitizer::paired = false; // No multi-touch screen.
    auto& p = s.owner;
    MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
    CHECK(s.api.queryCaps(s.api.context, p.desc.region, &caps) == MMS_OK);
    CHECK(caps.sources == touchpad && caps.maxContacts == 2 && caps.gestures == padActions && !caps.fields);
    p.desc.sources = touchpad;
    for (const auto action : {MMS_UI_GESTURE_TAP, MMS_UI_GESTURE_DRAG, MMS_UI_GESTURE_ROTATE}) {
        p.desc.gestures = action;
        MmsHandle rejected{};
        CHECK(s.api.bind(s.api.context, &p.desc, &rejected) == MMS_E_UNSUPPORTED && !rejected);
    }
    p.desc.gestures = padActions;
    p.Bind();
    const POINT anchor{170, 35};
    const double dip = 96.0 / s.view.targetDpi;
    Digitizer::Pad(s.root, s.f.host, anchor, down);
    CHECK(s.input.Active() && p.calls == 1 && p.last.source == touchpad && p.last.contacts.count == 2);
    CHECK(std::abs(p.last.centerDip.x - anchor.x * dip) < 1e-8);
    Digitizer::Pad(s.root, s.f.host, anchor, move, {15, -8});
    CHECK(p.calls == 2 && p.last.gesture == MMS_UI_GESTURE_PAN && p.last.scale == 1);
    Digitizer::Pad(s.root, s.f.host, anchor, move, {30, -15});
    CHECK(p.calls == 3 && p.last.gesture == MMS_UI_GESTURE_PAN && p.last.scale == 1);
    CHECK(std::abs(p.last.centerDip.x - anchor.x * dip) < 1e-8 && std::abs(p.last.centerDip.y - anchor.y * dip) < 1e-8);
    CHECK(std::abs(p.last.translationDip.x - 30 * dip) < 1e-8 && std::abs(p.last.translationDip.y + 15 * dip) < 1e-8);
    Digitizer::Pad(s.root, s.f.host, anchor, up, {30, -15});
    CHECK(!s.input.Active() && p.last.phase == MMS_UI_GESTURE_END && p.terminals == 1 && !s.pointer.calls);
    // The resting finger's UPDATE may arrive before the other finger's DOWN
    // for the same frame. Both orders must start exactly one new sequence.
    Digitizer::Pad(s.root, s.f.host, anchor, down);
    Digitizer::Send(s.root, s.f.host, {up, 170, 35, firstId}, {move, 170, 35, secondId}, touchpad, {12, 0});
    CHECK(!s.input.Active() && p.terminals == 2 && p.last.phase == MMS_UI_GESTURE_END);
    for (WORD id = 101; id <= 108; ++id) {
        const auto before = p.calls;
        const Digitizer::Sample rest{move, 170, 35, secondId}, added{down, 170, 35, id};
        Digitizer::Send(s.root, s.f.host, id % 2 ? rest : added, id % 2 ? added : rest, touchpad);
        CHECK(s.input.Active() && p.last.phase == MMS_UI_GESTURE_BEGIN && p.calls == before + 1);
        Digitizer::Send(s.root, s.f.host, rest, {move, 170, 35, id}, touchpad, {5, 0});
        Digitizer::Send(s.root, s.f.host, rest, {up, 170, 35, id}, touchpad, {5, 0});
        CHECK(!s.input.Active() && p.last.phase == MMS_UI_GESTURE_END && p.calls == before + 3);
    }
    Digitizer::Send(s.root, s.f.host, {up, 170, 35, secondId}, {}, touchpad);
    Digitizer::paired = true;
}

void GestureExample(const char* package) {
    // Home is a plain key in this fixture. Do not inherit Ctrl or Alt from
    // the launching thread while comparing the reset image.
    struct KeyboardState {
        BYTE saved[256]{};
        KeyboardState() {
            BYTE plain[256]{};
            CHECK(GetKeyboardState(saved) && SetKeyboardState(plain));
        }
        ~KeyboardState() { SetKeyboardState(saved); }
    } keyboard;
    Digitizer::sources = touchpad;
    Digitizer::paired = false;
    Manager manager(fs::current_path() / "data", [](const auto& line) { std::printf("%s\n", line.c_str()); });
    manager.Load(fs::absolute(package));
    const auto loaded = manager.Status();
    CHECK(loaded.size() == 1 && loaded.front().stage == "started");
    auto& input = manager.Ui().Input();
    input.SetGestureSource({Digitizer::Sources, Digitizer::Read, Digitizer::Classify, Digitizer::Multitouch});
    input.SetPanelDispatcher([&](HWND h, HWND p, UINT m, WPARAM w, LPARAM l) {
        return input.Dispatch(h, m, w, l, true, p);
    });
    const HWND host = CreateWindowExW(0, L"STATIC", L"Gesture example test", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        0, 0, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(host);
    {
        NativeUi native(manager.Ui(), host, Log{});
        native.Refresh();
        native.Layout(0, 540, 360, true);
        // Startup may drain the plugin's first task while the outer window
        // is hidden. Showing the host does not send WM_SHOWWINDOW to root.
        manager.Drain();
        CHECK(!input.HasRegions());
        ShowWindow(host, SW_SHOWNA);
        SetActiveWindow(host);
        SetFocus(host);
        UiRegistry::SurfacePresentation panel{};
        CHECK(manager.Ui().ExistingSurface("org.example.gesture-panel.panel", panel));
        const HWND root = panel.window;
        CHECK(root && IsWindowVisible(root));
        const auto pixels = [&] {
            RECT rc{};
            CHECK(GetClientRect(root, &rc));
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), rc.right, -rc.bottom, 1, 32, BI_RGB};
            auto dc = CreateCompatibleDC(nullptr);
            void* bits{};
            auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!dc || !bitmap || !bits) throw std::runtime_error("gesture sample bitmap");
            auto old = SelectObject(dc, bitmap);
            SendMessageW(root, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
            GdiFlush();
            const auto* data = static_cast<const uint32_t*>(bits);
            std::vector<uint32_t> result(data, data + size_t(rc.right) * rc.bottom);
            SelectObject(dc, old);
            DeleteObject(bitmap);
            DeleteDC(dc);
            return result;
        };
        const auto drag = [&](int x) {
            RECT rc{};
            CHECK(GetClientRect(root, &rc) && rc.bottom > 60);
            const LONG y = (rc.bottom + 44) / 2;
            Digitizer::Send(root, host, {down, x, y, firstId});
            CHECK(input.Active());
            Digitizer::Send(root, host, {move, x + 30, y, firstId});
            CHECK(input.Active());
            Digitizer::Send(root, host, {up, x + 30, y, firstId});
            CHECK(!input.Active());
            manager.Drain();
            manager.Drain();
        };
        const POINT anchor{185, 90};
        const auto slideWithoutClick = [&] {
            CHECK(GetFocus() == host && !GetCapture() && input.HasRegions());
            const auto original = pixels();
            Digitizer::Pad(root, host, anchor, down);
            Digitizer::Pad(root, host, anchor, move, {30, 0});
            CHECK(input.Active() && pixels() != original && GetFocus() == host && !GetCapture());
            Digitizer::Pad(root, host, anchor, up, {30, 0});
            manager.Drain();
            manager.Drain();
            CHECK(!input.Active() && GetFocus() == host && !GetCapture());
            Digitizer::Pad(root, host, anchor, down);
            Digitizer::Pad(root, host, anchor, move, {-30, 0});
            Digitizer::Pad(root, host, anchor, up, {-30, 0});
            manager.Drain();
            manager.Drain();
            CHECK(!input.Active() && pixels() == original && GetFocus() == host && !GetCapture());
        };
        CHECK(RedrawWindow(root, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW));
        manager.Drain();
        slideWithoutClick();
        const auto mapping = [&] {
            const auto element = manager.Ui().elements.at("org.example.gesture-panel.panel").handle;
            MmsUiTargetRefV1 target{};
            MmsUiDirtyRectV1 bounds{};
            MmsUiGeometrySnapshotV1 view{};
            bool visible{}, menu{};
            CHECK(manager.Ui().Refresh().CatalogTarget(element, target, bounds, visible, menu, &view));
            CHECK(visible && !menu && view.geometryRevision);
            return view.geometryRevision;
        };
        // Start a second slide before the host can publish the first one.
        // Drain either after both lifts or in the middle of the second slide.
        for (const bool cancel : {false, true}) {
            const auto original = pixels();
            const auto revision = mapping();
            Digitizer::Pad(root, host, anchor, down);
            Digitizer::Pad(root, host, anchor, move, {30, 0});
            Digitizer::Pad(root, host, anchor, up, {30, 0});
            const auto first = pixels();
            CHECK(!input.Active() && first != original && mapping() == revision);
            Digitizer::Pad(root, host, anchor, down);
            CHECK(input.Active() && pixels() == first);
            Digitizer::Pad(root, host, anchor, move, {-30, 0});
            CHECK(input.Active() && pixels() == original);
            if (cancel) {
                manager.Drain();
                CHECK(input.Active() && mapping() == revision && pixels() == original);
                SendMessageW(root, WM_KEYDOWN, VK_ESCAPE, 0);
                CHECK(!input.Active() && pixels() == first);
            }
            Digitizer::Pad(root, host, anchor, up, {-30, 0});
            manager.Drain();
            CHECK(!input.Active() && GetFocus() == host && !GetCapture());
            CHECK(pixels() == (cancel ? first : original));
            if (cancel) {
                CHECK(mapping() != revision);
                Digitizer::Pad(root, host, anchor, down);
                Digitizer::Pad(root, host, anchor, move, {-30, 0});
                Digitizer::Pad(root, host, anchor, up, {-30, 0});
                manager.Drain();
                CHECK(!input.Active() && pixels() == original);
            }
        }
        // Exercise the hover path independently, before the next paint.
        ShowWindow(host, SW_HIDE);
        SendMessageW(root, WM_SETTINGCHANGE, 0, 0);
        manager.Drain();
        CHECK(!input.HasRegions());
        ShowWindow(host, SW_SHOWNA);
        SetActiveWindow(host);
        SetFocus(host);
        SendMessageW(root, WM_MOUSEMOVE, 0, MAKELPARAM(anchor.x, anchor.y));
        manager.Drain();
        slideWithoutClick();
        Digitizer::sources = touch | pen;
        Digitizer::paired = true;
        SendMessageW(root, WM_SETTINGCHANGE, 0, 0);
        manager.Drain();
        SetFocus(root);
        const auto initial = pixels();
        drag(170);
        CHECK(initial != pixels());
        const auto translated = pixels();
        SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
        manager.Drain();
        CHECK(initial == pixels());
        // Equal two-finger motion must produce exactly the same view as
        // a 30-pixel drag, with neither a zoom nor a lost final commit.
        Digitizer::Send(root, host, {down, 150, 90, firstId});
        Digitizer::Send(root, host, {still, 150, 90, firstId}, {down, 220, 90, secondId});
        Digitizer::Send(root, host, {move, 180, 90, firstId}, {move, 250, 90, secondId});
        CHECK(input.Active() && pixels() == translated);
        Digitizer::Send(root, host, {up, 180, 90, firstId}, {still, 250, 90, secondId});
        Digitizer::Send(root, host, {up, 250, 90, secondId});
        manager.Drain();
        manager.Drain();
        CHECK(!input.Active() && pixels() == translated);
        SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
        manager.Drain();
        CHECK(initial == pixels());
        POINT cursor{165, 100};
        CHECK(ClientToScreen(root, &cursor));
        SendMessageW(root, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(cursor.x, cursor.y));
        manager.Drain();
        CHECK(initial != pixels());
        SendMessageW(GetDlgItem(root, 3), BM_CLICK, 0, 0);
        manager.Drain();
        CHECK(initial == pixels());
        Digitizer::Send(root, host, {down, 150, 90, firstId}, {down, 220, 90, secondId});
        CHECK(input.Active());
        Digitizer::Send(root, host, {move, 130, 90, firstId}, {move, 240, 90, secondId});
        const auto pinched = pixels();
        CHECK(initial != pinched);
        SendMessageW(root, WM_KEYDOWN, VK_ESCAPE, 0);
        CHECK(!input.Active() && initial == pixels());
        Digitizer::Send(root, host, {up, 130, 90, firstId}, {up, 240, 90, secondId});
        CHECK(initial == pixels());
        // Retest the same DLL without a touchscreen. Compare with the
        // touchscreen results at the same translation and pinch anchor.
        const auto devices = [&](uint32_t sources) {
            Digitizer::sources = sources;
            Digitizer::paired = (sources & touch) != 0;
            SendMessageW(root, WM_DEVICECHANGE, 0, 0);
            manager.Drain();
        };
        devices(touchpad);
        Digitizer::Pad(root, host, anchor, down);
        Digitizer::Pad(root, host, anchor, move, {30, 0});
        CHECK(input.Active() && pixels() == translated);
        Digitizer::Pad(root, host, anchor, up, {30, 0});
        manager.Drain();
        manager.Drain();
        CHECK(!input.Active() && pixels() == translated);
        SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
        manager.Drain();
        CHECK(initial == pixels());
        devices(touchpad | pen);
        constexpr double zoom = 110.0 / 70.0;
        Digitizer::Pad(root, host, anchor, down);
        Digitizer::Pad(root, host, anchor, move, {}, zoom);
        CHECK(input.Active() && pixels() == pinched);
        SendMessageW(root, WM_KEYDOWN, VK_ESCAPE, 0);
        Digitizer::Pad(root, host, anchor, up, {}, zoom);
        CHECK(!input.Active() && initial == pixels());
        Digitizer::Send(root, host, {down, 170, 90, firstId}, {}, pen);
        Digitizer::Send(root, host, {move, 200, 90, firstId}, {}, pen);
        CHECK(input.Active() && pixels() == translated);
        Digitizer::Send(root, host, {up, 200, 90, firstId}, {}, pen);
        manager.Drain();
        CHECK(!input.Active() && pixels() == translated);
        SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
        manager.Drain();
        devices(touch | pen);
        CHECK(initial == pixels());
        native.Layout(0, 460, 280, true);
        manager.Drain();
        drag(130);
        SendMessageW(root, WM_KEYDOWN, VK_HOME, 0);
        manager.Drain();
        manager.Drain();
        drag(120);
        CHECK(manager.Stop());
        CHECK(!IsWindow(root) && !input.Active() && !input.HasRegions());
    }
    CHECK(!GetModuleHandleW(L"gesture_panel.dll"));
    CHECK(DestroyWindow(host));
}

void PanelGestureReplay(const char* package) {
    const auto before = checks;
    BOOL interactive = TRUE;
    const auto desktop = GetThreadDesktop(GetCurrentThreadId());
    if (!desktop || !GetUserObjectInformationW(desktop, UOI_IO, &interactive, sizeof(interactive), nullptr) ||
        interactive) {
        std::fprintf(stderr, "Gesture replay requires the private desktop runner.\n");
        CHECK(false);
        return;
    }
    const auto run = [](const char* name, auto check) {
        std::fprintf(stderr, "PANEL replay: %s\n", name);
        std::fflush(stderr);
        check();
    };
    run("contracts", GestureContracts);
    run("routing", GestureRouting);
    run("interruption", GestureInterruptionChecks);
    run("retirement", GestureRetirement);
    run("destruction", GestureDestruction);
    run("pen", GesturePenInput);
    run("touchpad", GestureTouchpadInput);
    run("DLL", [&] { GestureExample(package); });
    std::printf("PANEL gesture replay: %u checks\n", checks - before);
}
} // namespace
