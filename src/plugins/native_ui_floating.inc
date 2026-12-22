// Included inside NativeUi::Impl. Manages L2 host-owned floating windows for
// plugin MMS_UI_PANEL surfaces, including dynamic Per-Monitor V2 DPI scaling.
#if !MMD_ORIGINAL_PROFILE
    static constexpr UINT kFloatingDpiChangedMsg = 0x02E0; // WM_DPICHANGED
    static constexpr wchar_t kFloatingWindowClass[] = L"MMS.PluginAbi.Floating.V1";

    struct PerMonitorV2Scope {
        using SetThreadFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
        SetThreadFn setThread = nullptr;
        DPI_AWARENESS_CONTEXT previous = nullptr;
        explicit PerMonitorV2Scope(bool enable) noexcept {
            if (!enable) return;
            const HMODULE user32 = GetModuleHandleW(L"user32.dll");
            if (!user32) return;
            setThread = reinterpret_cast<SetThreadFn>(GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
            if (!setThread) return;
            const auto pmv2 = reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4);
            previous = setThread(pmv2);
        }
        ~PerMonitorV2Scope() {
            if (setThread && previous) setThread(previous);
        }
        PerMonitorV2Scope(const PerMonitorV2Scope&) = delete;
        PerMonitorV2Scope& operator=(const PerMonitorV2Scope&) = delete;
    };

    static bool IsWindowPerMonitorV2(HWND hwnd) noexcept {
        if (!hwnd) return false;
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) return false;
        using GetCtxFn = DPI_AWARENESS_CONTEXT(WINAPI*)(HWND);
        using EqCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT, DPI_AWARENESS_CONTEXT);
        const auto getCtx = reinterpret_cast<GetCtxFn>(GetProcAddress(user32, "GetWindowDpiAwarenessContext"));
        const auto eqCtx = reinterpret_cast<EqCtxFn>(GetProcAddress(user32, "AreDpiAwarenessContextsEqual"));
        if (!getCtx || !eqCtx) return false;
        const auto ctx = getCtx(hwnd);
        return ctx && eqCtx(ctx, reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4)) != FALSE;
    }

    static bool AdjustRectForDpi(RECT& rc, DWORD style, DWORD exStyle, uint32_t targetDpi) noexcept {
        using AdjustDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        static const auto adjustForDpi = reinterpret_cast<AdjustDpiFn>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
        if (adjustForDpi) return adjustForDpi(&rc, style, FALSE, exStyle, targetDpi) != FALSE;
        return AdjustWindowRectEx(&rc, style, FALSE, exStyle) != FALSE;
    }

    struct FloatingHostEntry {
        Impl* owner = nullptr;
        MmsHandle handle = 0;
        std::string elementId;
        HWND hwnd = nullptr;
        DWORD style = 0;
        DWORD exStyle = 0;
        uint32_t dpi = 96;
        uint64_t geometryRevision = 1;
        bool perMonitorV2 = false;
        bool visible = false;
        bool closing = false;
    };
    std::map<MmsHandle, std::unique_ptr<FloatingHostEntry>> floatingByHandle;
    std::map<std::string, MmsHandle> floatingByElement;
    std::set<std::string> shellHostedPanels;

    bool IsPanelFloating(const std::string& id) const noexcept {
        return floatingByElement.count(id) != 0;
    }
    bool IsPanelShellHosted(const std::string& id) const noexcept {
        return shellHostedPanels.count(id) != 0;
    }
    bool IsPanelDetached(const std::string& id) const noexcept {
        return IsPanelFloating(id) || IsPanelShellHosted(id);
    }

    static LRESULT CALLBACK FloatingWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs ? cs->lpCreateParams : nullptr));
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        auto* entry = reinterpret_cast<FloatingHostEntry*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!entry || !entry->owner || entry->closing) {
            if (msg == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        auto* self = entry->owner;
        if (msg == WM_MOVE) {
            ++entry->geometryRevision;
            return 0;
        }
        if (msg == WM_SIZE) {
            if (wp != SIZE_MINIMIZED) {
                ++entry->geometryRevision;
                const uint32_t w = LOWORD(lp), h = HIWORD(lp);
                if (w > 0 && h > 0 && !self->registry.InCallback()) {
                    const WindowDpiScope dpiScope(hwnd);
                    const MmsUiRectV1 rect{0, 0, w, h};
                    (void)self->registry.ShowSurface(entry->elementId, hwnd, rect, entry->dpi, entry->visible, true);
                }
            }
            return 0;
        }
        if (msg == kFloatingDpiChangedMsg) {
            const uint32_t newDpi = HIWORD(wp);
            if (newDpi >= 48 && newDpi <= 960) {
                entry->dpi = newDpi;
                ++entry->geometryRevision;
                const WindowDpiScope dpiScope(hwnd);
                if (const auto* suggested = reinterpret_cast<const RECT*>(lp)) {
                    SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                                 std::max<LONG>(1, suggested->right - suggested->left),
                                 std::max<LONG>(1, suggested->bottom - suggested->top),
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
                RECT cr{};
                if (GetClientRect(hwnd, &cr) && cr.right > cr.left && cr.bottom > cr.top &&
                    !self->registry.InCallback()) {
                    const MmsUiRectV1 rect{0, 0, uint32_t(cr.right - cr.left), uint32_t(cr.bottom - cr.top)};
                    (void)self->registry.ShowSurface(entry->elementId, hwnd, rect, entry->dpi, entry->visible, true);
                }
            }
            return 0;
        }
        if (msg == WM_CLOSE) {
            if (self->registry.InCallback() || self->nativeWorkDepth) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            (void)self->CloseFloatingPanel(entry->handle, true);
            return 0;
        }
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    MmsResult OpenFloatingPanel(MmsHandle handle, const std::string& elementId, const std::string& title,
                                int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags) {
        if (!IsWindow(main)) return MMS_E_NOT_READY;
        if (floatingByHandle.count(handle) || floatingByElement.count(elementId)) return MMS_E_CONFLICT;
        const auto elem = registry.elements.find(elementId);
        if (elem == registry.elements.end()) return MMS_E_NOT_FOUND;

        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = FloatingWndProc;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kFloatingWindowClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return MMS_E_FAILED;

        const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | WS_CLIPSIBLINGS |
                            ((flags & MMS_UI_FLOATING_RESIZABLE) ? WS_THICKFRAME : 0u);
        const DWORD exStyle = WS_EX_CONTROLPARENT |
                              ((flags & MMS_UI_FLOATING_TOOL_WINDOW) ? WS_EX_TOOLWINDOW : 0u);
        const std::wstring caption = !title.empty() ? Wide(title) : PanelCaption(elementId);

        auto entry = std::make_unique<FloatingHostEntry>();
        entry->owner = this;
        entry->handle = handle;
        entry->elementId = elementId;
        entry->style = style;
        entry->exStyle = exStyle;
        entry->visible = (flags & MMS_UI_FLOATING_HIDDEN) == 0;

        const uint32_t initialDpi = WindowDpi(main);
        RECT outer{0, 0, LONG(width), LONG(height)};
        AdjustRectForDpi(outer, style, exStyle, initialDpi);
        const int outerW = std::max<int>(1, outer.right - outer.left);
        const int outerH = std::max<int>(1, outer.bottom - outer.top);
        const bool defaultPos = (flags & MMS_UI_FLOATING_DEFAULT_POS) != 0;
        const int outerX = defaultPos ? CW_USEDEFAULT : (x + outer.left);
        const int outerY = defaultPos ? CW_USEDEFAULT : (y + outer.top);

        HWND hwnd = nullptr;
        {
            const PerMonitorV2Scope pmv2((flags & MMS_UI_FLOATING_PER_MONITOR_DPI) != 0);
            hwnd = CreateWindowExW(exStyle, kFloatingWindowClass, caption.c_str(), style,
                                   outerX, outerY, outerW, outerH, main, nullptr, wc.hInstance, entry.get());
        }
        if (!hwnd) return MMS_E_FAILED;
        entry->hwnd = hwnd;
        entry->perMonitorV2 = IsWindowPerMonitorV2(hwnd);
        {
            const WindowDpiScope dpiScope(hwnd);
            entry->dpi = WindowDpi(hwnd);
            if (entry->dpi != initialDpi) {
                RECT adj{0, 0, LONG(width), LONG(height)};
                AdjustRectForDpi(adj, style, exStyle, entry->dpi);
                const int adjW = std::max<int>(1, adj.right - adj.left);
                const int adjH = std::max<int>(1, adj.bottom - adj.top);
                if (defaultPos) {
                    SetWindowPos(hwnd, nullptr, 0, 0, adjW, adjH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                } else {
                    SetWindowPos(hwnd, nullptr, x + adj.left, y + adj.top, adjW, adjH, SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            RECT cr{};
            GetClientRect(hwnd, &cr);
            const MmsUiRectV1 rect{0, 0,
                uint32_t(std::max<LONG>(1, cr.right - cr.left)),
                uint32_t(std::max<LONG>(1, cr.bottom - cr.top))};
            if (const auto r = registry.ShowSurface(elementId, hwnd, rect, entry->dpi, entry->visible, true)) {
                entry->closing = true;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                DestroyWindow(hwnd);
                return r;
            }
            if (entry->visible) {
                ShowWindow(hwnd, SW_SHOWNA);
                UpdateWindow(hwnd);
            }
        }
        floatingByElement.emplace(elementId, handle);
        floatingByHandle.emplace(handle, std::move(entry));
        DeferPresentation();
        return MMS_OK;
    }

    MmsResult CloseFloatingPanel(MmsHandle handle, bool notifyRouter = false) {
        const auto it = floatingByHandle.find(handle);
        if (it == floatingByHandle.end()) return MMS_E_NOT_FOUND;
        auto entry = std::move(it->second);
        floatingByHandle.erase(it);
        floatingByElement.erase(entry->elementId);
        entry->closing = true;
        UiRegistry::SurfacePresentation view;
        if (registry.ExistingSurface(entry->elementId, view) && GetParent(view.window) == entry->hwnd) {
            registry.DestroyView(entry->elementId);
        }
        if (IsWindow(entry->hwnd)) {
            SetWindowLongPtrW(entry->hwnd, GWLP_USERDATA, 0);
            DestroyWindow(entry->hwnd);
        }
        if (notifyRouter) registry.Input().NotifyFloatingWindowClosed(handle);
        DeferPresentation();
        return MMS_OK;
    }

    MmsResult SetFloatingPanelBounds(MmsHandle handle, int32_t x, int32_t y,
                                     uint32_t width, uint32_t height, uint32_t flags) {
        const auto it = floatingByHandle.find(handle);
        if (it == floatingByHandle.end()) return MMS_E_NOT_FOUND;
        auto& entry = *it->second;
        if (!IsWindow(entry.hwnd)) return MMS_E_NOT_READY;
        const WindowDpiScope dpiScope(entry.hwnd);
        POINT origin{0, 0};
        RECT cr{};
        if (!ClientToScreen(entry.hwnd, &origin) || !GetClientRect(entry.hwnd, &cr)) return MMS_E_NOT_READY;
        const int32_t targetX = (flags & MMS_UI_FLOATING_BOUNDS_POS) ? x : origin.x;
        const int32_t targetY = (flags & MMS_UI_FLOATING_BOUNDS_POS) ? y : origin.y;
        const uint32_t targetW = (flags & MMS_UI_FLOATING_BOUNDS_SIZE) ? width : uint32_t(std::max<LONG>(1, cr.right - cr.left));
        const uint32_t targetH = (flags & MMS_UI_FLOATING_BOUNDS_SIZE) ? height : uint32_t(std::max<LONG>(1, cr.bottom - cr.top));
        RECT outer{0, 0, LONG(targetW), LONG(targetH)};
        AdjustRectForDpi(outer, entry.style, entry.exStyle, entry.dpi);
        const int outerX = targetX + outer.left;
        const int outerY = targetY + outer.top;
        const int outerW = std::max<int>(1, outer.right - outer.left);
        const int outerH = std::max<int>(1, outer.bottom - outer.top);
        if (!SetWindowPos(entry.hwnd, nullptr, outerX, outerY, outerW, outerH, SWP_NOZORDER | SWP_NOACTIVATE))
            return MMS_E_FAILED;
        ++entry.geometryRevision;
        return MMS_OK;
    }

    MmsResult QueryFloatingPanel(MmsHandle handle, MmsUiFloatingWindowStateV1& out) const {
        const auto it = floatingByHandle.find(handle);
        if (it == floatingByHandle.end()) return MMS_E_NOT_FOUND;
        const auto& entry = *it->second;
        if (!IsWindow(entry.hwnd)) return MMS_E_NOT_READY;
        const WindowDpiScope dpiScope(entry.hwnd);
        POINT origin{0, 0};
        RECT cr{};
        if (!ClientToScreen(entry.hwnd, &origin) || !GetClientRect(entry.hwnd, &cr)) return MMS_E_NOT_READY;
        out.x = origin.x;
        out.y = origin.y;
        out.width = uint32_t(std::max<LONG>(0, cr.right - cr.left));
        out.height = uint32_t(std::max<LONG>(0, cr.bottom - cr.top));
        out.dpi = entry.dpi;
        out.flags = (IsWindowVisible(entry.hwnd) ? MMS_UI_FLOATING_STATE_VISIBLE : 0u) |
                    (entry.perMonitorV2 ? MMS_UI_FLOATING_STATE_PER_MONITOR_V2 : 0u);
        out.geometryRevision = entry.geometryRevision;
        return MMS_OK;
    }

    void PruneFloatingPanels() {
        std::vector<MmsHandle> stale;
        for (const auto& [h, entry] : floatingByHandle) {
            if (!registry.elements.count(entry->elementId) || !IsWindow(entry->hwnd))
                stale.push_back(h);
        }
        for (const auto h : stale) (void)CloseFloatingPanel(h, true);
        for (auto it = shellHostedPanels.begin(); it != shellHostedPanels.end();) {
            if (!registry.elements.count(*it)) it = shellHostedPanels.erase(it);
            else ++it;
        }
    }

    MmsResult MountShellPanelHost(const std::string& elementId, uintptr_t parentWindow,
                                  const MmsUiRectV1& bounds, uint32_t dpi, bool visible) {
        const HWND parent = reinterpret_cast<HWND>(parentWindow);
        if (!IsWindow(parent) || GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId())
            return MMS_E_ARGUMENT;
        if (IsPanelFloating(elementId)) return MMS_E_CONFLICT;
        const WindowDpiScope dpiScope(parent);
        const auto r = registry.ShowSurface(elementId, parent, bounds, dpi, visible, true);
        if (r) return r;
        const bool added = shellHostedPanels.insert(elementId).second;
        if (added) DeferPresentation();
        return MMS_OK;
    }

    MmsResult UnmountShellPanelHost(const std::string& elementId) {
        if (!shellHostedPanels.erase(elementId)) return MMS_E_NOT_FOUND;
        registry.DestroyView(elementId);
        DeferPresentation();
        return MMS_OK;
    }

    MmsResult FocusShellPanelHost(const std::string& elementId) {
        if (!shellHostedPanels.count(elementId)) return MMS_E_NOT_FOUND;
        return registry.FocusSurface(elementId);
    }

    void UnmountAllShellPanelsHost() noexcept {
        if (shellHostedPanels.empty()) return;
        std::vector<std::string> ids(shellHostedPanels.begin(), shellHostedPanels.end());
        shellHostedPanels.clear();
        for (const auto& id : ids) {
            try { registry.DestroyView(id); } catch (...) {}
        }
        DeferPresentation();
    }

    void DestroyAllFloatingPanels() noexcept {
        UnmountAllShellPanelsHost();
        while (!floatingByHandle.empty()) {
            const auto h = floatingByHandle.begin()->first;
            try { (void)CloseFloatingPanel(h, false); } catch (...) { floatingByHandle.erase(floatingByHandle.begin()); }
        }
        floatingByElement.clear();
    }

    void AttachFloatingHost() {
        WorkspaceFloatingHost host;
        host.open = [this](MmsHandle handle, const std::string& elementId, const std::string& title,
                           int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags) {
            return OpenFloatingPanel(handle, elementId, title, x, y, width, height, flags);
        };
        host.close = [this](MmsHandle handle) { return CloseFloatingPanel(handle, false); };
        host.setBounds = [this](MmsHandle handle, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags) {
            return SetFloatingPanelBounds(handle, x, y, width, height, flags);
        };
        host.query = [this](MmsHandle handle, MmsUiFloatingWindowStateV1& out) {
            return QueryFloatingPanel(handle, out);
        };
        registry.Input().SetWorkspaceFloatingHost(std::move(host));

        WorkspaceShellPanelHost panelHost;
        panelHost.mount = [this](const std::string& id, uintptr_t parent, const MmsUiRectV1& bounds,
                                 uint32_t dpi, bool visible) {
            return MountShellPanelHost(id, parent, bounds, dpi, visible);
        };
        panelHost.unmount = [this](const std::string& id) { return UnmountShellPanelHost(id); };
        panelHost.focus = [this](const std::string& id) { return FocusShellPanelHost(id); };
        panelHost.unmountAll = [this]() { UnmountAllShellPanelsHost(); };
        panelHost.isHosted = [this](const std::string& id) { return IsPanelShellHosted(id); };
        registry.Input().SetWorkspaceShellPanelHost(std::move(panelHost));
    }

    void DetachFloatingHost() noexcept {
        registry.Input().SetWorkspaceShellPanelHost({});
        registry.Input().SetWorkspaceFloatingHost({});
    }
#else
    bool IsPanelFloating(const std::string&) const noexcept { return false; }
    bool IsPanelShellHosted(const std::string&) const noexcept { return false; }
    bool IsPanelDetached(const std::string&) const noexcept { return false; }
    void PruneFloatingPanels() {}
    void DestroyAllFloatingPanels() noexcept {}
    void AttachFloatingHost() {}
    void DetachFloatingHost() noexcept {}
#endif
