#include "plot.hpp"
#include <mms/cpp/ui.hpp>
#include <mms/localization.h>
#include <windowsx.h>

using mms::sdk::Header;
using mms::sdk::Text;
namespace {
using namespace sample;
constexpr char elementId[] = "org.example.gesture-panel.panel";
constexpr char surfaceId[] = "org.example.gesture-panel.surface";
constexpr wchar_t windowClass[] = L"MMS.GesturePanel";
constexpr UINT_PTR retryTimer = 1;
enum { ZoomOut = 1, ZoomIn, Fit };

struct Labels {
    const char* tab;
    const wchar_t *canvas, *reset, *mouse, *touch;
};
constexpr Labels english{"Curve demo", L"Sample curve", L"Fit", L"Drag to pan   Wheel to zoom   Home to fit", L"Two fingers to pan   Pinch or wheel to zoom"};
constexpr Labels chinese{"曲线示例", L"示例曲线", L"适应", L"拖动平移   滚轮缩放   Home 适应窗口", L"双指滑动平移   捏合或滚轮缩放"};
constexpr Labels japanese{"曲線サンプル", L"曲線サンプル", L"全体", L"ドラッグで移動   ホイールで拡大縮小   Home で全体表示", L"2 本指で移動   ピンチまたはホイールで拡大縮小"};

template<class T> MmsResult Query(const MmsHostV1& host, const char* name, T& table) {
    T candidate{};
    if (auto r = host.queryService(host.context, Text(name), 1, 0, sizeof(T), &candidate)) return r;
    if (candidate.h.size != sizeof(T) || candidate.h.major != 1 || candidate.h.minor) return MMS_E_VERSION;
    table = candidate;
    return MMS_OK;
}

struct Panel {
    MmsHostV1 host;
    mms::sdk::RegistrationBundle registrations;
    mms::sdk::RegistrationRef element;
    MmsUiGeometryApiV1 geometry{};
    MmsUiInputApiV1 input{};
    MmsUiGestureApiV1 gestures{};
    MmsUiStyleApiV1 style{};
    MmsLocalizationApiV1 localization{};
    MmsUiTargetRefV1 target{};
    MmsHandle region{}, binding{}, task{};
    uint64_t revision{};
    HINSTANCE module{};
    HWND window{}, buttons[3]{};
    HFONT font{};
    UINT fontDpi{};
    const Labels* labels = &english;
    Plot plot;
    View current, preview, origin, beforeGesture;
    Point anchor{};
    bool dragging{}, pair{}, pending{}, stopping{}, pinch{}, refreshDevices{}, focusAfterClick{};
    bool waitingForShow{true};
    ULONGLONG nextHoverRetry{};
    unsigned retries{};

