bool CheckWorkspace(Workspace& host) {
    bool valid = true;
    auto check = [&](bool condition, const char* detail) {
        if (!condition) { std::fprintf(stderr, "FAIL: %s\n", detail); valid = false; }
    };
    auto click = [&](UINT id) { SendMessageW(host.window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); };
    auto bounds = [&](HWND control) {
        RECT rect{}; GetWindowRect(control, &rect);
        MapWindowPoints(nullptr, host.window, reinterpret_cast<POINT*>(&rect), 2);
        return rect;
    };
    auto resize = [&](int width, int height) {
        RECT rect{0, 0, host.Px(static_cast<float>(width)), host.Px(static_cast<float>(height))};
        AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, FALSE, WS_EX_CONTROLPARENT);
        return SetWindowPos(host.window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    };
    for (int width : {900, 340, 900}) {
        check(resize(width, 700), "resize");
        RECT client{}; GetClientRect(host.window, &client);
        std::vector<RECT> geometry{host.viewport};
        for (const auto& [id, control] : host.controls) {
            const RECT rect = bounds(control);
            check(!IsRectEmpty(&rect) && rect.left >= 0 && rect.top >= 0 &&
                rect.right <= client.right && rect.bottom <= client.bottom, "control fits in client");
            for (const auto& previous : geometry) {
                RECT intersection{};
                check(!IntersectRect(&intersection, &previous, &rect), "controls and viewport do not overlap");
            }
            geometry.push_back(rect);
        }
    }
    HWND name = host.controls.at("name.input"), value = host.controls.at("value.input");
    const std::wstring longName(240, L'字');
    SetWindowTextW(name, longName.c_str()); SetWindowTextW(value, L" 2.75 ");
    SendMessageW(host.controls.at("option"), BM_SETCHECK, BST_CHECKED, 0);
    click(kApply);
    check(host.applied.name == longName && host.applied.value == 2.75 && host.applied.guides, "all fields submitted");
    check(host.caption.find(longName) != std::wstring::npos, "preview uses full submitted name");
    const auto validCaption = host.caption;
    for (const wchar_t* invalid : {L"", L"NaN!", L"nan", L"1e9999", L"3.5x"}) {
        SetWindowTextW(value, invalid); click(kApply);
        check(host.applied.value == 2.75 && host.caption == validCaption &&
            Text(host.controls.at("status")).find(L"有效") != std::wstring::npos, "invalid edit preserves submitted state");
    }
    click(kRefresh); check(host.caption == validCaption, "refresh preserves parameters");
    click(kReset);
    check(host.applied.value == 1.0 && !host.applied.guides && host.applied.name == Text(name) &&
        Text(value) == L"1.0" && SendMessageW(host.controls.at("option"), BM_GETCHECK, 0, 0) == BST_UNCHECKED,
        "reset updates model and controls");

    auto tree = host.LayoutTree();
    auto& input = tree.children[2].children[0].children[1];
    input.visible = false;
    SetFocus(name);
    check(GetFocus() == name, "focus edit before hiding");
    for (bool preserve : {true, false}) {
        input.hints.preserveHidden = preserve;
        host.layout = native_ui::Arrange(tree, {900, 700});
        host.Position(0);
        check(!(GetWindowLongPtrW(name, GWL_STYLE) & WS_VISIBLE), "hidden edit is not visible");
        check(GetFocus() != name, "focus leaves a hidden edit");
        const auto rect = bounds(name);
        check((IsRectEmpty(&rect) == FALSE) == preserve, "hidden edit respects reserved space");
    }
    host.Layout();
    check((GetWindowLongPtrW(name, GWL_STYLE) & WS_VISIBLE) != 0, "visible edit is restored");

    for (UINT id = 3000; id < 3005; ++id) {
        check(host.RegisterCommand(id, L"扩展命令", [] {}), "register extension command");
        const auto key = "command." + std::to_string(id);
        check(host.Control(key.c_str(), L"BUTTON", L"扩展命令", WS_TABSTOP | BS_PUSHBUTTON, id) != nullptr,
            "create extension button");
    }
    check(resize(320, 420), "resize extended layout");
    SCROLLINFO info{sizeof(info), SIF_ALL}; GetScrollInfo(host.window, SB_VERT, &info);
    check(info.nMax + 1 > static_cast<int>(info.nPage) && (GetWindowLongPtrW(host.window, GWL_STYLE) & WS_VSCROLL),
        "overflow exposes vertical scrolling");
    SendMessageW(host.window, WM_VSCROLL, SB_BOTTOM, 0);
    RECT client{}; GetClientRect(host.window, &client);
    auto status = bounds(host.controls.at("status"));
    check(status.top >= 0 && status.bottom <= client.bottom, "bottom status is reachable");
    HWND firstButton = host.controls.at("command.1001");
    SetFocus(firstButton); host.RevealFocus();
    auto focusedButton = bounds(firstButton);
    check(focusedButton.top >= 0 && focusedButton.bottom <= client.bottom, "keyboard-focused control scrolls into view");
    SendMessageW(host.window, WM_VSCROLL, SB_TOP, 0);
    check(GetScrollPos(host.window, SB_VERT) == 0, "scroll back to top");
    check(resize(900, 700), "expand extended layout");
    check(!(GetWindowLongPtrW(host.window, GWL_STYLE) & WS_VSCROLL), "scrollbar vanishes when content fits");

    HDC dc = GetDC(host.window);
    native_ui::PanelBuffer scratch;
    HDC surface = scratch.Begin(dc, 96, 96, 0, RGB(1, 2, 3));
    check(surface != nullptr, "paint test surface");
    if (surface) {
        host.viewport = {0, 0, 96, 96};
        const RECT damage{0, 0, 10, 10};
        check(host.Draw(surface, damage) && GetPixel(surface, 0, 2) == RGB(38, 45, 57), "guides off");
        host.applied.guides = true;
        check(host.Draw(surface, damage) && GetPixel(surface, 0, 2) == RGB(75, 85, 100), "guides on");
        check(GetPixel(surface, 11, 2) == RGB(1, 2, 3), "painting stays within damage");
        // A rotated source DC cannot be copied by BitBlt. GDI's direct path must
        // still draw the damaged pixels during the same paint.
        HDC source = host.background.BeginResizable(surface, 96, 96, host.dpi, RGB(240, 242, 245));
        if (source) {
            XFORM rotate{0, 1, -1, 0, 96, 0};
            check(SetGraphicsMode(source, GM_ADVANCED) && SetWorldTransform(source, &rotate), "set copy failure fixture");
            check(!host.background.Copy(surface, damage), "rotated source rejects BitBlt");
            SetPixel(surface, 0, 2, RGB(1, 2, 3));
            host.PaintDamage(surface, host.viewport, damage);
            check(GetPixel(surface, 0, 2) == RGB(75, 85, 100), "copy failure paints directly");
        } else {
            check(false, "copy failure fixture surface");
        }
    }
    ReleaseDC(host.window, dc);
    return valid;
}
