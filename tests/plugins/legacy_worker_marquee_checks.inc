// Exercise the native range path between press and release. Its top-left
// anchor and preview displacement stay unchanged as the far edge moves.
auto& app = *f.app;
legacy_dispatch_audit::Sample sample{};
struct MarqueeCleanup {
    MMDApp& app;
    MMDApp* previous = g_Block;
    legacy_dispatch_audit::Sample* audit = legacy_dispatch_audit::current;
    ~MarqueeCleanup() {
        legacy_dispatch_audit::current = audit;
        app.SelectionBoxDragging() = 0;
        g_Block = previous;
    }
} cleanup{app};
g_Block = &app;
SetWindowPos(f.window, nullptr, 0, 0, 1200, 820, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
RECT client{};
GetClientRect(f.window, &client);
const auto layout = MainPanelLayout(&app, client.bottom);
f.renderer->screenWidth = client.right;
f.renderer->screenHeight = client.bottom;
app.SelectionBoxDragging() = 1;
app.SelectionBoxAnchorX() = 122;
app.SelectionBoxAnchorY() = 35;
PanelPaint(&app);
SendMessageW(f.window, WM_NULL, 0, 0);
Check(!app.LightKeys()[1].selected && app.state.rowHitBand1[4] == 1, "light at column four must start clear");
const auto scene = app.SceneGeneration(), revision = app.SceneRevision();
const auto frame = app.CurrentFrame();
legacy_dispatch_audit::current = &sample;
const auto move = [&](int x, bool expected) {
    HandleMouseMove(layout.Pixels(x), layout.GridTop() + layout.Pixels(36));
    SendMessageW(f.window, WM_NULL, 0, 0);
    Check(bool(app.LightKeys()[1].selected) == expected && app.SelectionBoxDragging() &&
          app.SelectionBoxAnchorX() == 122 && app.SelectionBoxAnchorY() == 35 &&
          !app.TimelineSelectionChanged() && !negative_frames::NativeDragOffset(&app) &&
          app.SceneGeneration() == scene && app.SceneRevision() == revision && app.CurrentFrame() == frame,
          "native marquee must only change selection marks");
};
move(170, true);
const auto first = sample.workerSnapshots;
const auto start = std::chrono::steady_clock::now();
for (int i = 0; i < 64; ++i) move(170 + !(i & 1), true);
const auto elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now()-start).count();
const auto repeated = sample.workerSnapshots;
move(143, false);
const auto cleared = sample.workerSnapshots;
move(170, true);
const auto restored = sample.workerSnapshots;
app.CtrlModifierState() = 3;
move(170, false);
move(170, false);
app.CtrlModifierState() = 0;
move(170, true);
move(170, true);
Check(sample.workerSnapshots == restored + 2, "same point with new modifiers must publish exactly the two changed marks");
legacy_dispatch_audit::current = cleanup.audit;
WorkerTimeline observed;
std::thread worker([&] {
    recordingTimeline = &observed;
    result = effect.Get()->GetDesc(&description);
    recordingTimeline = nullptr;
});
worker.join();
std::printf("Marquee snapshots first=%u repeated=%u cleared=%u restored=%u observed=%d same-cell=%.3f us/move\n",
            first, repeated, cleared, restored, int(observed.lightSelected), elapsed/64);
Check(first == 1 && repeated == first && cleared == 2 && restored == 3 &&
      observed.marquee && !observed.dragging && observed.lightSelected,
      "the worker must follow native selection changes without recopying for sub-cell motion");
