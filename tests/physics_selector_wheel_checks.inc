// Shared by the live settings page and the offline bake engine sheet.
void CheckSelectorWheel(HWND window, HWND combo, int parameter = mikumikustudio::physics_settings_controls::Rate) {
    namespace controls = mikumikustudio::physics_settings_controls;
    const auto slider = GetDlgItem(window, parameter + controls::SliderOffset);
    if (!slider || !combo || SendMessageW(combo, CB_GETCOUNT, 0, 0) < 2) {
        Check(false, "the physics slider and a multi-choice selector are present");
        return;
    }
    const auto center = [](HWND child) {
        RECT r{};
        Check(GetWindowRect(child, &r) != 0, "read current control bounds after page scrolling");
        return MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    };
    const auto tick = SendMessageW(slider, TBM_GETPOS, 0, 0);
    const auto initial = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    SetFocus(combo);
    Check(GetFocus() == combo, "the solver selector received keyboard focus before wheel input");
    wchar_t before[80]{};
    Check(GetDlgItemTextW(window, parameter, before, 80) > 0, "physics slider has a numeric readout");
    for (bool dragging : {false, true}) {
        if (dragging) SetCapture(slider);
        for (UINT message : {WM_MOUSEWHEEL, WM_MOUSEHWHEEL}) {
            for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
                // Start away from the end stop in the direction of the wheel.
                const int selected = delta < 0 ? 0 : 1;
                SendMessageW(combo, CB_SETCURSEL, selected, 0);
                SendMessageW(combo, message, MAKEWPARAM(dragging ? MK_LBUTTON : 0, WORD(delta)),
                             center(dragging ? combo : slider));
                wchar_t after[80]{};
                GetDlgItemTextW(window, parameter, after, 80);
                Check(GetFocus() == combo && GetCapture() == (dragging ? slider : nullptr) &&
                      SendMessageW(combo, CB_GETCURSEL, 0, 0) == selected &&
                      SendMessageW(slider, TBM_GETPOS, 0, 0) == tick && !wcscmp(before, after),
                      dragging ? "focused physics selector ignores wheel during slider capture"
                               : "focused physics selector ignores wheel over the slider");
            }
        }
        if (dragging) ReleaseCapture();
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    SendMessageW(combo, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), center(combo));
    Check(!GetCapture() && GetFocus() == combo && SendMessageW(combo, CB_GETCURSEL, 0, 0) == 1 &&
          SendMessageW(slider, TBM_GETPOS, 0, 0) == tick,
          "wheel on the physics selector switches once after slider capture ends");
    SendMessageW(combo, CB_SETCURSEL, initial, 0);
}
