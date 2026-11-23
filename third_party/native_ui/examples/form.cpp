#include <native_ui/layout.hpp>
#include <native_ui/update.hpp>
#include <native_ui/win32_host.hpp>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>
#include <string>

namespace {
struct Host {
    std::map<std::string, HWND> controls;
    native_ui::PanelBuffer buffer;
    native_ui::UpdateCoordinator updates;
    unsigned layouts = 0, simulatedRenders = 0, simulatedPresents = 0;
    bool failed = false;
    UINT dpi = 96;
    HFONT font = nullptr;
    RECT viewport{};
    Host() {
        if (HDC screen = GetDC(nullptr)) {
            const int value = GetDeviceCaps(screen, LOGPIXELSX);
            if (value > 0) dpi = static_cast<UINT>(value);
            ReleaseDC(nullptr, screen);
        }
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
            font = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    ~Host() { if (font) DeleteObject(font); }
    int Pixels(float dip) const { return int(std::lround(dip * dpi / 96.0f)); }
    void Layout(HWND hwnd) {
        RECT bounds{}; GetClientRect(hwnd, &bounds);
        const bool showFields = SendMessageW(controls.at("c.check"), BM_GETCHECK, 0, 0) == BST_CHECKED;
        native_ui::Node root; root.id = "form"; root.hints.flow = native_ui::Flow::Grid; root.hints.columns = 2;
        for (const auto& [id, control] : controls) {
            native_ui::Node child; child.id = id; child.measuredMinimum = {120, 28}; child.measuredPreferred = {220, 28}; child.hints.shrink.width = 1;
            child.visible = showFields || (id != "a.label" && id != "b.input");
            root.children.push_back(child);
        }
        auto result = native_ui::Arrange(root, {bounds.right * 96.0f / dpi, 0});
        std::vector<native_ui::WindowMove> moves;
        for (const auto& item : result.items) if (auto it = controls.find(item.id); it != controls.end()) {
            auto r = item.rect; moves.push_back({it->second, {Pixels(r.x), Pixels(r.y), Pixels(r.x + r.width), Pixels(r.y + r.height)}});
        }
        if (native_ui::ApplyWindows(moves) != native_ui::ApplyResult::Applied) { failed = true; return; }
        for (const auto& item : result.items) if (auto it = controls.find(item.id); it != controls.end()) {
            if (!item.visible && GetFocus() == it->second) SetFocus(controls.at("c.check"));
            ShowWindow(it->second, item.visible ? SW_SHOWNA : SW_HIDE);
        }
        const LONG margin = Pixels(8);
        const LONG top = Pixels(result.content.height + 4);
        viewport = {margin, top, std::max(margin, bounds.right - margin), std::max(top, bounds.bottom - margin)};
        ++layouts;
    }
    void Draw(HDC dc, const RECT& damage) {
        HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, RGB(242, 242, 242));
        FillRect(dc, &damage, brush);
#ifdef NATIVE_UI_SIMULATED_VIEWPORT
        RECT dirty{};
        if (!IntersectRect(&dirty, &damage, &viewport)) return;
        SetDCBrushColor(dc, RGB(35, 40, 50));
        FillRect(dc, &dirty, brush);
        const int saved = SaveDC(dc);
        if (!saved) return;
        IntersectClipRect(dc, dirty.left, dirty.top, dirty.right, dirty.bottom);
        if (font) SelectObject(dc, font);
        SetTextColor(dc, RGB(240, 240, 240)); SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"模拟视口 · 无图形设备依赖", -1, &viewport, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RestoreDC(dc, saved);
#endif
    }
    void Drain() {
        updates.Drain(GetTickCount64(), 8, [&](const native_ui::UpdateRequest& r) {
            if (r.flags & native_ui::RenderDirty) ++simulatedRenders;
            if (r.flags & native_ui::PresentDirty) ++simulatedPresents;
            return native_ui::UpdateOutcome{native_ui::UpdateResult::Done, r.flags};
        });
    }
};
LRESULT CALLBACK Window(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) { host = static_cast<Host*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams); SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host)); }
    if (!host) return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
    case WM_CREATE:
        host->controls["a.label"] = CreateWindowW(L"STATIC", L"名称（支持中文输入）", WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, hwnd, nullptr, nullptr, nullptr);
        host->controls["b.input"] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"独立原生表单", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 1, 1, hwnd, nullptr, nullptr, nullptr);
        host->controls["c.check"] = CreateWindowW(L"BUTTON", L"显示名称字段", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        host->controls["d.button"] = CreateWindowW(L"BUTTON", L"刷新本面板", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(100), nullptr, nullptr);
        for (const auto& [id, window] : host->controls) {
            if (!window) return -1;
            SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(host->font ? host->font : GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        }
        SendMessageW(host->controls.at("c.check"), BM_SETCHECK, BST_CHECKED, 0);
        return 0;
    case WM_SIZE: if (wp != SIZE_MINIMIZED) { host->Layout(hwnd); InvalidateRect(hwnd, nullptr, FALSE); } return 0;
    case WM_GETMINMAXINFO: {
        RECT minimum{0, 0, host->Pixels(136), host->Pixels(160)};
        AdjustWindowRectEx(&minimum, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, FALSE, WS_EX_CONTROLPARENT);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {minimum.right - minimum.left, minimum.bottom - minimum.top};
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == 101) { host->Layout(hwnd); InvalidateRect(hwnd, nullptr, FALSE); }
        if (LOWORD(wp) == 100) { host->updates.Request({1, 1, 1, GetTickCount64(), native_ui::UiDirty}); host->Drain(); InvalidateRect(hwnd, nullptr, FALSE); }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{}; HDC dc = BeginPaint(hwnd, &paint); RECT rect{}; GetClientRect(hwnd, &rect);
        HDC memory = host->buffer.BeginResizable(dc, rect.right, rect.bottom, host->dpi, RGB(242, 242, 242));
        if (memory) host->Draw(memory, paint.rcPaint);
        if (!memory || !host->buffer.Copy(dc, paint.rcPaint)) host->Draw(dc, paint.rcPaint);
        EndPaint(hwnd, &paint); return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(hwnd, message, wp, lp);
    }
}
}
int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR arguments, int show) {
    SetProcessDPIAware();
    Host host;
    WNDCLASSW c{}; c.hInstance = module; c.lpszClassName = L"NativeUi.Standalone.Form"; c.lpfnWndProc = Window; c.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (!RegisterClassW(&c)) return 1;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, c.lpszClassName, L"native_ui 独立宿主", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, host.Pixels(540), host.Pixels(350), nullptr, nullptr, module, &host);
    if (!window) return 2;
    if (std::wcsstr(arguments, L"--self-test")) {
        for (int width : {540, 250, 540}) {
            SetWindowPos(window, nullptr, 0, 0, host.Pixels(float(width)), host.Pixels(350), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            for (const auto& [id, child] : host.controls) {
                RECT bounds{}, overlap{}; GetWindowRect(child, &bounds);
                MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&bounds), 2);
                host.failed |= IntersectRect(&overlap, &bounds, &host.viewport) != FALSE;
            }
            SendMessageW(window, WM_PAINT, 0, 0);
        }
        for (bool showFields : {false, true}) {
            SendMessageW(host.controls.at("c.check"), BM_SETCHECK, showFields ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(window, WM_COMMAND, MAKEWPARAM(101, BN_CLICKED), 0);
            host.failed |= bool(GetWindowLongPtrW(host.controls.at("b.input"), GWL_STYLE) & WS_VISIBLE) != showFields;
        }
        for (int i = 0; i < 8; ++i) SendMessageW(window, WM_COMMAND, 100, 0);
        host.failed |= host.simulatedRenders != 0;
        host.updates.Available(2, false); host.updates.Request({2, 1, 1, 0, native_ui::RenderDirty | native_ui::PresentDirty}); host.Drain();
        host.failed |= host.simulatedRenders != 0;
        host.updates.Available(2, true); host.Drain(); host.failed |= host.simulatedRenders != 1 || host.simulatedPresents != 1;
        DestroyWindow(window); return host.failed ? 3 : 0;
    }
    ShowWindow(window, show); MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    return host.failed ? 4 : 0;
}