    explicit Panel(const MmsHostV1& h, const mms::sdk::UiServices& ui) : host(h), registrations(ui) {}
    MmsUiElementV1 descriptor(const Labels& strings) const noexcept {
        MmsUiElementV1 e{Header<MmsUiElementV1>()};
        e.id = Text(elementId);
        e.ownerPlugin = Text("org.example.gesture-panel");
        e.parentId = Text("mms.workspace.tabs.extensions");
        e.label = Text(strings.tab);
        e.surfaceId = Text(surfaceId);
        e.kind = MMS_UI_PANEL;
        e.capabilities = MMS_UI_HIDE | MMS_UI_RESIZE | MMS_UI_DOCK;
        return e;
    }
    const Labels* language() const noexcept {
        char code[32]{};
        uint32_t bytes{};
        if (localization.getCurrentLanguage &&
            !localization.getCurrentLanguage(localization.context, code, sizeof(code), &bytes)) {
            if (code[0] == 'z' && code[1] == 'h') return &chinese;
            if (code[0] == 'j' && code[1] == 'a') return &japanese;
        }
        return &english;
    }
    void repaint() const noexcept { if (window) InvalidateRect(window, nullptr, FALSE); }
    void discard() noexcept {
        dragging = pending = focusAfterClick = false;
        preview = current;
        repaint();
    }
    void queue() noexcept {
        if (task || stopping) return;
        const auto result = host.enqueueUi(host.context, [](void* raw) {
            auto& p = *static_cast<Panel*>(raw);
            p.task = 0;
            if (!p.stopping) p.sync();
        }, [](void* raw) { static_cast<Panel*>(raw)->task = 0; }, this, &task);
        if (result && !stopping) retry();
    }
    void finish() noexcept {
        dragging = false;
        pending = preview.zoom != current.zoom || preview.pan.x != current.pan.x || preview.pan.y != current.pan.y;
        repaint();
        queue();
    }
    static MmsResult MMS_CALL pointer(void* raw, const MmsUiPointerEventV1* e, uint32_t* disposition) {
        auto& p = *static_cast<Panel*>(raw);
        *disposition = MMS_UI_INPUT_HANDLED;
        if (e->kind == MMS_UI_POINTER_CANCEL) { p.discard(); return MMS_OK; }
        if (e->kind == MMS_UI_POINTER_DOWN) {
            if (p.pending || p.dragging || p.stopping) return MMS_OK;
            if (auto r = p.input.capturePointer(p.input.context, e->region)) return r;
            p.dragging = true;
            p.origin = p.current;
            p.anchor = e->localDip;
        } else if (p.dragging) {
            const Point delta{e->localDip.x - p.anchor.x, e->localDip.y - p.anchor.y};
            p.preview = p.plot.transform(p.origin, p.anchor, delta, 1);
            if (e->kind == MMS_UI_POINTER_UP) { p.focusAfterClick = true; p.finish(); }
            else p.repaint();
        }
        return MMS_OK;
    }
    static MmsResult MMS_CALL gesture(void* raw, const MmsUiGestureEventV1* e, uint32_t* disposition) {
        auto& p = *static_cast<Panel*>(raw);
        if (e->phase == MMS_UI_GESTURE_BEGIN) {
            if (p.dragging || p.stopping) {
                *disposition = MMS_UI_INPUT_PASS;
                return MMS_OK;
            }
            // Another slide can start before sync() publishes the last one.
            // Keep its completed preview separate from the pair's origin.
            p.beforeGesture = p.preview;
        }
        *disposition = MMS_UI_INPUT_HANDLED;
        if (e->phase == MMS_UI_GESTURE_CANCEL) {
            if (p.pending && p.dragging && e->cancelReason != MMS_UI_CANCEL_HIDDEN &&
                e->cancelReason != MMS_UI_CANCEL_STOPPING) {
                p.preview = p.beforeGesture;
                p.finish(); // A queued sync() may have run during this gesture.
            } else p.discard();
            return MMS_OK;
        }
        // The recognizer rebases when the second finger arrives. The preceding
        // one-finger drag remains part of the same reversible preview.
        if (e->phase == MMS_UI_GESTURE_BEGIN || (!p.pair && e->contacts.count == 2)) {
            p.dragging = true;
            p.pair = e->contacts.count == 2;
            p.origin = p.preview;
            p.anchor = e->centerDip;
        }
        p.preview = p.plot.transform(p.origin, p.anchor, e->translationDip, e->scale);
        if (e->phase == MMS_UI_GESTURE_END) p.finish();
        else p.repaint();
        return MMS_OK;
    }

