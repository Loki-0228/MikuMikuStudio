// Included in Manager::Impl for the Windows gesture candidate. The native
// window and both DIBs are host-owned. No HWND or HBITMAP enters the ABI.
    struct OverlayWrite {
        Impl& host;
        explicit OverlayWrite(Impl& h) : host(h) { h.writingOverlay = true; ++h.active; }
        ~OverlayWrite() { --host.active; host.writingOverlay = false; }
    };

    struct OverlayWindow {
        struct Image {
            HDC dc{};
            HBITMAP dib{};
            HGDIOBJ previous{};
            uint8_t* pixels{};
            uint32_t width{}, height{};
            ~Image() {
                if (previous) SelectObject(dc, previous);
                if (dib) DeleteObject(dib);
                if (dc) DeleteDC(dc);
            }
            bool Init(uint32_t w, uint32_t h) noexcept {
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = LONG(w);
                info.bmiHeader.biHeight = -LONG(h);
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                dc = CreateCompatibleDC(nullptr);
                if (!dc) return false;
                void* data{};
                dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
                if (!dib || !data) return false;
                previous = SelectObject(dc, dib);
                if (!previous) return false;
                width = w;
                height = h;
                pixels = static_cast<uint8_t*>(data);
                return true;
            }
        };

        Impl& host;
        const MmsHandle handle;
        HWND hwnd{};
        // Never publish bytes from a rejected frame to hit testing. Reuse the
        // two buffers for same-sized frames instead of allocating per update.
        std::unique_ptr<Image> front, back;
        OverlayWindow(Impl& h, MmsHandle id) : host(h), handle(id) {}
        ~OverlayWindow() {
            if (hwnd) {
                host.registry.Input().OverlayMessage(hwnd, handle, WM_NCDESTROY, 0, 0);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                DestroyWindow(hwnd);
            }
        }
        OverlayEntry* Entry() const noexcept {
            for (auto& o : host.uiOverlays) if (o.handle == handle) return &o;
            return nullptr;
        }
        uint32_t Dpi() const noexcept {
            using GetDpiFn = UINT (WINAPI*)(HWND);
            static auto dpi = reinterpret_cast<GetDpiFn>(
                GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
            const auto value = dpi && hwnd ? dpi(hwnd) : 0;
            return value ? value : QuerySystemDpi();
        }
        static LRESULT CALLBACK Window(HWND w, UINT msg, WPARAM wp, LPARAM lp) noexcept {
            if (msg == WM_NCCREATE) {
                auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
                SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            }
            auto* self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(w, GWLP_USERDATA));
            if (!self) return DefWindowProcW(w, msg, wp, lp);
            auto& host = self->host;
            if (msg == WM_NCDESTROY) {
                SetWindowLongPtrW(w, GWLP_USERDATA, 0);
                self->hwnd = nullptr;
                self->front.reset();
                host.registry.Input().ResetOverlay(self->handle, false);
                host.registry.Input().OverlayMessage(w, self->handle, WM_NCDESTROY, 0, 0);
                return DefWindowProcW(w, msg, wp, lp);
            }
            if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
            if (msg == WM_NCHITTEST) {
                POINT pt{short(LOWORD(lp)), short(HIWORD(lp))};
                const auto* o = self->Entry();
                const auto& image = self->front;
                if (!o || !image || !(o->flags & MMS_UI_OVERLAY_FLAG_VISIBLE) ||
                    (o->flags & MMS_UI_OVERLAY_FLAG_CLICK_THROUGH) || !ScreenToClient(w, &pt) ||
                    uint32_t(pt.x) >= image->width || uint32_t(pt.y) >= image->height ||
                    !image->pixels[(pt.y * image->width + pt.x) * 4 + 3]) return HTTRANSPARENT;
                return HTCLIENT;
            }
            if (msg == WM_CLOSE) {
                if (!host.writingOverlay) {
                    if (auto* o = self->Entry()) {
                        auto api = host.OverlayApi(*o->owner);
                        if (o->mode == MMS_UI_OVERLAY_DESKTOP_PET)
                            api.restoreNormalEditor(api.context, MMS_UI_OVERLAY_RESTORE_USER);
                        else
                            api.setOverlayBounds(api.context, o->handle, o->x, o->y, o->width, o->height,
                                                 o->flags & ~MMS_UI_OVERLAY_FLAG_VISIBLE);
                    }
                }
                return 0;
            }
            if (msg == WM_DPICHANGED) {
                if (auto* o = self->Entry()) o->dpi = HIWORD(wp);
                host.registry.Input().ResetOverlay(self->handle, false);
                // setOverlayBounds uses virtual desktop pixels. Do not rescale
                // a frame behind the plugin's back on a monitor transition.
                return 0;
            }
            if (!host.writingOverlay && !host.closing) {
                if ((msg == WM_ENABLE || msg == WM_SHOWWINDOW) && !wp)
                    host.registry.Input().ResetOverlay(self->handle, false);
                if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || UiInputRouter::IsGestureMessage(msg) ||
                    msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE || msg == WM_ACTIVATEAPP ||
                    msg == WM_KILLFOCUS || msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
                    if (host.registry.Input().OverlayMessage(w, self->handle, msg, wp, lp)) return 0;
                }
            }
            return DefWindowProcW(w, msg, wp, lp);
        }
        bool Open(const OverlayEntry& o) noexcept {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = Window;
            wc.lpszClassName = L"MMS.PluginAbi.Overlay.V1";
            wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            wc.style = CS_DBLCLKS;
            if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
            DWORD style = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            if (o.flags & MMS_UI_OVERLAY_FLAG_CLICK_THROUGH) style |= WS_EX_TRANSPARENT;
            if (o.flags & MMS_UI_OVERLAY_FLAG_TOPMOST) style |= WS_EX_TOPMOST;
            hwnd = CreateWindowExW(style, wc.lpszClassName, L"", WS_POPUP,
                                   o.x, o.y, 1, 1, nullptr, nullptr, wc.hInstance, this);
            touchpad = hwnd && UiInputRouter::EnableTouchpad(hwnd);
            return hwnd != nullptr;
        }
        bool touchpad{};
        bool Present(OverlayEntry& o, const MmsUiOverlayFrameV1& frame) {
            if (!back || back->width != frame.width || back->height != frame.height) {
                back.reset();
                auto image = std::make_unique<Image>();
                if (!image->Init(frame.width, frame.height)) return false;
                back = std::move(image);
            }
            const size_t stride = size_t(frame.width) * 4;
            for (uint32_t row = 0; row < frame.height; ++row)
                std::memcpy(back->pixels + row * stride, frame.bgraPremulPixels + row * frame.strideBytes, stride);
            if (!hwnd && !Open(o)) return false;
            if (o.width != frame.width || o.height != frame.height)
                host.registry.Input().ResetOverlay(handle, false);
            POINT desktop{o.x, o.y}, source{};
            SIZE size{LONG(frame.width), LONG(frame.height)};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            if (!UpdateLayeredWindow(hwnd, nullptr, &desktop, &size, back->dc, &source, 0, &blend, ULW_ALPHA))
                return false;
            front.swap(back);
            o.dpi = Dpi();
            if ((o.flags & MMS_UI_OVERLAY_FLAG_VISIBLE) && !IsWindowVisible(hwnd))
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            return true;
        }
        bool SetBounds(OverlayEntry& o, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t flags) noexcept {
            const bool resized = o.width != w || o.height != h;
            if (resized || !(flags & MMS_UI_OVERLAY_FLAG_VISIBLE) || (flags & MMS_UI_OVERLAY_FLAG_CLICK_THROUGH))
                host.registry.Input().ResetOverlay(handle, false);
            if (!hwnd) return true;
            const auto oldStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            auto newStyle = oldStyle & ~LONG_PTR(WS_EX_TRANSPARENT);
            if (flags & MMS_UI_OVERLAY_FLAG_CLICK_THROUGH) newStyle |= WS_EX_TRANSPARENT;
            if (newStyle != oldStyle && !SetWindowLongPtrW(hwnd, GWL_EXSTYLE, newStyle)) return false;
            UINT options = SWP_NOSIZE | SWP_NOACTIVATE;
            if (!((flags ^ o.flags) & MMS_UI_OVERLAY_FLAG_TOPMOST)) options |= SWP_NOZORDER;
            options |= front && !resized && (flags & MMS_UI_OVERLAY_FLAG_VISIBLE) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
            const auto z = (flags & MMS_UI_OVERLAY_FLAG_TOPMOST) ? HWND_TOPMOST : HWND_NOTOPMOST;
            if (!SetWindowPos(hwnd, z, x, y, 0, 0, options)) {
                if (newStyle != oldStyle) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, oldStyle);
                return false;
            }
            if (resized) front.reset();
            o.dpi = Dpi();
            return true;
        }
    };

    bool ResolveHudOverlay(UiClient& client, MmsHandle id, HudSurface& surface) noexcept {
        for (const auto& o : uiOverlays) {
            if (o.handle != id || &o.owner->ui != &client || o.mode == MMS_UI_OVERLAY_CLIENT) continue;
            surface = {nullptr, o.dpi, o.width, o.height, o.frameRevision};
            surface.touchpad = o.window && o.window->touchpad;
            if (o.window && o.window->front && (o.flags & MMS_UI_OVERLAY_FLAG_VISIBLE) &&
                !(o.flags & MMS_UI_OVERLAY_FLAG_CLICK_THROUGH) &&
                IsWindowEnabled(o.window->hwnd) && IsWindowVisible(o.window->hwnd)) {
                surface.window = o.window->hwnd;
                surface.pixels = o.window->front->pixels;
                surface.stride = o.window->front->width * 4;
            }
            return true;
        }
        return false;
    }

    void DropOverlays(Instance& i) noexcept {
        if (uiOverlays.empty()) return;
        OverlayWrite guard(*this);
        const auto before = uiOverlays.size();
        for (const auto& e : uiOverlays) if (e.owner == &i) registry.Input().ResetOverlay(e.handle, true);
        uiOverlays.erase(std::remove_if(uiOverlays.begin(), uiOverlays.end(),
            [&](const OverlayEntry& e) { return e.owner == &i; }), uiOverlays.end());
        if (uiOverlays.size() != before) ++overlayRevision;
    }
