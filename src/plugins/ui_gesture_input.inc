// Included in UiInputRouter::Impl. One live sequence per UI thread. A panel
// that opts in owns its contact stream until the final physical release.
    static constexpr uint32_t singleActions = MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_LONG_PRESS | MMS_UI_GESTURE_DRAG;
    static constexpr uint32_t pairActions = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_ROTATE;
    static constexpr uint32_t padActions = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH;
    static constexpr uint32_t direct = MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_PEN;
    static constexpr uint32_t sources = direct | MMS_UI_GESTURE_SOURCE_TOUCHPAD;
    mms_gesture::WindowsSource gestureSource{mms_gesture::windowsInputSources, nullptr,
                                            mms_gesture::windowsPointerSource, mms_gesture::windowsMultitouch};
    mms_gesture::TouchpadContext padContext;
    // A single UP frame can lift both contacts. Consume its sibling message
    // even if the physical stream has already retired.
    struct PadRelease {
        HWND root{};
        HANDLE device{};
        UINT32 frame{}, sibling{};
    } padRelease;

    struct PanelStream {
        HWND host{};
        MmsHandle overlay{};
        uint64_t instance{};
        size_t bindings{};
        // Track the physical messages independently of the logical gesture.
        // Even a rejected third contact or a late UP must not become a click.
        std::bitset<65536> held;
        bool seen{};
        UINT32 frame{};
        MmsUiGeometryPointV1 padUnits{};
        uint32_t source{};
        HANDLE device{};

        bool duplicate(const mms_gesture::WindowsFrame& sample) const noexcept {
            return seen && frame == sample.frameId && source == sample.source && device == sample.device;
        }
        void remember(const mms_gesture::WindowsFrame& sample) noexcept {
            seen = true;
            frame = sample.frameId;
            device = sample.device;
        }
        bool startsNewPadGesture(const mms_gesture::WindowsFrame& sample) const noexcept {
            if (sample.source != MMS_UI_GESTURE_SOURCE_TOUCHPAD || !sample.count || sample.count > 2) return false;
            uint32_t added = 0;
            for (uint32_t i = 0; i < sample.count; ++i) {
                if (sample.contacts[i].phase == MMS_UI_CONTACT_UP) return false;
                added += sample.contacts[i].phase == MMS_UI_CONTACT_DOWN;
            }
            return added == sample.count || (added && held.count() == 1 && device == sample.device);
        }
    };
    std::map<HWND, PanelStream> streams;

    enum class Destination { panel, hud, viewport, timeline, curve };
    struct GestureSequence {
        HWND root{};
        HANDLE device{};
        MmsHandle binding{};
        UiClient* owner{};
        MmsUiGestureBindingV1 desc{};
        MmsUiGestureEventV1 event{};
        MmsUiContactV1 contacts[2]{};
        mms_gesture::Recognizer recognizer;
        uint32_t pending{};
        bool notifying{};
        Destination target{};
        HudSurface surface{};
        MmsUiHudEventV1 hud{};
    } gesture;

    static uint64_t GestureTime() noexcept {
        using namespace std::chrono;
        return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
    }
    static uint64_t NextSequence() noexcept {
        static std::atomic<uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }
    MmsResult GestureAccess(UiClient& client) const noexcept {
        if (auto r = Check(client)) return r;
        if (!client.gestureAllowed) return MMS_E_UNSUPPORTED;
        return client.inputActive ? MMS_OK : MMS_E_NOT_READY;
    }
    MmsUiGestureCapsV1 DeviceCaps(uint32_t devices) const {
        const bool pair = (devices & MMS_UI_GESTURE_SOURCE_TOUCH) && gestureSource.multitouch();
        const bool pad = (devices & MMS_UI_GESTURE_SOURCE_TOUCHPAD) != 0;
        const uint32_t actions = (devices & direct ? singleActions : 0u) | (pair ? pairActions : 0u) |
            (pad ? (gestureSource.read ? padActions : mms_gesture::WindowsTouchpad::actions()) : 0u);
        const uint32_t fields = devices & direct ? MMS_UI_CONTACT_FIELD_PRESSURE |
            ((devices & MMS_UI_GESTURE_SOURCE_PEN) ? MMS_UI_CONTACT_FIELD_TILT : 0u) : 0u;
        return {Header<MmsUiGestureCapsV1>(), devices, actions, fields,
                pair || pad ? 2u : devices ? 1u : 0u, uint32_t(maxRegionsPerClient), 0};
    }
    bool CanBind(uint32_t devices, uint32_t actions, const MmsUiGestureCapsV1& caps) const {
        return !(devices & ~caps.sources) && !(actions & ~DeviceCaps(devices).gestures);
    }
    static bool Accepts(uint32_t devices, uint32_t actions, uint32_t source) noexcept {
        return (devices & source) && (source != MMS_UI_GESTURE_SOURCE_TOUCHPAD || (actions & padActions));
    }
    MmsResult GestureCaps(UiClient& client, MmsHandle id, MmsUiGestureCapsV1* out) {
        if (auto r = GestureAccess(client)) return r;
        if (!id || !out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
        if (!Valid(out)) return MMS_E_VERSION;
        auto it = regions.find(id);
        if (it == regions.end() || it->second.owner != &client) return MMS_E_NOT_FOUND;
        const auto& region = it->second;
        if (region.panel.id.empty() || IsCanvasRegion(id)) return MMS_E_UNSUPPORTED;
        if (!region.panel.root || !GeometryCurrent(region)) return MMS_E_STALE;
        auto devices = gestureSource.sources() & sources;
        if ((devices & MMS_UI_GESTURE_SOURCE_TOUCHPAD) && !gestureSource.read &&
            !UiInputRouter::EnableTouchpad(region.panel.root)) devices &= ~MMS_UI_GESTURE_SOURCE_TOUCHPAD;
        if (!devices) return MMS_E_UNSUPPORTED;
        *out = DeviceCaps(devices);
        return MMS_OK;
    }
    MmsResult BindGesture(UiClient& client, const MmsUiGestureBindingV1* d, MmsHandle* out) {
        if (auto r = GestureAccess(client)) return r;
        if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
        if (!d || !out || d->h.size < sizeof(*d)) return MMS_E_ARGUMENT;
        if (!Valid(d)) return MMS_E_VERSION;
        if (!d->onGesture || !d->sources || !d->gestures || (d->sources & ~sources) ||
            (d->gestures & ~(singleActions | pairActions | MMS_UI_GESTURE_DOUBLE_TAP))) return MMS_E_ARGUMENT;
        MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
        if (auto r = GestureCaps(client, d->region, &caps)) return r;
        if (!CanBind(d->sources, d->gestures, caps)) return MMS_E_UNSUPPORTED;
        auto& region = regions.at(d->region);
        if (region.binding) return MMS_E_CONFLICT;
        MmsHandle binding{};
        if (auto r = registry.Catalog().ReservePresentationHandle(binding)) return r;
        auto& stream = streams[region.panel.root];
        stream.host = region.panel.host;
        stream.instance = region.panel.instance;
        ++stream.bindings;
        region.gesture = *d;
        region.binding = *out = binding;
        runtime_log::Trace("GESTURE panel=%s bound sources=%u actions=%u", client.id.c_str(), d->sources, d->gestures);
        return MMS_OK;
    }
    void DropBinding(Region& region, uint32_t reason) noexcept {
        if (!region.binding) return;
        if (region.binding == gesture.binding) CancelGesture(reason);
        if (!region.binding) return; // Destroyed by the cancellation callback.
        const auto it = streams.find(region.panel.root);
        if (it != streams.end() && !--it->second.bindings && it->second.held.none()) streams.erase(it);
        region.binding = 0;
        region.gesture = {};
    }
    MmsResult ReleaseGesture(UiClient& client, MmsHandle binding, uint64_t seq, bool unbind) {
        if (auto r = GestureAccess(client)) return r;
        if (!binding || (!unbind && !seq)) return MMS_E_ARGUMENT;
        const auto it = std::find_if(regions.begin(), regions.end(), [&](const auto& item) {
            return item.second.binding == binding && item.second.owner == &client;
        });
        if (it == regions.end()) return MMS_E_NOT_FOUND;
        if (unbind) {
            if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
            DropBinding(it->second, MMS_UI_CANCEL_RELEASE);
        } else {
            if (gesture.binding != binding || gesture.event.sequenceId != seq) return MMS_E_STALE;
            if (completing || ((busy || registry.InCallback()) && !(gesture.notifying && registry.DirectCallback() &&
                (gesture.event.phase == MMS_UI_GESTURE_BEGIN || gesture.event.phase == MMS_UI_GESTURE_UPDATE))))
                return MMS_E_BUSY;
            CancelGesture(MMS_UI_CANCEL_RELEASE);
        }
        return MMS_OK;
    }

    struct GestureCallback {
        GestureSequence& state;
        uint32_t disposition = MMS_UI_INPUT_PASS;
        static MmsResult Invoke(void* p) {
            auto& call = *static_cast<GestureCallback*>(p);
            const auto& d = call.state.desc;
            return d.onGesture(d.user, &call.state.event, &call.disposition);
        }
    };
    MmsResult NotifyGesture(uint32_t& disposition) noexcept {
        if (gesture.target != Destination::panel)
            return NotifySurfaceGesture(disposition);
        GestureCallback call{gesture};
        gesture.notifying = true;
        const auto result = registry.WithReadOnlyCallback(GestureCallback::Invoke, &call);
        gesture.notifying = false;
        disposition = call.disposition;
        return result ? result : disposition > MMS_UI_INPUT_HANDLED ? MMS_E_ARGUMENT : MMS_OK;
    }
    void FinishGesture(uint32_t reason) noexcept {
        if (gesture.event.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
            const auto& e = gesture.event;
            runtime_log::Trace("GESTURE pad end target=%s action=%u updates=%llu cancel=%u",
                gesture.target == Destination::panel ? "panel" : gesture.target == Destination::viewport ?
                "viewport" : gesture.target == Destination::timeline ? "timeline" :
                gesture.target == Destination::curve ? "curve" : "hud",
                e.gesture, static_cast<unsigned long long>(e.frameIndex), reason);
        }
        padContext.reset();
        if (reason && (!gesture.owner || (gesture.owner->inputActive && !gesture.owner->stopping))) {
            auto& e = gesture.event;
            ++e.frameIndex;
            e.timeUs = GestureTime();
            e.phase = MMS_UI_GESTURE_CANCEL;
            e.cancelReason = reason;
            for (size_t i = 0; i < e.contacts.count; ++i) gesture.contacts[i].phase = MMS_UI_CONTACT_CANCEL;
            uint32_t ignored{};
            NotifyGesture(ignored);
        }
        gesture = {};
    }
    void CancelGesture(uint32_t reason) noexcept {
        if (!gesture.binding) return;
        if (!gesture.pending) gesture.pending = reason;
        if (busy || registry.InCallback()) {
            if (!busy) registry.RequestPresentation();
            return;
        }
        busy = true;
        FinishGesture(gesture.pending);
        EndDispatch();
    }
    bool GestureCurrent() const {
        if (gesture.target != Destination::panel) return SurfaceCurrent();
        const auto it = regions.find(gesture.event.region);
        return it != regions.end() && it->second.binding == gesture.binding &&
               it->second.panel.root == gesture.root && Current(it->second);
    }
    void ValidateGesture() noexcept {
        if (gesture.binding && (gesture.pending || !GestureCurrent())) CancelGesture(MMS_UI_CANCEL_STALE);
    }
    static uint32_t GestureInterruption(UINT message, WPARAM wp, LPARAM lp) noexcept {
        switch (message) {
        case WM_SIZE: case WM_DPICHANGED: return MMS_UI_CANCEL_STALE;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK:
        case WM_COMMAND:
            if (ui::IsRefreshingReadout() && (HIWORD(wp) == EN_CHANGE || HIWORD(wp) == EN_UPDATE))
                return 0;
            return MMS_UI_CANCEL_HOST;
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: return MMS_UI_CANCEL_HOST;
        default: return CancelReason(message, wp, lp);
        }
    }

    static bool GesturePoint(const Region& region, MmsUiContactV1& contact) noexcept {
        const auto& g = region.geometry;
        const auto& px = contact.clientPx;
        const auto& d = region.desc;
        const auto scale = 96.0 / g.targetDpi;
        contact.localDip = {(px.x - g.originPx.x) * scale, (px.y - g.originPx.y) * scale};
        if (contact.phase != MMS_UI_CONTACT_DOWN) return true;
        // Capture may continue outside a panel. Every new contact must hit
        // its original, visible content and avoid all native child windows.
        const auto& local = contact.localDip;
        if (!(local.x >= d.x && local.x < d.x + d.width && local.y >= d.y && local.y < d.y + d.height))
            return false;
        POINT pt{LONG(px.x), LONG(px.y)};
        SetLastError(ERROR_SUCCESS);
        if (!MapWindowPoints(region.panel.host, region.panel.root, &pt, 1) && GetLastError()) return false;
        return PanelPoint(region.panel.root, region.panel.host, pt);
    }
    bool SendGesture(const Region& region, mms_gesture::WindowsFrame frame, uint32_t phase) noexcept {
        // Work on a copy until the entire frame and its transform are valid.
        // A rejected frame must leave CANCEL pointing at the last good sample.
        const bool begin = phase == MMS_UI_GESTURE_BEGIN;
        if (!begin && frame.count == 2 && frame.contacts[1].contactId == gesture.contacts[0].contactId)
            std::swap(frame.contacts[0], frame.contacts[1]);
        bool valid = true;
        for (uint32_t i = 0; i < frame.count; ++i) valid &= GesturePoint(region, frame.contacts[i]);
        if (begin) {
            if (!valid) return false;
            gesture.root = region.panel.root;
            gesture.device = frame.device;
            gesture.binding = region.binding;
            gesture.owner = region.owner;
            gesture.desc = region.gesture;
            auto& event = gesture.event;
            event.h = Header<MmsUiGestureEventV1>();
            event.region = region.gesture.region;
            event.target = region.desc.target;
            event.geometryRevision = region.desc.geometryRevision;
            event.sequenceId = NextSequence();
            event.source = frame.source;
        }
        return ProcessGesture(frame, phase, valid);
    }
    bool ProcessGesture(mms_gesture::WindowsFrame& frame, uint32_t phase, bool valid) noexcept {
        const bool begin = phase == MMS_UI_GESTURE_BEGIN;
        auto event = gesture.event;
        event.phase = phase;
        if (!begin) ++event.frameIndex;
        event.timeUs = GestureTime();
        event.contacts = {frame.contacts, frame.count, sizeof(MmsUiContactV1), 1};
        constexpr double slopDip = 6.0;
        constexpr uint64_t longPressUs = 500000;
        MmsUiGeometryPointV1 padDip{};
        if (frame.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
            const auto dpi = gesture.target == Destination::panel ?
                regions.at(event.region).geometry.targetDpi : gesture.surface.dpi;
            if (!dpi) valid = false;
            else padDip = {frame.padTranslationPx.x * 96.0 / dpi, frame.padTranslationPx.y * 96.0 / dpi};
        }
        if (!valid || !gesture.recognizer.update(event, gesture.desc.gestures, slopDip, longPressUs,
                                                 padDip, frame.padScale)) {
            if (begin) gesture = {};
            else FinishGesture(MMS_UI_CANCEL_RELEASE);
            return !begin;
        }
        std::copy_n(frame.contacts, frame.count, gesture.contacts);
        event.contacts.data = gesture.contacts;
        gesture.event = event;
        uint32_t disposition{};
        const auto result = NotifyGesture(disposition);
        if (phase == MMS_UI_GESTURE_END) {
            FinishGesture(0);
        } else if (begin && (result || disposition != MMS_UI_INPUT_HANDLED)) {
            const bool stop = result || gesture.pending;
            gesture = {};
            return stop;
        } else if (gesture.pending || result || disposition != MMS_UI_INPUT_HANDLED || !GestureCurrent()) {
            FinishGesture(gesture.pending ? gesture.pending : result ? MMS_UI_CANCEL_ERROR :
                          disposition != MMS_UI_INPUT_HANDLED ? MMS_UI_CANCEL_RELEASE : MMS_UI_CANCEL_STALE);
        }
        return true;
    }

    void RouteGesture(HWND root, const mms_gesture::WindowsFrame& frame, bool first) {
        if (gesture.binding) {
            if (gesture.device != frame.device || frame.source != gesture.event.source) {
                FinishGesture(MMS_UI_CANCEL_HOST);
                return;
            }
            if (gesture.pending || !GestureCurrent()) {
                FinishGesture(gesture.pending ? gesture.pending : MMS_UI_CANCEL_STALE);
                return;
            }
            bool end = false;
            for (uint32_t i = 0; i < frame.count; ++i) end |= frame.contacts[i].phase == MMS_UI_CONTACT_UP;
            const auto phase = end ? MMS_UI_GESTURE_END : MMS_UI_GESTURE_UPDATE;
            if (gesture.target == Destination::panel)
                SendGesture(regions.find(gesture.event.region)->second, frame, phase);
            else ContinueSurface(frame, phase);
            return;
        }
        if (!first) return;
        for (const auto& [id, region] : regions) {
            if (!region.binding || region.panel.root != root ||
                !Accepts(region.gesture.sources, region.gesture.gestures, frame.source) ||
                !Current(region)) continue;
            if (SendGesture(region, frame, MMS_UI_GESTURE_BEGIN)) return;
        }
    }

    bool GestureMessage(HWND host, HWND root, UINT msg, WPARAM wp, bool allowed,
                        MmsHandle overlay = 0, bool curve = false) {
        const bool surface = host == root;
        auto it = streams.find(root);
        const auto id = GET_POINTERID_WPARAM(wp);
        if (!id) return false;
        mms_gesture::WindowsFrame frame{};
        POINTER_TOUCH_INFO samples[2]{};
        bool sampled = false, valid = false;
        const auto read = [&] {
            if (!sampled) {
                sampled = true;
                const auto* anchor = gesture.binding && gesture.root == root &&
                    gesture.event.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD ? &gesture.contacts[0].clientPx : nullptr;
                valid = gestureSource.read ? gestureSource.read(root, host, wp, frame) :
                    mms_gesture::readWindowsFrame(root, host, wp, frame, samples, gestureSource.readTouchpad,
                                                 anchor, gestureSource.readCursor);
            }
            return valid;
        };
        if (msg == WM_POINTERUP && padRelease.root == root && padRelease.sibling == id) {
            const auto release = padRelease;
            padRelease = {};
            if (gestureSource.classify(wp) == MMS_UI_GESTURE_SOURCE_TOUCHPAD && read() &&
                release.device == frame.device && release.frame == frame.frameId) return true;
        }
        bool down = msg == WM_POINTERDOWN;
        auto source = down ? gestureSource.classify(wp) : 0u;
        const bool interrupted = msg == WM_POINTERCAPTURECHANGED || IS_POINTER_CANCELED_WPARAM(wp);
        if (!interrupted && !gesture.binding && it != streams.end() && it->second.host == host &&
            it->second.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD && it->second.held.any() &&
            (source == MMS_UI_GESTURE_SOURCE_TOUCHPAD || (msg == WM_POINTERUPDATE && it->second.held.test(id))) &&
            read() && frame.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
            // One finger can linger after the previous pair ended. The next
            // frame can be delivered through either the new finger's DOWN or
            // the resting finger's UPDATE. A move alone cannot restart a pan.
            auto& old = it->second;
            if (old.duplicate(frame)) return true;
            if (old.startsNewPadGesture(frame)) {
                down = true;
                source = frame.source;
                old.held.reset();
                if (surface || !old.bindings) {
                    streams.erase(it);
                    it = streams.end();
                }
            }
        }
        if (surface && it == streams.end() && down) {
            if (!source || !read() ||
                !frame.count || frame.count > 2 || !SurfaceCandidate(root, overlay, frame, curve)) {
                if (source == MMS_UI_GESTURE_SOURCE_TOUCHPAD)
                    runtime_log::Trace("GESTURE pad surface rejected sampled=%d contacts=%u", int(valid), frame.count);
                return false;
            }
            try { it = streams.try_emplace(root).first; } catch (...) { return false; }
            it->second.host = host;
            it->second.overlay = overlay;
        }
        if (it == streams.end() || it->second.host != host) return false;
        auto& stream = it->second;
        // Decide ownership on DOWN. Never steal the tail of a system-owned
        // contact or cancel a newer gesture on a stale capture notification.
        if (down) {
            if (!source) return false;
            if (!surface && stream.held.none() && std::none_of(regions.begin(), regions.end(), [&](const auto& entry) {
                const auto& r = entry.second;
                return r.panel.root == root && r.binding &&
                    Accepts(r.gesture.sources, r.gesture.gestures, source) && Current(r);
            })) return false;
        } else if (!stream.held.test(id)) return false;
        const bool first = down && stream.held.none();
        if (first) {
            // Even a blocked BEGIN has a physical tail to drain.
            stream.source = source;
            stream.seen = false;
        }
        if (down) stream.held.set(id);
        if (msg == WM_POINTERUP || interrupted) stream.held.reset(id);
        // A touchpad supplies the entire pair in one frame. The message
        // triggering the next frame may refer to either finger, even when
        // the other DOWN or UP wasn't delivered separately.
        const bool pad = stream.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD;
        if (pad && interrupted) {
            // Capture loss can be the last notification for the whole pair.
            stream.held.reset();
            stream.seen = false;
        } else if (pad) {
            if (first) padRelease = {};
            if (read() && frame.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD && frame.count <= 2) {
                for (uint32_t i = 0; i < frame.count; ++i) {
                    auto& c = frame.contacts[i];
                    if (c.contactId >= stream.held.size()) continue;
                    // The first frame delivered for a pair may include one
                    // already resting finger. Start both at this sample, for
                    // NInput and the host recognizer alike.
                    if (first && frame.count == 2 &&
                        (c.phase == MMS_UI_CONTACT_MOVE || c.phase == MMS_UI_CONTACT_STATIONARY)) {
                        c.phase = MMS_UI_CONTACT_DOWN;
                        auto& flags = samples[i].pointerInfo.pointerFlags;
                        flags = (flags & ~POINTER_FLAG_UPDATE) | POINTER_FLAG_NEW | POINTER_FLAG_DOWN;
                    }
                    if (c.phase == MMS_UI_CONTACT_DOWN) stream.held.set(c.contactId);
                    if (c.phase == MMS_UI_CONTACT_UP) {
                        stream.held.reset(c.contactId);
                        if (c.contactId != id) padRelease = {root, frame.device, frame.frameId, UINT32(c.contactId)};
                    }
                }
            }
        }
        if (!surface && !stream.bindings) {
            if (stream.held.none()) streams.erase(it);
            return true;
        }
        // Release the physical stream independently of logical cancellation.
        struct Drain {
            Impl& router;
            HWND key;
            ~Drain() {
                if (!key) return;
                const auto found = router.streams.find(key);
                if (found != router.streams.end() && found->second.held.none()) router.streams.erase(found);
            }
        } drain{*this, surface ? root : nullptr};
        if (pad && !interrupted && valid && frame.source == stream.source) {
            if (stream.duplicate(frame)) return true;
            stream.remember(frame);
        }
        // A different panel may still be draining an earlier cancellation.
        // Its physical tail must not affect the active owner.
        if (gesture.binding && gesture.root != root) return true;
        if (!first && !gesture.binding) return true;
        if (interrupted || !allowed || busy || completing || registry.InCallback() ||
            last.region || draft.owner || GetCapture()) {
            if (pad && first) runtime_log::Trace("GESTURE pad blocked allowed=%d busy=%d capture=%d",
                int(allowed), int(busy || completing || registry.InCallback()), int(GetCapture() != nullptr));
            if (gesture.root == root) CancelGesture(interrupted ? MMS_UI_CANCEL_CAPTURE : MMS_UI_CANCEL_HOST);
            return true;
        }
        if (!read() || !frame.count || frame.count > 2) {
            if (gesture.root == root) CancelGesture(MMS_UI_CANCEL_ERROR);
            return true;
        }
        if (!pad) {
            if (stream.duplicate(frame)) return true;
            stream.remember(frame);
        }
        // A separate WM_POINTER can describe each sibling of a single frame.
        // Feed the native recognizer only once, after the stream filter.
        if (frame.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD && !gestureSource.read) {
            if (first) padContext.reset();
            auto& delta = frame.padTranslationPx;
            POINT origin{};
            const auto history = gestureSource.readTouchpad ? gestureSource.readTouchpadHistory :
                mms_gesture::WindowsTouchpad::api().history;
            if ((first && !mms_gesture::windows_detail::clientMapping(host, origin, stream.padUnits)) ||
                !padContext.update(samples, frame.count, delta.x, delta.y, frame.padScale, id, first ? nullptr : history)) {
                runtime_log::Trace("GESTURE pad recognition failed first=%d contacts=%u", int(first), frame.count);
                if (!first) CancelGesture(MMS_UI_CANCEL_ERROR);
                else { stream.held.reset(); stream.seen = false; }
                return !first;
            }
            delta.x *= stream.padUnits.x;
            delta.y *= stream.padUnits.y;
        }
        // A callback can detach the panel and erase the stream. Do not use
        // the iterator or its storage beyond this point.
        busy = true;
        if (surface && first) BeginSurface(root, overlay, frame, curve);
        else RouteGesture(root, frame, first);
        if (first && pad) runtime_log::Trace("GESTURE pad begin surface=%d contacts=%u accepted=%d",
            int(surface), frame.count, int(gesture.binding != 0));
        if (!gesture.binding) padContext.reset();
        EndDispatch();
        return true;
    }
