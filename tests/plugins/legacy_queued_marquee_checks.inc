// Revisit the same four root keys as the stock marquee trace. A synchronous
// getter can run before a posted move, including after dequeue but before
// DispatchMessage. Compare both services at each boundary without sleeping.
{
    auto& app = *f.app;
    Check(!app.ShadowKeys() && !app.GravityKeys(), "marquee fixture needs two unused root tracks");
    struct Tracks {
        MMDApp& app;
        ~Tracks() {
            mdl::KeyPoolDestroy(app.ShadowKeys()); app.ShadowKeys() = nullptr;
            mdl::KeyPoolDestroy(app.GravityKeys()); app.GravityKeys() = nullptr;
        }
    } tracks{app};
    app.ShadowKeys() = mdl::KeyPoolCreate<mdl::SelfShadowKey>(2);
    app.GravityKeys() = mdl::KeyPoolCreate<mdl::GravityKey>(2);
    SetWindowPos(f.window, nullptr, 0, 0, 1200, 820, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT client{};
    GetClientRect(f.window, &client);
    app.SidebarWidth() = 600;
    f.renderer->screenWidth = client.right;
    f.renderer->screenHeight = client.bottom;
    app.state.timelineStartFrame = 0;
    PanelPaint(&app);
    const auto layout = MainPanelLayout(&app, client.bottom);
    const auto point = [&](int x, int y) {
        return MAKELPARAM(layout.Pixels(6) + layout.Pixels(x - 6), layout.GridTop() + layout.Pixels(y - kTimelineGridTop));
    };
    constexpr UINT readMarks = WM_APP + 0x51f;
    const auto origin = point(119, 209), roots = point(106, 167), empty = point(119, 195);
    auto store = plugins::CreateSceneStore(&app);
    SceneClient clientState;
    MmsTimelineApiV1 timeline{};
    Check(store && store->TimelineApi(clientState, timeline) == MMS_OK && timeline.readView, "open mms.timeline for queued input");
    const auto undo = f.history.UndoCount(), redo = f.history.RedoCount();
    const auto observe = [&](const char* phase, LPARAM at, unsigned expected, bool active = true) {
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        MmsTimelineKeyV1 keys[4]{};
        Check(timeline.readView(timeline.context, &view, keys, 4) == MMS_OK && view.keyCount == 4 &&
              view.firstFrame == 0 && view.flags == (active ? MMS_TIMELINE_MARQUEE : 0u) &&
              view.marqueeAnchorX == 113 && view.marqueeAnchorY == 64 && view.previewDelta == 0,
              "queued marquee lost its anchor or started a key move");
        unsigned mask = 0, seen = 0;
        for (const auto& key : keys) {
            Check(key.kind <= MMS_TIMELINE_GRAVITY && key.frame == 0 && key.slot == 0 && key.ownerSlot == UINT32_MAX,
                  "expected only the four global roots");
            seen |= 1u << key.kind;
            if (key.flags & MMS_TIMELINE_SELECTED) mask |= 1u << key.kind;
        }
        const auto legacy = SendMessageW(f.window, readMarks, 0, at);
        std::printf("Queued marquee %s: timeline=%u legacy=%lld\n", phase, mask, static_cast<long long>(legacy));
        Check(seen == 15 && mask == expected && legacy == LRESULT(0x20 | (active ? 16 : 0) | expected),
              "timeline and reference getter disagree with dispatched pointer state");
    };
    SendMessageW(f.window, WM_LBUTTONDOWN, MK_LBUTTON, origin);
    SendMessageW(f.window, WM_MOUSEMOVE, MK_LBUTTON, roots);
    observe("selected", roots, 15);
    SendMessageW(f.window, WM_MOUSEMOVE, MK_LBUTTON, empty);
    observe("cleared", empty, 0);
    Check(PostMessageW(f.window, WM_MOUSEMOVE, MK_LBUTTON, roots) && PostMessageW(f.window, readMarks, 0, roots),
          "queue the return move and a following reference getter");
    observe("pending", empty, 0);
    MSG move{};
    Check(PeekMessageW(&move, f.window, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE) &&
          move.message == WM_MOUSEMOVE && move.lParam == roots && move.wParam == MK_LBUTTON,
          "retrieve exactly the queued return move");
    observe("dequeued", empty, 0);
    DispatchMessageW(&move);
    observe("dispatched", roots, 15);
    MSG follow{};
    Check(PeekMessageW(&follow, f.window, readMarks, readMarks, PM_REMOVE) && follow.message == readMarks &&
          DispatchMessageW(&follow) == 0x3f, "a queued reference getter after the move sees all four roots");
    SendMessageW(f.window, WM_LBUTTONUP, 0, roots);
    observe("released", roots, 15, false);
    Check(!GetCapture() && f.history.UndoCount() == undo && f.history.RedoCount() == redo,
          "queued selection must release capture without changing edit history");
}