    MmsResult detach() noexcept {
        if (region) {
            // Unregistering the region also retires its binding. The host may
            // already have retired both before calling stop().
            auto r = input.unregisterRegion(input.context, region);
            if (r && r != MMS_E_NOT_FOUND) return r;
        }
        region = binding = revision = 0;
        pinch = false;
        return MMS_OK;
    }
    MmsResult attach() noexcept {
        MmsUiTargetRefV1 live{Header<MmsUiTargetRefV1>()};
        if (auto r = geometry.resolve(geometry.context, Text(elementId), &live)) return r;
        MmsUiGeometrySnapshotV1 g{Header<MmsUiGeometrySnapshotV1>()};
        if (auto r = geometry.acquire(geometry.context, &live, 0, &g)) return r;
        if (auto r = geometry.releaseSnapshot(geometry.context, g.handle)) return r;
        const double y = plot.dip(plot.top());
        const double bottom = std::min(g.heightDip, plot.dip(plot.bottom()));
        if (bottom <= y || !g.targetDpi || g.targetDpi != plot.dpi) return MMS_E_NOT_READY;
        if (!region || revision != g.geometryRevision || live.instanceGeneration != target.instanceGeneration ||
            live.projectEpoch != target.projectEpoch || live.element != target.element || refreshDevices) {
            const MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), live, g.geometryRevision,
                0, y, g.widthDip, bottom - y, this, pointer};
            const auto r = region ? input.updateRegion(input.context, region, &desc)
                                  : input.registerRegion(input.context, &desc, &region);
            if (r) return r;
            target = live;
            revision = g.geometryRevision;
            binding = 0;
            pinch = refreshDevices = false;
        }
        if (!gestures.queryCaps || binding) return MMS_OK;
        MmsUiGestureCapsV1 caps{Header<MmsUiGestureCapsV1>()};
        if (auto r = gestures.queryCaps(gestures.context, region, &caps)) return r == MMS_E_UNSUPPORTED ? MMS_OK : r;
        // A precision touchpad supplies two-finger navigation independently
        // of the touchscreen. Single-contact dragging belongs to touch or pen.
        const auto dragSources = (caps.gestures & MMS_UI_GESTURE_DRAG) ?
            caps.sources & (MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_PEN) : 0u;
        const auto pairActions = caps.gestures & (MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH);
        const auto pairSources = caps.maxContacts >= 2 && pairActions ?
            caps.sources & (MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_TOUCHPAD) : 0u;
        const auto sources = dragSources | pairSources;
        if (!sources) return MMS_OK;
        const auto actions = (dragSources ? MMS_UI_GESTURE_DRAG : 0u) | (pairSources ? pairActions : 0u);
        const MmsUiGestureBindingV1 desc{Header<MmsUiGestureBindingV1>(), region, sources, actions, this, gesture};
        if (auto r = gestures.bind(gestures.context, &desc, &binding)) return r;
        pinch = (actions & MMS_UI_GESTURE_PINCH) != 0;
        return MMS_OK;
    }
    void sync() noexcept {
        // Never mutate registrations from a surface, input or paint callback.
        // Coalesce all pending work onto one host UI dispatch.
        const auto* next = language();
        if (next != labels && element) {
            const auto& ui = registrations.services().ui();
            const auto e = descriptor(*next);
            if (!ui.updateElement(ui.context, element.handle, &e)) labels = next;
        }
        waitingForShow = !window || !IsWindowVisible(window);
        if (waitingForShow) {
            nextHoverRetry = 0;
            discard();
            if (detach() == MMS_E_BUSY) retry();
            return;
        }
        if (dragging) return;
        if (focusAfterClick && GetActiveWindow() == GetAncestor(window, GA_ROOT) && !GetCapture()) SetFocus(window);
        focusAfterClick = false;
        if (pending) {
            // There are no scene edits. Publish the new local mapping only
            // after the host accepts retirement of the old geometry.
            const auto r = revision ? input.invalidatePanelMapping(input.context, &target, revision) : MMS_OK;
            if (r == MMS_E_BUSY) { retry(); return; }
            if (!r) current = preview;
            discard();
        }
        const auto r = attach();
        if (r == MMS_E_BUSY || r == MMS_E_NOT_READY || r == MMS_E_STALE) retry();
        else { retries = 0; KillTimer(window, retryTimer); }
        repaint();
    }
    void retry() noexcept {
        // Initial presentation can follow the mount by several message turns.
        // A later layout/show event re-arms this bounded retry.
        if (window && retries++ < 8) SetTimer(window, retryTimer, std::min(250u, 16u * retries), nullptr);
        else discard();
    }
    void resumeOnHover() noexcept {
        if (task || stopping || dragging || !window) return;
        if (!waitingForShow && !refreshDevices && retries <= 8 && region && (binding || !gestures.queryCaps)) return;
        const auto now = GetTickCount64();
        if (now < nextHoverRetry || !IsWindowVisible(window)) return;
        nextHoverRetry = now + 750;
        retries = 0;
        queue();
    }
    void layout() noexcept;
    void paint(HDC dc) noexcept;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static MmsResult MMS_CALL mount(void*, const MmsUiMountV1*, void**, uintptr_t*);
    MmsResult start() noexcept;
};

