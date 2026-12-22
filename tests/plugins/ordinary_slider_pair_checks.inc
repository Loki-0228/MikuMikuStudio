namespace ordinary_timeline_checks {
LRESULT CALLBACK CountSliderWheel(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    if (message == WM_MOUSEWHEEL) {
        ++*reinterpret_cast<unsigned*>(data);
        return 0;
    }
    return DefSubclassProc(hwnd, message, wp, lp);
}
void DetachedSliderWheel(MMDApp& app, plugins::SharedHistory& history) {
    const auto slider = GetDlgItem(app.MainWindow(), panel::kFovSlider);
    RECT rect{};
    Check(slider && GetWindowRect(slider, &rect), "locate the main slider outside the detached viewport");
    POINT origin{app.SidebarWidth()+30, 160};
    Check(ClientToScreen(app.MainWindow(), &origin), "locate an unobstructed viewport area above the bottom sliders");
    // Use the production procedure without reparenting the real viewport controls.
    const auto floating = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP,
        origin.x, origin.y, 200, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    RECT client{};
    Check(floating && GetClientRect(floating, &client), "create an isolated detached viewport target");
    POINT edge{client.right, client.bottom - 1};
    Check(ClientToScreen(floating, &edge), "locate the excluded right edge of the detached viewport");
    const auto previous = SetWindowLongPtrW(floating, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(MicWndProc));
    Check(previous != 0, "install the production detached viewport procedure");
    const auto saved = app.FloatingWindow();
    app.FloatingWindow() = floating;
    const auto distance = app.CameraDistance();
    const auto fov = app.CameraFov();
    const auto undo = history.UndoCount(), redo = history.RedoCount();
    const auto send = [&](LPARAM point) {
        SendMessageW(floating, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), point);
    };
    const auto unchanged = [&] {
        return app.CameraDistance() == distance && app.CameraFov() == fov &&
            history.UndoCount() == undo && history.RedoCount() == redo;
    };
    send(MAKELPARAM((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2));
    Check(unchanged(), "wheel delivered to the detached viewport over the main slider cannot zoom");
    send(MAKELPARAM(edge.x, edge.y));
    Check(unchanged(), "wheel at the excluded detached viewport edge cannot zoom");
    const auto inside = MAKELPARAM(edge.x - 1, edge.y);
    SetCapture(slider);
    send(inside);
    Check(GetCapture() == slider && unchanged() && ui::BlockFloatingWheel(app, floating, inside),
          "main slider capture also protects the detached viewport");
    ReleaseCapture();
    // A docked panel can put a parameter below another child window.
    const auto main = app.MainWindow();
    POINT timeline{app.SidebarWidth() / 2, 180};
    Check(ClientToScreen(main, &timeline), "locate a normal timeline wheel target");
    const auto overList = MAKELPARAM(timeline.x, timeline.y);
    const auto scroll = app.DisplayObjectListScrollPosition();
    const auto z = app.CameraPositionAxis(2);
    for (int id : {panel::kTimelineHScroll, panel::kTimelineVScroll}) {
        const auto bar = GetDlgItem(main, id);
        RECT bounds{};
        Check(bar && GetWindowRect(bar, &bounds), "locate the native timeline scrollbar");
        const auto overBar = MAKELPARAM((bounds.left + bounds.right)/2, (bounds.top + bounds.bottom)/2);
        Check(IsWindowVisible(bar) && !IsRectEmpty(&bounds) && ui::BlockMainWheel(app, main, overBar),
              "hovering the scrollbar cannot trigger timeline or viewport wheel");
        const auto firstFrame = app.state.timelineStartFrame;
        const auto playhead = app.CurrentFrame();
        const auto thumb = GetScrollPos(bar, SB_CTL);
        const auto direct = [&](HWND capture) {
            for (UINT message : {WM_MOUSEWHEEL, WM_MOUSEHWHEEL}) {
                for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
                    SendMessageW(bar, message, MAKEWPARAM(capture ? MK_LBUTTON : 0, WORD(delta)), overBar);
                    Check(GetCapture() == capture && GetScrollPos(bar, SB_CTL) == thumb &&
                          app.state.timelineStartFrame == firstFrame && app.CurrentFrame() == playhead &&
                          app.DisplayObjectListScrollPosition() == scroll && app.CameraPositionAxis(2) == z && unchanged(),
                          "direct scrollbar wheel preserves thumb, timeline, camera, capture and history");
                }
            }
        };
        direct(nullptr);
        SetCapture(bar);
        direct(bar);
        for (int delta : {-WHEEL_DELTA, WHEEL_DELTA}) {
            for (auto position : {overList, inside}) {
                SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(MK_LBUTTON, WORD(delta)), position);
                Check(GetCapture() == bar && ui::BlockMainWheel(app, main, position) && unchanged() &&
                      app.CameraPositionAxis(2) == z && app.DisplayObjectListScrollPosition() == scroll,
                      "captured timeline scrollbar protects list and camera from the wheel");
            }
            send(inside);
            Check(GetCapture() == bar && unchanged() && ui::BlockFloatingWheel(app, floating, inside),
                  "captured timeline scrollbar protects detached zoom");
        }
        ReleaseCapture();
        Check(!ui::BlockMainWheel(app, main, overList) && !ui::BlockFloatingWheel(app, floating, inside),
              "releasing the timeline scrollbar restores list and viewport wheel input");
    }
    const auto dialog = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 120, 50,
        main, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto setting = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD,
        0, 0, 100, 24, dialog, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(dialog && setting && !IsChild(main, setting), "create a slider in an owned popup");
    SetCapture(setting);
    send(inside);
    Check(GetCapture() == setting && unchanged() && ui::BlockFloatingWheel(app, floating, inside),
          "owned settings slider capture also protects the detached viewport");
    ReleaseCapture();
    const auto hover = MAKELPARAM(origin.x+30, origin.y+12);
    Check(!ui::BlockFloatingWheel(app, floating, hover), "the uncovered viewport accepts wheel input before the popup");
    ShowWindow(setting, SW_SHOWNA);
    Check(SetWindowPos(dialog, HWND_TOP, origin.x, origin.y, 0, 0, SWP_SHOWWINDOW|SWP_NOSIZE|SWP_NOACTIVATE) &&
          ui::BlockFloatingWheel(app, floating, hover), "an owned slider above the detached viewport blocks zoom without capture");
    send(hover);
    ShowWindow(dialog, SW_HIDE);
    Check(unchanged() && !ui::BlockFloatingWheel(app, floating, hover),
          "hiding the settings popup restores detached viewport wheel routing");
    // A real hit at screen (0,0) has the same LPARAM as a positionless
    // compatibility message. Check the hit before exercising the fallback below.
    SetFocus(main);
    const auto covered = [&](HWND target, POINT screen) {
        Check(GetFocus() == main && !GetCapture() && WindowFromPoint(screen) == target,
              "the visible popup owns the wheel point while the main window keeps focus");
        const auto where = MAKELPARAM(screen.x, screen.y);
        const bool blocksMain = ui::BlockMainWheel(app, main, where);
        const bool blocksFloating = ui::BlockFloatingWheel(app, floating, where);
        SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), where);
        send(where);
        std::printf("COVERED x=%ld y=%ld main=%d floating=%d\n",
                    screen.x, screen.y, int(blocksMain), int(blocksFloating));
        return blocksMain && blocksFloating && unchanged() && app.CameraPositionAxis(2) == z &&
               app.DisplayObjectListScrollPosition() == scroll && GetFocus() == main && !GetCapture();
    };
    Check(SetWindowPos(dialog, HWND_TOP, -30, -12, 0, 0, SWP_SHOWWINDOW|SWP_NOSIZE|SWP_NOACTIVATE),
          "place a real slider across the screen origin");
    const bool originProtected = covered(setting, {0, 0});
    ShowWindow(setting, SW_HIDE);
    // An owner-drawn surface can contain a range bar without any native slider.
    const auto surface = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 100, 24, dialog, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(surface && SetWindowPos(dialog, HWND_TOP, origin.x, origin.y, 0, 0, SWP_NOSIZE|SWP_NOACTIVATE),
          "place an owner-drawn surface over both viewport targets");
    const bool surfaceProtected = covered(surface, {origin.x+30, origin.y+12});
    Check(originProtected, "a slider at screen zero blocks main and detached wheel input");
    Check(surfaceProtected, "an overlapping owner-drawn panel cannot scroll the underlying viewports");
    SetCapture(surface);
    send(inside);
    SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(MK_LBUTTON, WHEEL_DELTA), inside);
    Check(GetCapture() == surface && unchanged() && ui::BlockMainWheel(app, main, inside) &&
          ui::BlockFloatingWheel(app, floating, inside), "a captured surface protects both viewports outside its bounds");
    ReleaseCapture();
    DestroyWindow(dialog);
    Check(!ui::BlockMainWheel(app, main, hover) && !ui::BlockFloatingWheel(app, floating, hover),
          "closing the overlapping surface restores both viewport wheel routes");
    const auto panelHost = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        app.SidebarWidth() + 20, 160, 160, 50, main, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto nested = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE,
        10, 10, 100, 24, panelHost, nullptr, GetModuleHandleW(nullptr), nullptr);
    POINT over{50, 12}, outside{140, 20};
    Check(panelHost && nested && BringWindowToTop(panelHost) &&
          ClientToScreen(nested, &over) && ClientToScreen(panelHost, &outside),
          "locate a nested parameter and a neighboring point in the viewport");
    const auto thumb = MAKELPARAM(over.x, over.y), clear = MAKELPARAM(outside.x, outside.y);
    SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), thumb);
    SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), thumb);
    Check(unchanged() && ui::BlockMainWheel(app, main, thumb) && !ui::BlockMainWheel(app, main, clear),
          "wheel over a nested slider cannot reach the viewport and adjacent space stays usable");
    SetCapture(nested);
    send(inside);
    Check(GetCapture() == nested && unchanged() && ui::BlockMainWheel(app, main, clear) &&
          ui::BlockFloatingWheel(app, floating, inside),
          "a captured nested slider protects both viewports even outside its bounds");
    ReleaseCapture();
    ShowWindow(nested, SW_HIDE);
    Check(!ui::BlockMainWheel(app, main, thumb), "hiding a nested slider restores wheel routing");
    DestroyWindow(panelHost);
    for (const LPARAM point : {inside, LPARAM{0}}) {
        send(point);
        Check(app.CameraDistance() != distance && app.CameraFov() == fov && history.UndoCount() == undo + 1,
              "detached viewport accepts its last client pixel and positionless wheel messages");
        Command(app, 400);
        Check(app.CameraDistance() == distance && history.UndoCount() == undo,
              "one undo restores the detached viewport zoom");
    }
    app.FloatingWindow() = saved;
    SetWindowLongPtrW(floating, GWLP_WNDPROC, previous);
    DestroyWindow(floating);
}
void OriginSliderWheel(MMDApp& app, plugins::SharedHistory& history) {
    const HWND main = app.MainWindow(), slider = GetDlgItem(main, panel::kFovSlider);
    const auto savedX = app.MouseX();
    const auto distance = app.CameraDistance();
    const auto undo = history.UndoCount();
    const auto tick = SendMessageW(slider, TBM_GETPOS, 0, 0);
    RECT bounds{};
    POINT timeline{app.SidebarWidth()/2, 180};
    Check(GetWindowRect(main, &bounds) && ClientToScreen(main, &timeline) &&
          SetWindowPos(main, nullptr, bounds.left - timeline.x, bounds.top - timeline.y, 0, 0,
                       SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE), "move a timeline cell to screen (0,0)");
    POINT origin{};
    Check(ScreenToClient(main, &origin) && origin.x == app.SidebarWidth()/2 && origin.y == 180 &&
          WindowFromPoint({0, 0}) == main && !ui::BlockMainWheel(app, main, 0),
          "a visible timeline cell owns the wheel at screen (0,0)");
    // The cached point is in the viewport. Only the actual wheel target may scroll.
    app.MouseX() = app.SidebarWidth() + 30;
    SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    const bool stayed = app.CameraDistance() == distance && history.UndoCount() == undo;
    unsigned forwarded = 0;
    Check(SetWindowSubclass(main, CountSliderWheel, 1, reinterpret_cast<DWORD_PTR>(&forwarded)),
          "observe a wheel sent to the focused slider at screen (0,0)");
    SetFocus(slider);
    Check(GetFocus() == slider, "the slider still owns keyboard focus at the origin");
    SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    RemoveWindowSubclass(main, CountSliderWheel, 1);
    const auto realHit = forwarded;
    SetFocus(main);
    app.MouseX() = savedX;
    Check(SetWindowPos(main, nullptr, bounds.left, bounds.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
          "restore the isolated test window");
    Check(SetWindowSubclass(main, CountSliderWheel, 1, reinterpret_cast<DWORD_PTR>(&forwarded)),
          "check the positionless fallback with the origin outside the client");
    SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    RemoveWindowSubclass(main, CountSliderWheel, 1);
    std::printf("ORIGIN timeline=%d forwarded=%u\n", int(stayed), forwarded);
    Check(stayed && realHit == 1 && forwarded == realHit && SendMessageW(slider, TBM_GETPOS, 0, 0) == tick,
          "the real timeline hit overrides cached viewport coordinates and receives the focused slider wheel once");
}
void SliderPairs(MMDApp& app, plugins::SharedHistory& history) {
    ChooseTimeline(app, true);
    Check(history.SetMode(plugins::SharedHistory::RecordingMode::AllOperations) == MMS_OK,
          "record each ordinary parameter edit and each completed drag");
    const HWND main = app.MainWindow();
    BOOL receivesInput = TRUE;
    Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO, &receivesInput, sizeof(receivesInput), nullptr),
          "determine whether the test desktop receives input");
    if (!receivesInput) {
        SetWindowPos(main, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        FlushObjectUi(&app);
        Check(IsWindowVisible(main), "paint the host on the isolated desktop");
        DetachedSliderWheel(app, history);
        OriginSliderWheel(app, history);
    }
    const auto wheel = [&](HWND slider, auto live) {
        const auto id = GetDlgCtrlID(slider);
        const auto position = SendMessageW(slider, TBM_GETPOS, 0, 0);
        const auto initial = live();
        const auto undo = history.UndoCount(), redo = history.RedoCount();
        const auto zoom = app.CameraDistance(), cameraZ = app.CameraPositionAxis(2);
        const auto capture = GetCapture();
        RECT rect{};
        Check(GetWindowRect(slider, &rect) != FALSE, "measure slider in screen coordinates");
        const auto point = MAKELPARAM((rect.left+rect.right)/2,(rect.top+rect.bottom)/2);
        POINT outside{app.SidebarWidth()+30, 180};
        POINT timeline{app.SidebarWidth()/2, 180};
        const bool dragging = capture == slider;
        if (dragging)
            Check(ClientToScreen(main, &outside) && ClientToScreen(main, &timeline) && !PtInRect(&rect, outside) &&
                  ui::BlockMainWheel(app, main, MAKELPARAM(outside.x,outside.y)) &&
                  ui::BlockMainWheel(app, main, MAKELPARAM(timeline.x,timeline.y)),
                  "the captured slider blocks parent wheel routing over both viewport and timeline");
        const auto listPosition = app.DisplayObjectListScrollPosition();
        for (int delta : {-WHEEL_DELTA, WHEEL_DELTA, 60, 60}) {
            SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(delta)), point);
            SendMessageW(slider, WM_MOUSEHWHEEL, MAKEWPARAM(MK_SHIFT, WORD(delta)), point);
            if (GetParent(slider)==main && IsWindowVisible(slider))
                SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(delta)), point);
            if (dragging) {
                SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(MK_LBUTTON, WORD(delta)), MAKELPARAM(outside.x,outside.y));
                SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(MK_LBUTTON, WORD(delta)), MAKELPARAM(timeline.x,timeline.y));
            }
            Check(SendMessageW(slider, TBM_GETPOS, 0, 0) == position && live() == initial &&
                  history.UndoCount() == undo && history.RedoCount() == redo && GetCapture() == capture &&
                  app.DisplayObjectListScrollPosition() == listPosition &&
                  app.CameraDistance() == zoom && app.CameraPositionAxis(2) == cameraZ,
                  "wheel over a slider cannot change the value, zoom, history or capture");
        }
        std::printf("WHEEL id=%d capture=%d unchanged=1\n",id,int(capture==slider));
    };
    const auto run = [&](int editId, int sliderId, const wchar_t* input, int typed, int dragged,
                         bool enter, auto liveTick, double textScale = 1.) {
        const auto edit = GetDlgItem(main, editId);
        const auto slider = GetDlgItem(main, sliderId);
        const auto steps = history.UndoCount();
        const auto read = [&] {
            wchar_t text[64]{};
            GetWindowTextW(edit, text, 64);
            return std::wstring(text);
        };
        const auto check = [&](int tick, unsigned count, const char* phase) {
            const int pos = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
            const auto text = read();
            const auto live = liveTick();
            const auto shown = std::wcstod(text.c_str(), nullptr) * textScale;
            std::printf("PAIR id=%d phase=%s live=%g position=%d readout=%g delta=%lld\n",
                        editId, phase, double(live), pos, shown,
                        static_cast<long long>(history.UndoCount())-static_cast<long long>(steps));
            Check(pos == tick && std::abs(double(live)-tick) < .001 && std::abs(shown-tick) < .001 &&
                  !SendMessageW(edit, EM_GETMODIFY, 0, 0) && history.UndoCount() == steps + count,
                  "live parameter, thumb, numeric text and history agree");
        };
        const auto type = [&](const wchar_t* value) {
            SetFocus(edit);
            Check(edit && slider && GetFocus() == edit, "real numeric field receives focus");
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(value));
            Check(read() == value && SendMessageW(edit, EM_GETMODIFY, 0, 0),
                  "user edit starts with a modified draft");
        };
        type(input);
        if (enter) SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        else SetFocus(slider);
        FlushObjectUi(&app);
        check(typed, 1, enter ? "enter" : "focus");
        const auto scroll = [&](unsigned code) {
            SendMessageW(slider, TBM_SETPOS, TRUE, dragged);
            SendMessageW(main, WM_HSCROLL, MAKEWPARAM(code, dragged), reinterpret_cast<LPARAM>(slider));
        };
        SetFocus(slider);
        wheel(slider, liveTick);
        if (sliderId == panel::kFovSlider) {
            RECT client{}, inputRect{};
            Check(GetClientRect(main, &client) && GetWindowRect(edit, &inputRect),
                  "measure the live bottom strip and numeric field");
            const auto top = MainPanelLayout(&app, client.bottom).bottomTop;
            POINT left{app.SidebarWidth()/2, top}, right{app.SidebarWidth()+20, top};
            POINT field{(inputRect.left+inputRect.right)/2, (inputRect.top+inputRect.bottom)/2};
            Check(ClientToScreen(main, &left) && ClientToScreen(main, &right),
                  "use screen coordinates at the bottom panel boundary");
            const auto cameraZ = app.CameraPositionAxis(2), zoom = app.CameraDistance();
            const auto list = app.DisplayObjectListScrollPosition();
            const auto undo = history.UndoCount(), redo = history.RedoCount();
            for (POINT p : {right, left, field}) {
                for (const HWND target : {main, slider}) {
                    SendMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), MAKELPARAM(p.x,p.y));
                    Check(app.CameraPositionAxis(2) == cameraZ && app.CameraDistance() == zoom &&
                          app.DisplayObjectListScrollPosition() == list && liveTick() == typed &&
                          history.UndoCount() == undo && history.RedoCount() == redo && GetFocus() == slider,
                          "wheel on the bottom strip cannot reach the viewport or timeline");
                }
            }
            unsigned deliveries = 0;
            Check(SetWindowSubclass(main, CountSliderWheel, 1, reinterpret_cast<DWORD_PTR>(&deliveries)),
                  "observe wheel forwarded from a focused trackbar");
            for (int clientX : {app.SidebarWidth()/2, app.SidebarWidth()+20}) {
                POINT p{clientX, 180};
                ClientToScreen(main, &p);
                Check(!ui::BlockMainWheel(app, main, MAKELPARAM(p.x,p.y)),
                      "keyboard focus alone does not block timeline or viewport scrolling");
                SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(p.x,p.y));
            }
            RemoveWindowSubclass(main, CountSliderWheel, 1);
            Check(deliveries == 2 && liveTick() == typed, "wheel follows the pointer to timeline and viewport exactly once");
        }
        SetCapture(slider);
        scroll(TB_THUMBTRACK);
        wheel(slider, liveTick);
        check(dragged, 1, "preview");
        scroll(TB_THUMBPOSITION);
        ReleaseCapture();
        scroll(TB_ENDTRACK);
        FlushObjectUi(&app);
        check(dragged, 2, "release");
        Command(app, 400);
        check(typed, 1, "undo");
        Command(app, 401);
        check(dragged, 2, "redo");
        type(L"1.");
        plugins::RefreshBoundGlobalReadout(app);
        Check(read() == L"1." && SendMessageW(edit, EM_GETMODIFY, 0, 0),
              "ordinary refresh preserves an unfinished numeric draft");
        type(input);
        SetFocus(main);
        FlushObjectUi(&app);
        check(typed, 3, "type-after-drag");
        type(L"");
        SetFocus(main);
        FlushObjectUi(&app);
        check(typed, 3, "reject-empty");

        // Exercise the control's own focus, capture and notification order.
        // The exact adjacent-tick checks above need no pixel-to-tick guess.
        RECT thumb{}, channel{};
        SendMessageW(slider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        SendMessageW(slider, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        const int x = (thumb.left+thumb.right)/2, y = (thumb.top+thumb.bottom)/2;
        const int target = x < (channel.left+channel.right)/2 ? channel.right-2 : channel.left+2;
        SetFocus(edit);
        SendMessageW(slider, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x,y));
        Check(GetCapture()==slider, "the native trackbar owns mouse capture after leaving its numeric edit");
        slider_readout_probe::Spy spy;
        Check(spy.Watch(edit), "observe paint on the captured slider's numeric field");
        int tick = typed;
        const auto follows = [&] {
            return std::abs(double(liveTick())-tick) < .001 &&
                std::abs(std::wcstod(read().c_str(), nullptr)*textScale-tick) < .001;
        };
        for (int to : {x+(target-x)/3, x+2*(target-x)/3, target}) {
            const int previous = tick;
            spy.Clear();
            if (previous == typed) InvalidateRect(edit, nullptr, FALSE);
            SendMessageW(slider, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(to,y));
            tick = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
            const bool dirty = GetUpdateRect(edit, nullptr, FALSE) != FALSE;
            std::printf("TRACK id=%d tick=%d shown=%g visible=%d writes=%u paints=%u pending=%d\n",
                        editId, tick, std::wcstod(read().c_str(), nullptr)*textScale,
                        int(IsWindowVisible(edit)), spy.counts.TextWrites(), spy.counts.paints, int(dirty));
            Check(tick != previous && follows() && history.UndoCount()==steps+3 && GetCapture()==slider,
                  "each intermediate thumb tick reaches both readouts before release");
            if (!receivesInput)
                Check(IsWindowVisible(edit) && !dirty && (previous != typed || spy.counts.paints),
                      "the visible readout paints before the next mouse move, without pumping messages");
        }
        SendMessageW(slider, WM_LBUTTONUP, 0, MAKELPARAM(target,y));
        FlushObjectUi(&app);
        Check(!GetCapture() && follows() && history.UndoCount()==steps+4,
              "native release commits one adjustment at the displayed tick");
        Command(app, 400);
        check(typed, 3, "native-drag-undo");
    };
    run(panel::kFovEdit, panel::kFovSlider, L"63", 63, 81, true, [&] { return app.CameraFov(); });
    for (int lane = 0; lane < 3; ++lane) {
        run(panel::kLightColorEditR + lane, panel::kLightColorSliderR + lane, L"137", 137, 189, false,
            [&] { return app.LightColor()[lane] * 256.; });
        run(panel::kLightDirEditX + lane, panel::kLightDirSliderX + lane, L"-0.53", -53, -52, true,
            [&] { return app.LightDirection()[lane] * 100.; }, 100.);
    }
    run(panel::kSelfShadowRangeEdit, panel::kSelfShadowRangeSlider, L"4321", 4321, 4320, false,
        [&] { return 10000. - double(app.ShadowDistance()) * 100000.; });
    namespace nf = negative_frames;
    Check(nf::RegisterGlobal(&app, nf::Global::Camera, -6) &&
          nf::RegisterGlobal(&app, nf::Global::Light, -6) &&
          nf::RegisterGlobal(&app, nf::Global::Shadow, -6), "register three distinct signed readout targets");
    SeekTimeline(app, 1);
    SeekTimeline(app, -6);
    const auto matches = [&](int edit, int slider, int tick, double scale = 1.) {
        wchar_t text[32]{};
        GetDlgItemTextW(main, edit, text, 32);
        const auto actual = std::wcstod(text, nullptr)*scale;
        const auto position = SendDlgItemMessageW(main, slider, TBM_GETPOS, 0, 0);
        std::printf("SEEK id=%d readout=%g position=%d expected=%d\n",edit,actual,int(position),tick);
        return std::abs(actual-tick) < .001 && position == tick;
    };
    Check(matches(panel::kFovEdit, panel::kFovSlider, 63) &&
          matches(panel::kLightColorEditR, panel::kLightColorSliderR, 137) &&
          matches(panel::kLightDirEditX, panel::kLightDirSliderX, -53, 100.) &&
          matches(panel::kSelfShadowRangeEdit, panel::kSelfShadowRangeSlider, 4321),
          "a negative seek echoes the final evaluated globals instead of the zero-frame fallback");
    SeekTimeline(app, 0);
    Check(history.SetMode(plugins::SharedHistory::RecordingMode::ExplicitOnly) == MMS_OK,
          "exercise ordinary explicit-only adjustments");
    const auto before = history.UndoCount();
    const HWND fov = GetDlgItem(main, panel::kFovEdit);
    SetFocus(fov);
    SendMessageW(fov, EM_SETSEL, 0, -1);
    SendMessageW(fov, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"74"));
    SetFocus(main);
    FlushObjectUi(&app);
    Check(app.CameraFov() == 74 && matches(panel::kFovEdit, panel::kFovSlider, 74) &&
          history.UndoCount() == before, "explicit-only input updates both controls without a history node");
    const auto track = [&](HWND parent, int sliderId, int editId, auto value) {
        const auto slider = GetDlgItem(parent, sliderId);
        const auto edit = GetDlgItem(parent, editId);
        slider_readout_probe::Spy thumb, number;
        Check(thumb.Watch(slider) && number.Watch(edit), "observe additional slider and readout");
        SetCapture(slider);
        const auto notify = [&](unsigned code) {
            SendMessageW(parent, WM_HSCROLL, MAKEWPARAM(code, 0), reinterpret_cast<LPARAM>(slider));
        };
        for (int tick : {53, 52, 87}) {
            SendMessageW(slider, TBM_SETPOS, TRUE, tick);
            thumb.Clear();
            number.Clear();
            InvalidateRect(edit, nullptr, FALSE);
            notify(TB_THUMBTRACK);
            wchar_t text[32]{};
            GetWindowTextW(edit, text, 32);
            const bool painted = IsWindowVisible(edit) && number.counts.paints && !GetUpdateRect(edit, nullptr, FALSE);
            std::printf("EXTRA id=%d tick=%d text=%g thumbWrites=%u painted=%d\n",
                        editId,tick,std::wcstod(text, nullptr),thumb.counts.positions,int(painted));
            Check(std::abs(value()*100.-tick) < .001 && std::abs(std::wcstod(text, nullptr)*100.-tick) < .001 &&
                  !thumb.counts.positions && (receivesInput || painted) && GetCapture()==slider,
                  "additional slider paints the matching hundredth without writing back to its own thumb");
        }
        notify(TB_THUMBPOSITION);
        ReleaseCapture();
        notify(TB_ENDTRACK);
        FlushObjectUi(&app);
        Check(value() == .87f && history.UndoCount()==before, "explicit-only release keeps the last preview");
        RECT handle{}, channel{};
        SendMessageW(slider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&handle));
        SendMessageW(slider, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        const int x = (handle.left+handle.right)/2, y = (handle.top+handle.bottom)/2;
        const int target = (x+channel.left)/2;
        SendMessageW(slider, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x,y));
        number.Clear();
        SendMessageW(slider, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(target,y));
        const auto tick = SendMessageW(slider, TBM_GETPOS, 0, 0);
        wchar_t text[32]{};
        GetWindowTextW(edit, text, 32);
        Check(GetCapture()==slider && tick!=87 && std::abs(double(value())*100.-tick)<.001 &&
              std::abs(std::wcstod(text,nullptr)*100.-tick)<.001 && number.counts.paints &&
              !GetUpdateRect(edit,nullptr,FALSE), "additional native drag paints the new value during capture");
        wheel(slider, value);
        SendMessageW(slider, WM_LBUTTONUP, 0, MAKELPARAM(target,y));
        FlushObjectUi(&app);
        Check(!GetCapture() && std::abs(double(value())*100.-tick)<.001 && history.UndoCount()==before,
              "wheel during drag preserves the latest pointer sample at release");
    };
    if (!receivesInput) {
        const auto volume = GetDlgItem(main, panel::kFrameVolumeSlider);
        wheel(volume, [&]{ return app.FrameNormalization(); });
        SetCapture(volume);
        wheel(volume, [&]{ return app.FrameNormalization(); });
        ReleaseCapture();
        Command(app, 248);
        const auto dialog = app.GroundShadowColorDialog();
        Check(dialog && IsWindowVisible(dialog), "open ground shadow on the non-input desktop");
        const auto shadow = GetDlgItem(dialog, panel::kGroundShadowSlider);
        RECT popup{}, rect{};
        POINT over{app.SidebarWidth()+150, 180};
        Check(GetWindowRect(dialog, &popup) && GetWindowRect(shadow, &rect) && ClientToScreen(main, &over) &&
              SetWindowPos(dialog, HWND_TOP, popup.left+over.x-(rect.left+rect.right)/2,
                           popup.top+over.y-(rect.top+rect.bottom)/2, 0, 0, SWP_NOSIZE|SWP_NOACTIVATE) &&
              GetWindowRect(shadow, &rect) && PtInRect(&rect, over) && !GetCapture(),
              "position the modeless slider above the viewport without capture");
        const auto atShadow = MAKELPARAM(over.x, over.y);
        const auto beforeZoom = app.CameraDistance();
        const auto beforeUndo = history.UndoCount();
        SendMessageW(main, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), atShadow);
        Check(ui::BlockMainWheel(app, main, atShadow) && app.CameraDistance() == beforeZoom &&
              history.UndoCount() == beforeUndo, "a wheel over an owned popup slider cannot zoom the underlying viewport");
        const auto combo = GetDlgItem(main, panel::kInterpCurveCombo);
        const auto selection = SendMessageW(combo, CB_GETCURSEL, 0, 0);
        Check(combo && selection >= 0 && SendMessageW(combo, CB_GETCOUNT, 0, 0) > 1,
              "the main selector has another available item");
        SetFocus(combo);
        for (UINT message : {WM_MOUSEWHEEL, WM_MOUSEHWHEEL}) {
            const WORD direction = selection ? WHEEL_DELTA : WORD(-WHEEL_DELTA);
            SendMessageW(combo, message, MAKEWPARAM(0, direction), atShadow);
            Check(GetFocus() == combo && SendMessageW(combo, CB_GETCURSEL, 0, 0) == selection &&
                  app.CameraDistance() == beforeZoom && history.UndoCount() == beforeUndo,
                  "a focused selector ignores wheel over the modeless slider");
        }
        track(dialog, panel::kGroundShadowSlider, panel::kGroundShadowEdit,
              [&] { return app.ProjectedShadowAmbientIntensity(); });
        wheel(shadow, [&]{ return app.ProjectedShadowAmbientIntensity(); });
        SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        Check(!ui::BlockMainWheel(app, main, atShadow), "closing the owned slider restores viewport wheel routing");
        ChooseTimeline(app, false);
        auto& model = *mdl::Mdl(app.SelectedModel());
        Check(model.morphs && model.morphCount, "loaded model supplies the morph fixture");
        const int index = model.morphCount > 1 ? 1 : 0;
        const auto physics = model.physicsMode;
        if (!index) model.physicsMode = 2;
        for (int lane=0; lane<4; ++lane) {
            const auto selected = model.selectedMorphs[lane];
            model.selectedMorphs[lane] = index;
            plugins::RefreshBoundMorphReadout(app);
            track(main, panel::kMorphSlider0 + 5*lane, panel::kMorphEdit0 + 5*lane,
                  [&] { return model.morphs[index].value; });
            wheel(GetDlgItem(main, panel::kMorphSlider0 + 5*lane), [&]{ return model.morphs[index].value; });
            model.selectedMorphs[lane] = selected;
        }
        model.physicsMode = physics;
    }
    if (!receivesInput) ShowWindow(main, SW_HIDE);
    std::puts("PASS ordinary FOV, six light and self-shadow edit/slider pairs");
}
}
