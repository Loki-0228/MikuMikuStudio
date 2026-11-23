#include <native_ui/layout.hpp>
#include <native_ui/win32_host.hpp>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr UINT kApply = 1001, kReset = 1002, kRefresh = 1003;
struct Command { UINT id; std::wstring label; std::function<void()> invoke; };
struct Parameters {
    std::wstring name = L"自适应工作区";
    double value = 1.0;
    bool guides = false;
};
std::wstring Text(HWND control) {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
    const int length = GetWindowTextW(control, text.data(), static_cast<int>(text.size()));
    text.resize(length);
    return text;
}
struct Workspace {
    HWND window = nullptr;
    HFONT font = nullptr;
    UINT dpi = 96;
    std::map<std::string, HWND> controls;
    std::vector<Command> commands;
    native_ui::PanelBuffer background;
    RECT viewport{};
    Parameters applied;
    std::wstring caption = applied.name + L"  ·  1.0";
    native_ui::TreeResult layout;
    bool arranging = false;
    int wheelRemainder = 0;

    ~Workspace() { if (font) DeleteObject(font); }
    int Px(float dip) const { return static_cast<int>(std::lround(dip * dpi / 96.0f)); }
    float Dip(int px) const { return px * 96.0f / dpi; }

    HWND Control(const char* id, const wchar_t* type, const wchar_t* label,
                 DWORD style, UINT command = 0, DWORD extended = 0) {
        HWND result = CreateWindowExW(extended, type, label, WS_CHILD | WS_VISIBLE | style,
            0, 0, 1, 1, window, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(command)),
            GetModuleHandleW(nullptr), nullptr);
        if (!result) return nullptr;
        controls.emplace(id, result);
        SendMessageW(result, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return result;
    }
    // The sample registry is local C++; it is not the MMS plugin C ABI.
    bool RegisterCommand(UINT id, const wchar_t* label, std::function<void()> callback) {
        for (const auto& command : commands) if (command.id == id) return false;
        commands.push_back({id, label, std::move(callback)});
        return true;
    }
    void Status(const wchar_t* text) { SetWindowTextW(controls.at("status"), text); }
    void Apply() {
        HWND valueInput = controls.at("value.input");
        const auto number = Text(valueInput);
        wchar_t* end = nullptr;
        errno = 0;
        const double value = std::wcstod(number.c_str(), &end);
        const bool parsed = end != number.c_str() && errno != ERANGE && std::isfinite(value);
        while (std::iswspace(*end)) ++end;
        if (!parsed || *end) {
            Status(L"请输入有效的有限数值。");
            SetFocus(valueInput);
            SendMessageW(valueInput, EM_SETSEL, 0, -1);
            RevealFocus();
            return;
        }
        applied = {Text(controls.at("name.input")), value,
            SendMessageW(controls.at("option"), BM_GETCHECK, 0, 0) == BST_CHECKED};
        caption = applied.name + L"  ·  " + number;
        Status((L"已应用：" + caption).c_str());
        InvalidateRect(window, &viewport, FALSE);
    }
    bool Create() {
        HDC screen = GetDC(window);
        if (screen) { dpi = static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)); ReleaseDC(window, screen); }
        if (!dpi) dpi = 96;
        font = CreateFontW(-MulDiv(10, static_cast<int>(dpi), 72), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        if (!font) return false;
        if (!RegisterCommand(kApply, L"应用参数", [this] { Apply(); })) return false;
        if (!RegisterCommand(kReset, L"恢复默认", [this] {
            applied = {};
            caption = applied.name + L"  ·  1.0";
            SetWindowTextW(controls.at("name.input"), applied.name.c_str());
            SetWindowTextW(controls.at("value.input"), L"1.0");
            SendMessageW(controls.at("option"), BM_SETCHECK, BST_UNCHECKED, 0);
            Status(L"已恢复默认参数"); InvalidateRect(window, &viewport, FALSE);
        })) return false;
        if (!RegisterCommand(kRefresh, L"刷新预览", [this] {
            InvalidateRect(window, &viewport, FALSE); Status(L"仅重绘预览，不修改数据");
        })) return false;
        for (const auto& command : commands) {
            const auto id = "command." + std::to_string(command.id);
            const DWORD type = command.id == kApply ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON;
            if (!Control(id.c_str(), L"BUTTON", command.label.c_str(), WS_TABSTOP | type, command.id)) return false;
        }
        return Control("heading", L"STATIC", L"参数分组", 0) &&
            Control("name.label", L"STATIC", L"名称（可输入中文）", 0) &&
            Control("name.input", L"EDIT", L"自适应工作区", WS_TABSTOP | ES_AUTOHSCROLL, 2001, WS_EX_CLIENTEDGE) &&
            Control("value.label", L"STATIC", L"示例数值", 0) &&
            Control("value.input", L"EDIT", L"1.0", WS_TABSTOP | ES_AUTOHSCROLL, 2002, WS_EX_CLIENTEDGE) &&
            Control("option", L"BUTTON", L"显示辅助标记", WS_TABSTOP | BS_AUTOCHECKBOX, 2003) &&
            Control("status", L"STATIC", L"拖动窗口边缘，观察按钮换行及参数分组重排。", SS_LEFTNOWORDWRAP | SS_NOPREFIX);
    }
    native_ui::Node Leaf(const std::string& id, float width, float height) const {
        native_ui::Node item; item.id = id;
        item.measuredMinimum = {width, height}; item.measuredPreferred = {width, height};
        item.hints.grow.width = 1; item.hints.shrink.width = 1;
        return item;
    }
    native_ui::Node Field(const char* id, const char* label, const char* input) const {
        native_ui::Node field; field.id = id;
        field.hints.flow = native_ui::Flow::Column; field.hints.align = 3;
        for (auto& padding : field.hints.padding) padding = 0;
        field.hints.grow.width = 1; field.hints.shrink.width = 1;
        field.children = {Leaf(label, 170, 22), Leaf(input, 170, 30)};
        return field;
    }
    native_ui::Node LayoutTree() const {
        native_ui::Node root; root.id = "workspace";
        root.hints.flow = native_ui::Flow::Column; root.hints.align = 3;
        root.hints.gap[1] = 10;
        for (auto& padding : root.hints.padding) padding = 12;
        native_ui::Node toolbar; toolbar.id = "toolbar";
        toolbar.hints.flow = native_ui::Flow::Wrap; toolbar.hints.gap[0] = 8; toolbar.hints.gap[1] = 8;
        for (auto& padding : toolbar.hints.padding) padding = 0;
        for (const auto& command : commands) toolbar.children.push_back(Leaf("command." + std::to_string(command.id), 124, 32));
        native_ui::Node fields; fields.id = "parameter.group";
        fields.hints.flow = native_ui::Flow::Grid; fields.hints.columns = 2;
        fields.hints.align = 3; fields.hints.gap[0] = 12;
        for (auto& padding : fields.hints.padding) padding = 0;
        fields.children = {Field("name.field", "name.label", "name.input"), Field("value.field", "value.label", "value.input")};
        root.children = {toolbar, Leaf("heading", 170, 24), fields, Leaf("option", 170, 28)};
        auto preview = Leaf("viewport", 170, 100);
        preview.hints.grow.height = 1;
        root.children.push_back(preview); root.children.push_back(Leaf("status", 170, 24));
        return root;
    }
    void Position(int offset) {
        std::vector<native_ui::WindowMove> moves;
        std::vector<std::pair<HWND, bool>> visibility;
        RECT candidateViewport{};
        for (const auto& item : layout.items) {
            RECT rect{Px(item.rect.x), Px(item.rect.y) - offset, Px(item.rect.x + item.rect.width), Px(item.rect.y + item.rect.height) - offset};
            if (item.id == "viewport" && item.visible) candidateViewport = rect;
            if (auto found = controls.find(item.id); found != controls.end()) {
                moves.push_back({found->second, rect});
                bool shown = (GetWindowLongPtrW(found->second, GWL_STYLE) & WS_VISIBLE) != 0;
                if (shown != item.visible) visibility.emplace_back(found->second, item.visible);
            }
        }
        if (native_ui::ApplyWindows(moves) != native_ui::ApplyResult::Applied) {
            Status(L"布局应用失败；库已尝试恢复原位置。");
            return;
        }
        HWND oldFocus = GetFocus();
        bool restoreFocus = false;
        for (const auto& [control, visible] : visibility) {
            if (!visible && control == oldFocus) restoreFocus = true;
            ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
        }
        if (restoreFocus) {
            HWND next = GetNextDlgTabItem(window, oldFocus, FALSE);
            SetFocus(next ? next : window);
        }
        if (!EqualRect(&viewport, &candidateViewport)) {
            InvalidateRect(window, &viewport, FALSE);
            InvalidateRect(window, &candidateViewport, FALSE);
            viewport = candidateViewport;
        }
        if (restoreFocus) RevealFocus();
    }
    void Layout() {
        if (arranging) return; // Changing the standard scrollbar can send WM_SIZE synchronously.
        arranging = true;
        struct Guard { bool& value; ~Guard() { value = false; } } guard{arranging};
        RECT client{}; GetClientRect(window, &client);
        const int bar = GetSystemMetrics(SM_CXVSCROLL);
        const int fullWidth = client.right + ((GetWindowLongPtrW(window, GWL_STYLE) & WS_VSCROLL) ? bar : 0);
        auto tree = LayoutTree();
        layout = native_ui::Arrange(tree, {Dip(fullWidth), Dip(client.bottom)});
        if (Px(layout.content.height) > client.bottom)
            layout = native_ui::Arrange(tree, {Dip(std::max(0, fullWidth - bar)), Dip(client.bottom)});
        SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
        info.nMax = std::max(0, Px(layout.content.height) - 1);
        info.nPage = static_cast<UINT>(client.bottom);
        info.nPos = GetScrollPos(window, SB_VERT);
        Position(SetScrollInfo(window, SB_VERT, &info, TRUE));
    }
    void ScrollTo(int desired) {
        SCROLLINFO info{sizeof(info), SIF_POS};
        const int previous = GetScrollPos(window, SB_VERT);
        info.nPos = desired;
        const int position = SetScrollInfo(window, SB_VERT, &info, TRUE);
        if (position != previous) Position(position);
    }
    void Scroll(UINT action) {
        SCROLLINFO info{sizeof(info), SIF_ALL};
        GetScrollInfo(window, SB_VERT, &info);
        int pos = info.nPos;
        switch (action) {
        case SB_LINEUP: pos -= Px(20); break;
        case SB_LINEDOWN: pos += Px(20); break;
        case SB_PAGEUP: pos -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: pos += static_cast<int>(info.nPage); break;
        case SB_TOP: pos = info.nMin; break;
        case SB_BOTTOM: pos = info.nMax; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = info.nTrackPos; break;
        default: return;
        }
        ScrollTo(pos);
    }
    void Wheel(int delta) {
        wheelRemainder += delta;
        const int clicks = wheelRemainder / WHEEL_DELTA;
        wheelRemainder %= WHEEL_DELTA;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        RECT client{}; GetClientRect(window, &client);
        const int lineHeight = Px(20);
        const UINT pageLines = static_cast<UINT>(client.bottom / lineHeight);
        const int step = lines > pageLines ? client.bottom : static_cast<int>(lines) * lineHeight;
        ScrollTo(GetScrollPos(window, SB_VERT) - clicks * step);
    }
    void RevealFocus() {
        HWND focused = GetFocus();
        if (!IsChild(window, focused)) return;
        RECT client{}, rect{};
        GetClientRect(window, &client); GetWindowRect(focused, &rect);
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&rect), 2);
        const int offset = GetScrollPos(window, SB_VERT);
        if (rect.top < 0) ScrollTo(offset + rect.top);
        else if (rect.bottom > client.bottom) ScrollTo(offset + rect.bottom - client.bottom);
    }
    bool Draw(HDC dc, const RECT& damage) const {
        const int saved = SaveDC(dc);
        if (!saved) return false;
        IntersectClipRect(dc, damage.left, damage.top, damage.right, damage.bottom);
        auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, RGB(240, 242, 245));
        FillRect(dc, &damage, brush);
        RECT visible{};
        if (IntersectRect(&visible, &viewport, &damage)) {
            SetDCBrushColor(dc, RGB(38, 45, 57));
            FillRect(dc, &visible, brush);
            if (applied.guides) {
                SelectObject(dc, GetStockObject(DC_PEN));
                SetDCPenColor(dc, RGB(75, 85, 100));
                const int step = std::max(1, Px(24));
                const int firstX = visible.left + (step - (visible.left - viewport.left) % step) % step;
                const int firstY = visible.top + (step - (visible.top - viewport.top) % step) % step;
                for (int x = firstX; x < visible.right; x += step) {
                    MoveToEx(dc, x, visible.top, nullptr); LineTo(dc, x, visible.bottom);
                }
                for (int y = firstY; y < visible.bottom; y += step) {
                    MoveToEx(dc, visible.left, y, nullptr); LineTo(dc, visible.right, y);
                }
            }
            SelectObject(dc, font);
            SetTextColor(dc, RGB(235, 238, 242)); SetBkMode(dc, TRANSPARENT);
            RECT label = viewport;
            DrawTextW(dc, caption.c_str(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        RestoreDC(dc, saved);
        return true;
    }
    void PaintDamage(HDC dc, const RECT& client, const RECT& damage) {
        HDC memory = background.BeginResizable(dc, client.right, client.bottom, dpi, RGB(240, 242, 245));
        if (!memory || !Draw(memory, damage) || !background.Copy(dc, damage))
            Draw(dc, damage);
    }
    void Paint() {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        if (dc && !IsRectEmpty(&paint.rcPaint)) {
            RECT client{}; GetClientRect(window, &client);
            PaintDamage(dc, client, paint.rcPaint);
        }
        EndPaint(window, &paint);
    }
};
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    auto* host = reinterpret_cast<Workspace*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        host = static_cast<Workspace*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        host->window = window; SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
    }
    if (!host) return DefWindowProcW(window, message, wp, lp);
    try {
        switch (message) {
        case WM_CREATE: return host->Create() ? 0 : -1;
        case WM_SIZE: if (wp != SIZE_MINIMIZED) host->Layout(); return 0;
        case WM_VSCROLL: if (!lp) { host->Scroll(LOWORD(wp)); return 0; } break;
        case WM_MOUSEWHEEL: host->Wheel(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
        case DM_GETDEFID: return MAKELRESULT(kApply, DC_HASDEFID);
        case WM_COMMAND:
            if (HIWORD(wp) == BN_CLICKED) for (const auto& command : host->commands) if (command.id == LOWORD(wp)) { command.invoke(); return 0; }
            return DefWindowProcW(window, message, wp, lp);
        case WM_ERASEBKGND: return 1; // WM_PAINT covers the damage region.
        case WM_PAINT: host->Paint(); return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize = {host->Px(320), host->Px(220)}; return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
        }
    } catch (...) {
        // No C++ exception may unwind through a system window callback.
        PostMessageW(window, WM_CLOSE, 0, 0); return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}
#ifdef TEMPLATE_SELF_TEST
#include "../tests/workspace_checks.inc"
#endif
}
int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR arguments, int show) {
    SetProcessDPIAware(); // Vista+; this template intentionally uses system DPI.
    Workspace host;
    HDC screen = GetDC(nullptr);
    if (screen) { host.dpi = static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)); ReleaseDC(nullptr, screen); }
    if (!host.dpi) host.dpi = 96;
    WNDCLASSW type{}; type.hInstance = module; type.lpszClassName = L"MMS.Template.AdaptiveWorkspace";
    type.lpfnWndProc = Window; type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&type)) return 1;
    RECT outer{0, 0, host.Px(760), host.Px(540)};
    AdjustWindowRectEx(&outer, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, FALSE, WS_EX_CONTROLPARENT);
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = work.right > work.left ? std::min(outer.right - outer.left, work.right - work.left) : outer.right - outer.left;
    const int height = work.bottom > work.top ? std::min(outer.bottom - outer.top, work.bottom - work.top) : outer.bottom - outer.top;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, type.lpszClassName, L"C++ 自适应 UI 模板",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, module, &host);
    if (!window) return 2;
#ifdef TEMPLATE_SELF_TEST
    if (std::wcsstr(arguments, L"--self-test")) {
        bool valid = CheckWorkspace(host);
        DestroyWindow(window);
        return valid ? 0 : 4;
    }
#else
    (void)arguments;
#endif
    ShowWindow(window, show); MSG message{}; int result = 0;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
        if (IsDialogMessageW(window, &message)) {
            if (message.message == WM_KEYDOWN) host.RevealFocus();
        } else {
            TranslateMessage(&message); DispatchMessageW(&message);
        }
    return result < 0 ? 3 : static_cast<int>(message.wParam);
}