void Panel::layout() noexcept {
    RECT r{};
    GetClientRect(window, &r);
    plot.width = r.right;
    plot.height = r.bottom;
    if (fontDpi != plot.dpi && buttons[0]) {
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
        metrics.lfMessageFont.lfHeight = -plot.px(13);
        const auto replacement = CreateFontIndirectW(&metrics.lfMessageFont);
        if (replacement) {
            for (auto button : buttons) SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(replacement), TRUE);
            if (font) DeleteObject(font);
            font = replacement;
            fontDpi = plot.dpi;
        }
    }
    int right = r.right - plot.px(6);
    for (int i = 2; i >= 0; --i) {
        const int width = plot.px(i == 2 ? 62 : 36);
        right -= width;
        if (buttons[i]) SetWindowPos(buttons[i], nullptr, right, plot.px(5), width, plot.px(34),
            SWP_NOZORDER | SWP_NOACTIVATE | (right >= 0 ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        right -= plot.px(4);
    }
    retries = 0;
    queue();
    repaint();
}

void Panel::paint(HDC dc) noexcept {
    if (!dc || plot.width <= 0 || plot.height <= 0) return;
    if (style.getTheme) {
        MmsUiThemeTokensV1 theme{Header<MmsUiThemeTokensV1>()};
        if (!style.getTheme(style.context, &theme)) plot.theme = theme;
    }
    const auto buffer = CreateCompatibleDC(dc);
    const auto bitmap = buffer ? CreateCompatibleBitmap(dc, plot.width, plot.height) : nullptr;
    const auto old = bitmap ? SelectObject(buffer, bitmap) : nullptr;
    plot.draw(old ? buffer : dc, preview, font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)),
              pinch ? labels->touch : labels->mouse, GetFocus() == window);
    if (old) {
        BitBlt(dc, 0, 0, plot.width, plot.height, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (buffer) DeleteDC(buffer);
}

LRESULT CALLBACK Panel::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->window = hwnd;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    auto& p = *self;
    auto& plot = p.plot;
    switch (msg) {
    case WM_SIZE: p.layout(); return 0;
    case WM_MOVE: case WM_SHOWWINDOW: case WM_DISPLAYCHANGE: case WM_DEVICECHANGE:
        if (msg == WM_DEVICECHANGE) p.refreshDevices = true;
        p.retries = 0;
        p.queue();
        break;
    case WM_TIMER:
        if (wp == retryTimer) { KillTimer(hwnd, retryTimer); p.queue(); return 0; }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(hwnd, &ps);
        p.paint(dc);
        EndPaint(hwnd, &ps);
        // Showing an ancestor need not send WM_SHOWWINDOW to this child.
        // Reconnect on its first visible paint, outside the paint callback.
        if (p.waitingForShow && IsWindowVisible(hwnd)) {
            p.waitingForShow = false;
            p.retries = 0;
            p.queue();
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wp) == hwnd && LOWORD(lp) == HTCLIENT) p.resumeOnHover();
        break;
    case WM_MOUSEMOVE:
        if (GET_Y_LPARAM(lp) >= plot.top() && GET_Y_LPARAM(lp) < plot.bottom()) p.resumeOnHover();
        break;
    case WM_PRINTCLIENT: p.paint(reinterpret_cast<HDC>(wp)); return 0;
    case WM_SETTINGCHANGE: p.refreshDevices = true; p.fontDpi = 0; p.layout(); break;
    case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
    case WM_SETFOCUS: case WM_KILLFOCUS: p.repaint(); break;
    case WM_LBUTTONDOWN:
        // Before the first geometry publication the host has no active region.
        SetFocus(hwnd);
        p.queue();
        return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_KEYDOWN: case WM_MOUSEWHEEL: case WM_COMMAND: {
        if (p.dragging || p.stopping) break;
        Point anchor = plot.center(), delta{};
        double factor = 1;
        bool reset = false;
        if (msg == WM_MOUSEWHEEL) {
            POINT cursor{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!ScreenToClient(hwnd, &cursor) || cursor.x < 0 || cursor.x >= plot.width ||
                cursor.y < plot.top() || cursor.y >= plot.bottom()) break;
            anchor = {plot.dip(cursor.x), plot.dip(cursor.y)};
            factor = std::pow(1.25, double(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA);
        } else if (msg == WM_COMMAND) {
            if (!lp || HIWORD(wp) != BN_CLICKED) break;
            if (LOWORD(wp) == Fit) reset = true;
            else if (LOWORD(wp) == ZoomOut) factor = 0.8;
            else if (LOWORD(wp) == ZoomIn) factor = 1.25;
            else break;
            SetFocus(hwnd);
        } else {
            if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) break;
            switch (wp) {
            case VK_LEFT: delta.x = -16; break;
            case VK_RIGHT: delta.x = 16; break;
            case VK_UP: delta.y = -16; break;
            case VK_DOWN: delta.y = 16; break;
            case VK_ADD: case VK_OEM_PLUS: factor = 1.25; break;
            case VK_SUBTRACT: case VK_OEM_MINUS: factor = 0.8; break;
            case VK_HOME: reset = true; break;
            default: return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }
        p.preview = reset ? View{} : plot.transform(p.preview, anchor, delta, factor);
        p.finish();
        return 0;
    }
    case WM_NCDESTROY:
        KillTimer(hwnd, retryTimer);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        p.window = nullptr;
        for (auto& button : p.buttons) button = nullptr;
        if (p.font) DeleteObject(p.font);
        p.font = nullptr;
        p.fontDpi = 0;
        p.discard();
        p.queue();
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

MmsResult MMS_CALL Panel::mount(void* raw, const MmsUiMountV1* mount, void** view, uintptr_t* root) {
    auto& p = *static_cast<Panel*>(raw);
    if (auto r = p.registrations.services().CheckThread()) return r;
    if (p.window) return MMS_E_BUSY;
    if (!mount || !root || !view || !mount->dpi || !mount->parentWindow ||
        mount->bounds.width > INT_MAX || mount->bounds.height > INT_MAX) return MMS_E_ARGUMENT;
    p.plot.dpi = mount->dpi;
    const auto& b = mount->bounds;
    const auto hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, windowClass, p.labels->canvas,
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_TABSTOP, b.x, b.y, b.width, b.height,
        reinterpret_cast<HWND>(mount->parentWindow), nullptr, p.module, &p);
    if (!hwnd) return MMS_E_FAILED;
    const wchar_t* captions[]{L"−", L"+", p.labels->reset};
    for (int i = 0; i < 3; ++i) {
        p.buttons[i] = CreateWindowExW(0, L"BUTTON", captions[i], WS_TABSTOP | WS_CHILD | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(INT_PTR(i + 1)), p.module, nullptr);
        if (!p.buttons[i]) { DestroyWindow(hwnd); return MMS_E_FAILED; }
    }
    p.layout();
    *root = reinterpret_cast<uintptr_t>(hwnd);
    *view = &p;
    return MMS_OK;
}

MmsResult Panel::start() noexcept {
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&proc), &module)) return MMS_E_FAILED;
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = module;
    wc.lpszClassName = windowClass;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassW(&wc)) { module = nullptr; return MMS_E_FAILED; }
    labels = language();
    MmsUiSurfaceDescV1 surface{Header<MmsUiSurfaceDescV1>()};
    surface.id = Text(surfaceId);
    surface.context = this;
    surface.minimumWidth = 176;
    surface.minimumHeight = 120;
    surface.preferredWidth = 400;
    surface.preferredHeight = 260;
    surface.createView = mount;
    surface.resizeView = [](void* raw, const MmsUiRectV1* bounds, uint32_t dpi) {
        auto& p = *static_cast<Panel*>(raw);
        if (!p.window || !bounds || !dpi || bounds->width > INT_MAX || bounds->height > INT_MAX) return;
        p.plot.dpi = dpi;
        SetWindowPos(p.window, nullptr, bounds->x, bounds->y, bounds->width, bounds->height, SWP_NOACTIVATE | SWP_NOZORDER);
        p.layout();
    };
    surface.showView = [](void* raw, uint32_t visible) {
        auto& p = *static_cast<Panel*>(raw);
        if (!p.window) return;
        ShowWindow(p.window, visible ? SW_SHOWNA : SW_HIDE);
        p.retries = 0;
        p.queue();
    };
    surface.focusView = [](void* raw) -> MmsResult {
        auto& p = *static_cast<Panel*>(raw);
        if (!p.window || !IsWindowVisible(p.window)) return MMS_E_NOT_READY;
        SetFocus(p.window);
        return GetFocus() == p.window ? MMS_OK : MMS_E_FAILED;
    };
    surface.destroyView = [](void* raw) {
        auto& p = *static_cast<Panel*>(raw);
        if (p.window) DestroyWindow(p.window);
    };
    if (auto r = registrations.AddSurface(surface)) return r;
    return registrations.AddElement(descriptor(*labels), &element);
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    if (!host || !out) return MMS_E_ARGUMENT;
    *out = nullptr;
    if (host->h.size != sizeof(*host) || host->h.major != 1 || host->h.minor) return MMS_E_VERSION;
    if (!host->queryService || !host->enqueueUi) return MMS_E_ARGUMENT;
    mms::sdk::UiServices ui;
    if (auto r = mms::sdk::UiServices::Query(*host, ui)) return r;
    auto* p = new (std::nothrow) Panel(*host, ui);
    if (!p) return MMS_E_MEMORY;
    auto result = Query(*host, MMS_UI_GEOMETRY_SERVICE, p->geometry);
    if (!result) result = Query(*host, MMS_UI_INPUT_SERVICE, p->input);
    if (!result && (!ui.ui().updateElement || !p->geometry.resolve || !p->geometry.acquire ||
        !p->geometry.releaseSnapshot || !p->input.registerRegion || !p->input.updateRegion ||
        !p->input.unregisterRegion || !p->input.invalidatePanelMapping || !p->input.capturePointer))
        result = MMS_E_UNSUPPORTED;
    if (result) { delete p; return result; }
    Query(*host, MMS_UI_GESTURE_SERVICE, p->gestures);
    if (!p->gestures.bind || !p->gestures.unbind || !p->gestures.cancel) p->gestures = {};
    Query(*host, "mms.ui.style", p->style);
    Query(*host, MMS_LOCALIZATION_SERVICE, p->localization);
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* raw) { return static_cast<Panel*>(raw)->start(); }
void MMS_CALL Event(void* raw, const MmsEventV1* event) {
    auto& p = *static_cast<Panel*>(raw);
    switch (event->kind) {
    case MMS_EVENT_UI_CLOSING: p.stopping = true; break;
    case MMS_EVENT_PROJECT_OPENED: case MMS_EVENT_PROJECT_CLOSED: case MMS_EVENT_SCENE_RESET:
    case MMS_EVENT_LANGUAGE_CHANGED: case MMS_EVENT_UI_READY: case MMS_EVENT_LAYOUT_CHANGED:
    case MMS_EVENT_DPI_CHANGED: case MMS_EVENT_UI_REGISTRY_CHANGED:
        p.retries = 0;
        p.queue();
        break;
    }
}
MmsResult MMS_CALL Stop(void* raw) {
    auto& p = *static_cast<Panel*>(raw);
    p.stopping = true;
    if (auto r = p.detach()) return r;
    if (auto r = p.registrations.Close()) return r;
    if (p.window || (p.module && !UnregisterClassW(windowClass, p.module))) return MMS_E_BUSY;
    p.module = nullptr;
    return MMS_OK;
}
void MMS_CALL Destroy(void* raw) { delete static_cast<Panel*>(raw); }
} // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
