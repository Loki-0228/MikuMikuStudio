#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "../src/app/timeline_gestures.hpp"
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace mikumikustudio;
namespace {
void Require(bool value, const char* what) {
    if (!value) throw std::runtime_error(what);
}

struct Replay {
    MMDApp* app;
    MmsUiGestureEventV1 e{};
    bool send(uint32_t phase, uint32_t gesture, int x, int y, int span = 0, double scale = 1) {
        MmsUiContactV1 contacts[2]{};
        if (phase == MMS_UI_GESTURE_BEGIN) ++e.sequenceId;
        const bool pair = span != 0;
        for (unsigned i = 0; i < 1u + pair; ++i) {
            contacts[i].contactId = i + 1;
            contacts[i].clientPx = {double(x + (i ? span : -span)), double(y)};
            contacts[i].phase = phase == MMS_UI_GESTURE_BEGIN || i >= e.contacts.count
                ? MMS_UI_CONTACT_DOWN : phase == MMS_UI_GESTURE_END ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
        }
        e.phase = phase;
        e.gesture = gesture;
        e.scale = scale;
        e.contacts = {contacts, 1u + pair, sizeof(MmsUiContactV1), 1};
        return TimelineGesture(app, e);
    }
};
}

int main() try {
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof(app->state));
    app->MainWindow() = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1200, 900,
                                         nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Require(app->MainWindow() != nullptr, "create hidden main client");
    app->CameraMode() = 1;
    app->SidebarWidth() = 460;
    app->TimelineStartFrame() = 20;
    app->CurrentFrame() = 22;
    const auto layout = MainPanelLayout(app.get(), 900);
    const auto hit = layout.TimelineHits(app->SidebarWidth());
    const int grid = hit.grid.top + 35, ruler = hit.ruler.top + 5;
    Require(TimelineGestureHit(app.get(), 133, ruler) && TimelineGestureHit(app.get(), 46, grid),
            "ruler and tracks accept input");
    Require(!TimelineGestureHit(app.get(), hit.grid.right, grid) &&
            !TimelineGestureHit(app.get(), hit.grid.left, grid) &&
            !TimelineGestureHit(app.get(), 140, hit.ruler.bottom), "leave scrollbars, grip and separator alone");
    Replay route{app.get()};
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 141, ruler) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_TAP, 141, ruler) &&
            app->CurrentFrame() == 23, "tap seeks");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 141, ruler) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 195, ruler) &&
            timeline_navigation::scrubOwner == app.get() && timeline_navigation::scrubFrame == 27 &&
            app->CurrentFrame() == 23 &&
            route.send(MMS_UI_GESTURE_CANCEL, 0, 195, ruler) && app->CurrentFrame() == 23,
            "cancelled scrub must not seek");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 141, ruler) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_DRAG, 195, ruler) &&
            app->CurrentFrame() == 27 && app->TimelineStartFrame() == 20, "scrub preserves first frame");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 200, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 239, grid) &&
            app->TimelineStartFrame() == 17 && route.send(MMS_UI_GESTURE_CANCEL, 0, 239, grid) &&
            app->TimelineStartFrame() == 20, "grid pans and rolls back");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 171, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, 0, 210, grid, 39) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_PAN, 236, grid, 39) &&
            app->TimelineStartFrame() == 18, "two fingers translate together");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 171, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, 0, 210, grid, 39) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_PINCH, 210, grid, 78, 2) &&
            layout.FramePitch() == 26 && app->TimelineStartFrame() == 22 &&
            route.send(MMS_UI_GESTURE_CANCEL, 0, 210, grid, 78) &&
            app->TimelineStartFrame() == 18 && layout.FramePitch() == 13, "pinch preserves center and cancels");
    auto model = std::make_unique<mdl::ModelRecord>();
    model->boneListRows = 30;
    model->boneListPos = 6;
    app->CameraMode() = 0;
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 50, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 39, grid - 42) &&
            model->boneListPos == 9 && app->TimelineStartFrame() == 18 &&
            route.send(MMS_UI_GESTURE_CANCEL, 0, 39, grid - 42) && model->boneListPos == 6,
            "tracks scroll by whole rows and roll back");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 50, grid) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_DRAG, 50, -1000) &&
            model->boneListPos == 28, "model scroll clamps at last row");
    app->CameraMode() = 1;
    app->ModelSlot(0) = nullptr;
    mdl::AccessoryRecord objects[3]{};
    for (int i = 0; i < 3; ++i) app->AccessorySlot(i) = objects + i;
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 50, grid) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_DRAG, 50, grid - 42) &&
            app->DisplayObjectListScrollPosition() == 2, "global scroll uses the accessory list");
    for (int i = 0; i < 3; ++i) app->AccessorySlot(i) = nullptr;
    app->DisplayObjectListScrollPosition() = 0;
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 174, ruler) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 220, ruler) &&
            route.send(MMS_UI_GESTURE_UPDATE, 0, 250, grid, 30) &&
            !timeline_navigation::scrubOwner &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_PAN, 276, grid, 30) &&
            app->TimelineStartFrame() == 16, "second contact suppresses scrub and rebases navigation");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 200, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 239, grid), "begin stale-view test");
    timeline_scroll::Set(*app, 9);
    Require(!route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_DRAG, 200, grid) &&
            app->TimelineStartFrame() == 9, "stale gesture cannot overwrite a newer owner");
    app->PlaybackActive() = 1;
    Require(!TimelineGestureHit(app.get(), 200, grid), "no timeline input during playback");
    app->PlaybackActive() = 0;
    app->hiddenWorkspaceRegions = 1;
    Require(!TimelineGestureHit(app.get(), 200, grid), "hidden timeline");
    app->hiddenWorkspaceRegions = 0;
    Require(app->CurrentFrame() == 27 && !app->state.sceneModified, "navigation does not move playback or modify the project");
    app->timelineNameWidthDesign = 122;
    const auto wider = MainPanelLayout(app.get(), 900);
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 171, grid) &&
            route.send(MMS_UI_GESTURE_UPDATE, 0, 210, grid, 39) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_PINCH, 210, grid, 78, 2) &&
            wider.FramePitch() == 26 && wider.FrameColumns(460) == 13 && wider.FrameOrigin() == 126 &&
            wider.FrameColumn(177) == 1 && wider.FrameColumn(178) == 2, "committed zoom changes native hit columns");
    app->TimelineStartFrame() = -10;
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 178, ruler) &&
            route.send(MMS_UI_GESTURE_END, MMS_UI_GESTURE_TAP, 178, ruler) &&
            app->CurrentFrame() == -8, "signed seek after zoom and name resize");
    auto renderer = std::make_unique<D3DRenderer>();
    renderer->screenWidth = 520;
    renderer->screenHeight = 320;
    app->Renderer() = renderer.get();
    app->PanelDC() = CreateCompatibleDC(nullptr);
    app->PanelBitmap() = CreateBitmap(520, 320, 1, 32, nullptr);
    app->PanelSpareBitmap() = CreateBitmap(520, 320, 1, 32, nullptr);
    Require(app->PanelDC() && app->PanelBitmap() && app->PanelSpareBitmap(), "create native panel bitmaps");
    auto old = SelectObject(app->PanelDC(), app->PanelBitmap());
    app->state.jointLineMap[0] = -1;
    app->state.themeColors[30] = RGB(190, 100, 10);
    PaintTimelineKeys(app.get());
    Require(GetPixel(app->PanelDC(), 178, 100) == app->state.themeColors[30] &&
            app->state.timelineScrollNPage == wider.FrameColumns(460), "native grid repaint and scrollbar use the committed pitch");
    Require(route.send(MMS_UI_GESTURE_BEGIN, 0, 178, ruler) &&
            route.send(MMS_UI_GESTURE_UPDATE, MMS_UI_GESTURE_DRAG, 230, ruler) &&
            GetPixel(app->PanelDC(), 230, 100) == app->state.themeColors[30] &&
            app->CurrentFrame() == -8 && route.send(MMS_UI_GESTURE_CANCEL, 0, 230, ruler) &&
            GetPixel(app->PanelDC(), 178, 100) == app->state.themeColors[30],
            "preview paints a temporary frame line and restores it without a seek");
    SelectObject(app->PanelDC(), old);
    DeleteObject(app->PanelBitmap());
    DeleteObject(app->PanelSpareBitmap());
    DeleteDC(app->PanelDC());
    DestroyWindow(app->MainWindow());
    std::cout << "PASS native timeline navigation\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
