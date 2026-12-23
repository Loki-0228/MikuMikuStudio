// Replace only the digitizer. Send all contacts through the real main window,
// editor gates, presentation geometry, camera transforms and timeline.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "private_host_arguments.hpp"
#include "ui_gesture_source.hpp"
#include "ui_touchpad_device.hpp"
#include "ui_gesture_triangle.hpp"
#include <d3d9.h>
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <mms/ui_hud.h>
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "../src/window/curve_editor_axis.hpp"
#include "../src/app/viewport_gestures.hpp"
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace mikumikustudio::plugins {
bool SetEditorGestureTestSource(MMDApp*, mms_gesture::WindowsSource) noexcept;
}
using namespace mikumikustudio;
#define VERIFY(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)
namespace {
mms_gesture::WindowsFrame frame;
HWND curveCanvas{};
uint32_t Sources() noexcept { return MMS_UI_GESTURE_SOURCE_TOUCH | MMS_UI_GESTURE_SOURCE_TOUCHPAD; }
uint32_t Classify(WPARAM) noexcept { return frame.source; }
bool Multi() noexcept { return true; }
bool Read(HWND root, HWND host, WPARAM, mms_gesture::WindowsFrame& out) noexcept {
    out = frame;
    return root == host && (root == g_Block->MainWindow() || root == curveCanvas);
}
void Send(HWND window, UINT msg, unsigned id, int x, int y, int x2 = 0,
          uint32_t source = MMS_UI_GESTURE_SOURCE_TOUCH) {
    frame.source = source;
    frame.padTranslationPx = {};
    frame.padScale = 1;
    frame.count = x2 ? 2 : 1;
    ++frame.frameId;
    for (unsigned i = 0; i < frame.count; ++i) {
        auto& c = frame.contacts[i];
        c = {};
        c.h = {sizeof(c), 1, 0};
        c.contactId = i + 1;
        c.phase = id == i + 1 && msg == WM_POINTERDOWN ? MMS_UI_CONTACT_DOWN :
                  id == i + 1 && msg == WM_POINTERUP ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
        c.clientPx = {double(i ? x2 : x), double(y)};
    }
    SendMessageW(window, msg, id, MAKELPARAM(id == 2 ? x2 : x, y));
}
void SendPad(HWND window, UINT msg, int x, int y, double dx = 0, double dy = 0, double scale = 1) {
    frame.source = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
    frame.padTranslationPx = {dx, dy};
    frame.padScale = scale;
    frame.count = 2;
    ++frame.frameId;
    // Both contacts have the cursor's position, even when the fingers move.
    for (unsigned i = 0; i < frame.count; ++i) {
        auto& c = frame.contacts[i];
        c = {};
        c.h = {sizeof(c), 1, 0};
        c.contactId = i + 1;
        c.phase = msg == WM_POINTERDOWN ? MMS_UI_CONTACT_DOWN :
                  msg == WM_POINTERUP ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
        c.clientPx = {double(x), double(y)};
    }
    for (unsigned id : {1u, 2u}) SendMessageW(window, msg, id, MAKELPARAM(x, y));
}
void Settle(MMDApp& app) {
    for (int i = 0; i < 4; ++i) {
        MSG msg{};
        for (int j = 0; j < 512 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++j) {
            VERIFY(msg.message != WM_QUIT);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        plugins::Refresh(&app);
    }
}
struct HudProbe {
    MmsUiHudApiV1 api{};
    MmsUiHudHitV1 hit{{sizeof(MmsUiHudHitV1), 1, 0}};
    bool sameHit{};
    uint32_t kind{}, mods{}, action{}, phase{}, source{}, updates{};
    MmsUiGeometryPointV1 anchor{}, center{}, shift{};
    double scale{};
    int wheel{};
    static MmsResult MMS_CALL Input(void* ptr, const MmsUiHudEventV1* e, uint32_t* disposition) {
        auto& p = *static_cast<HudProbe*>(ptr);
        p.kind = e->kind;
        p.mods = e->modifiers;
        p.wheel = e->wheelY;
        if (e->kind == MMS_UI_POINTER_DOWN) {
            p.sameHit = p.api.pick(p.api.context, int(e->clientPx.x), int(e->clientPx.y), &p.hit) == MMS_OK &&
                p.hit.model.id.lo == e->model.id.lo && p.hit.model.id.hi == e->model.id.hi &&
                p.hit.model.generation == e->model.generation && p.hit.revision == e->revision;
        }
        if (e->gesture) {
            p.action = e->gesture->gesture;
            p.phase = e->gesture->phase;
            p.source = e->gesture->source;
            p.anchor = e->clientPx;
            p.center = e->gesture->centerDip;
            p.shift = e->gesture->translationDip;
            p.scale = e->gesture->scale;
            if (p.phase == MMS_UI_GESTURE_UPDATE) ++p.updates;
        }
        *disposition = MMS_UI_INPUT_HANDLED;
        return MMS_OK;
    }
};
void PickWithAlt(MMDApp& app, HWND w, int x, int y, HudProbe& probe) {
    // Only install the test meshes during synchronous input. Never let
    // renderer cleanup or the scene loader take ownership of these records.
    auto source = std::make_unique<gesture_fixture::Triangle>(.75f, 1);
    auto target = std::make_unique<gesture_fixture::Triangle>(.5f, 2);
    VERIFY(!app.ModelSlot(2) && !app.ModelSlot(7));
    struct Restore {
        MMDApp& app;
        uint8_t slot, camera;
        ~Restore() {
            app.SelectedModelSlot() = slot;
            app.CameraMode() = camera;
            for (int i : {2, 7}) {
                plugins::ForgetSceneObject(app.ModelSlot(i));
                app.ModelSlot(i) = nullptr;
            }
        }
    } restore{app, app.SelectedModelSlot(), uint8_t(app.CameraMode())};
    app.ModelSlot(2) = reinterpret_cast<unsigned char*>(&source->model);
    app.ModelSlot(7) = reinterpret_cast<unsigned char*>(&target->model);
    app.CameraMode() = 0;
    app.SelectedModelSlot() = 2;
    source->model.selectedBone = 0;
    source->bone.matWorld[0] = source->bone.matWorld[5] = source->bone.matWorld[10] = 1;
    const auto expected = plugins::SceneObjectIdentity(app.ModelSlot(7));
    const auto revision = app.SceneRevision();
    D3DMATRIX identity{};
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    model_duplicate::RememberViewportCamera(&app, identity, identity, identity);
    BYTE keys[256]{};
    VERIFY(GetKeyboardState(keys));
    const BYTE alt = keys[VK_MENU];
    keys[VK_MENU] = 0x80;
    VERIFY(SetKeyboardState(keys));
    SendMessageW(w, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(x, y));
    keys[VK_MENU] = alt;
    VERIFY(SetKeyboardState(keys));
    VERIFY(probe.kind == MMS_UI_POINTER_DOWN && (probe.mods & MMS_UI_HUD_ALT) && GetCapture() == w);
    SendMessageW(w, WM_SYSKEYUP, VK_MENU, 0);
    SendMessageW(w, WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(x + 20, y));
    VERIFY(probe.kind == MMS_UI_POINTER_MOVE);
    SendMessageW(w, WM_RBUTTONUP, 0, MAKELPARAM(x + 20, y));
    VERIFY(probe.kind == MMS_UI_POINTER_UP && !GetCapture());
    const auto& h = probe.hit;
    VERIFY(probe.sameHit && h.model.id.lo == expected.id.lo && h.model.id.hi == expected.id.hi &&
           h.model.generation == expected.generation && h.revision == revision);
    VERIFY(h.triangle == 0 && h.vertex[0] == 2 && h.vertex[1] == 0 && h.vertex[2] == 1 &&
           h.projectedMask == 7 && int(h.projectedPx[1].x) == x && h.position[2] == .5f);
    VERIFY(app.SelectedModelSlot() == 2 && !source->bone.trans[0] && !source->bone.trans[1] &&
           !source->bone.trans[2] && app.SceneRevision() == revision);
    std::puts("PASS HUD model identity, projected corners and read-only Alt pick");
}
MmsUiHudApiV1 HudApi() {
    using Query = MmsResult (MMS_CALL *)(const char*, uint32_t, uint32_t, uint32_t, void*);
    const auto module = GetModuleHandleW(L"hud-fixture.dll");
    VERIFY(module);
    const auto query = reinterpret_cast<Query>(GetProcAddress(module, "MmsTestQueryService"));
    MmsUiHudApiV1 api{};
    VERIFY(query && query(MMS_UI_HUD_SERVICE, 1, 0, sizeof api, &api) == MMS_OK);
    MmsUiGestureCapsV1 caps{{sizeof caps, 1, 0}};
    VERIFY(api.queryCaps(api.context, 0, &caps) == MMS_OK);
    std::printf("Main window before replay: sources=%u maxContacts=%u\n", caps.sources, caps.maxContacts);
    return api;
}
void ExerciseHud(MMDApp& app, HWND w, int x, int y, const MmsUiHudApiV1& api) {
    static HudProbe probe;
    probe.api = api;
    MmsUiHudBindingV1 binding{{sizeof binding, 1, 0}};
    binding.mouse = MMS_UI_HUD_RIGHT | MMS_UI_HUD_WHEEL;
    binding.flags = MMS_UI_HUD_PICK_MODEL;
    binding.sources = MMS_UI_GESTURE_SOURCE_TOUCH;
    binding.gestures = MMS_UI_GESTURE_PAN;
    binding.onInput = HudProbe::Input;
    binding.user = &probe;
    MmsHandle id{};
    VERIFY(api.bind(api.context, &binding, &id) == MMS_OK);
    const float distance = app.CameraDistance();
    PickWithAlt(app, w, x, y, probe);
    POINT pt{x, y};
    VERIFY(ClientToScreen(w, &pt));
    SendMessageW(w, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(pt.x, pt.y));
    VERIFY(probe.kind == MMS_UI_HUD_MOUSE_WHEEL && probe.wheel == WHEEL_DELTA && app.CameraDistance() == distance);
    const float camBeforeHudX = app.CameraPositionX(), camBeforeHudY = app.CameraPositionY();
    const float offBeforeHudX = app.ViewOffsetX(), offBeforeHudY = app.ViewOffsetY();
    const float distBeforeHud = app.CameraDistance();
    Send(w, WM_POINTERDOWN, 1, x - 30, y);
    Send(w, WM_POINTERDOWN, 2, x - 30, y, x + 30);
    Send(w, WM_POINTERUPDATE, 1, x - 10, y, x + 50);
    VERIFY(probe.action == MMS_UI_GESTURE_PAN);
    Send(w, WM_POINTERUP, 1, x - 10, y, x + 50);
    SendMessageW(w, WM_POINTERUP, 2, 0);
    VERIFY(probe.phase == MMS_UI_GESTURE_END &&
           app.CameraPositionX() == camBeforeHudX && app.CameraPositionY() == camBeforeHudY &&
           app.ViewOffsetX() == offBeforeHudX && app.ViewOffsetY() == offBeforeHudY &&
           app.CameraDistance() == distBeforeHud);
    VERIFY(api.unbind(api.context, id) == MMS_OK);
    std::puts("PASS HUD Alt+right drag, wheel and two-finger pan without native navigation");

    binding.sources = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
    binding.mouse = binding.flags = 0;
    binding.gestures = MMS_UI_GESTURE_DRAG;
    VERIFY(api.bind(api.context, &binding, &id) == MMS_E_UNSUPPORTED);
    binding.gestures = MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH;
    VERIFY(api.bind(api.context, &binding, &id) == MMS_OK);
    probe.updates = 0;
    SendPad(w, WM_POINTERDOWN, x, y);
    VERIFY(probe.source == binding.sources && probe.phase == MMS_UI_GESTURE_BEGIN);
    const auto origin = probe.center;
    SendPad(w, WM_POINTERUPDATE, x, y, 24, -12, 1.5);
    VERIFY(probe.updates == 1 && probe.action == binding.gestures && probe.scale == 1.5);
    VERIFY(probe.anchor.x == x && probe.anchor.y == y && probe.center.x == origin.x && probe.center.y == origin.y);
    using DpiFn = UINT(WINAPI*)(HWND);
    const auto dpi = reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    const double dip = 96.0 / (dpi ? dpi(w) : 96u);
    VERIFY(std::abs(probe.shift.x - 24 * dip) < 1e-6 && std::abs(probe.shift.y + 12 * dip) < 1e-6);
    SendPad(w, WM_POINTERUP, x, y, 24, -12, 1.5);
    VERIFY(probe.phase == MMS_UI_GESTURE_END &&
           app.CameraPositionX() == camBeforeHudX && app.CameraPositionY() == camBeforeHudY &&
           app.ViewOffsetX() == offBeforeHudX && app.ViewOffsetY() == offBeforeHudY &&
           app.CameraDistance() == distBeforeHud);
    VERIFY(api.unbind(api.context, id) == MMS_OK);
    std::puts("PASS touchpad HUD fixed cursor, DIP pan, pinch and one update per frame");
}
void Exercise(MMDApp& app) {
    HWND w = app.MainWindow();
    ShowWindow(w, SW_SHOWNOACTIVATE);
    Settle(app);
    const auto hud = HudApi();
    VERIFY(plugins::SetEditorGestureTestSource(&app, {Sources, Read, Classify, Multi}));
    VERIFY(app.WindowLayoutReady() && !GetCapture());
    const RECT vp = app.ViewportRect();
    const int x = (vp.left + vp.right)/2, y = (vp.top + vp.bottom)/2;
    VERIFY(vp.right - vp.left > 140);
    const uint8_t dirty = app.SceneModified();
    const auto yaw = app.CameraYaw();
    ExerciseHud(app, w, x, y, hud);
    const float startOffX = app.ViewOffsetX(), startOffY = app.ViewOffsetY();
    const float startPosX = app.CameraPositionX(), startPosY = app.CameraPositionY();
    const float startDist = app.CameraDistance();
    Send(w, WM_POINTERDOWN, 1, x - 30, y);
    VERIFY(plugins::UiPointerActive(&app));
    Send(w, WM_POINTERDOWN, 2, x - 30, y, x + 30);
    Send(w, WM_POINTERUPDATE, 1, x - 10, y + 20, x + 50);
    const auto camShiftX = [&] {
        return app.CameraMode() ? (app.CameraPositionX() - startPosX)
                                : (app.ViewOffsetX() - startOffX);
    };
    const auto camShiftY = [&] {
        return app.CameraMode() ? (app.CameraPositionY() - startPosY)
                                : (app.ViewOffsetY() - startOffY);
    };
    VERIFY(camShiftX() < 0 && camShiftY() > 0 && std::abs(app.CameraDistance() - startDist) < 1e-4f);
    Send(w, WM_POINTERUP, 1, x - 10, y + 20, x + 50);
    SendMessageW(w, WM_POINTERUP, 2, 0);
    VERIFY(!plugins::UiPointerActive(&app) && camShiftX() < 0);
    std::puts("PASS viewport two-finger pan and release");
    app.ViewOffsetX() = startOffX; app.ViewOffsetY() = startOffY;
    app.CameraPositionX() = startPosX; app.CameraPositionY() = startPosY;
    app.CameraDistance() = startDist;
    Settle(app);
    SendPad(w, WM_POINTERDOWN, x, y);
    SendPad(w, WM_POINTERUPDATE, x, y, 12, -8);
    SendPad(w, WM_POINTERUPDATE, x, y, 24, -16);
    SendPad(w, WM_POINTERUP, x, y, 24, -16);
    VERIFY(!plugins::UiPointerActive(&app) && std::abs(app.CameraDistance() - startDist) < 1e-4f);
    VERIFY(camShiftX() < 0 && camShiftY() < 0);
    const float pannedX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
    const float pannedY = app.CameraMode() ? app.CameraPositionY() : app.ViewOffsetY();
    SendPad(w, WM_POINTERDOWN, x, y);
    SendPad(w, WM_POINTERUPDATE, x, y, 0, 0, 1.5);
    VERIFY(std::abs(app.CameraDistance() - startDist / 1.5f) < 1e-3f);
    SendMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
    SendPad(w, WM_POINTERUP, x, y, 0, 0, 1.5);
    VERIFY(!plugins::UiPointerActive(&app) &&
           std::abs((app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX()) - pannedX) < 1e-4f &&
           std::abs((app.CameraMode() ? app.CameraPositionY() : app.ViewOffsetY()) - pannedY) < 1e-4f &&
           std::abs(app.CameraDistance() - startDist) < 1e-4f);
    app.ViewOffsetX() = startOffX; app.ViewOffsetY() = startOffY;
    app.CameraPositionX() = startPosX; app.CameraPositionY() = startPosY;
    app.CameraDistance() = startDist;
    std::puts("PASS touchpad viewport cumulative pan, pinch and escape rollback");
    Settle(app);
    RECT client{};
    VERIFY(GetClientRect(w, &client));
    const auto layout = MainPanelLayout(&app, client.bottom);
    const auto hits = layout.TimelineHits(app.SidebarWidth());
    const int tx = hits.grid.left + 36, ty = hits.grid.top + 18;
    const auto pitch = layout.FramePitch(), start = app.CurrentFrame();
    VERIFY(tx + 80 < hits.grid.right);
    const auto first = app.TimelineStartFrame();
    const auto shift = layout.Pixels(2 * pitch);
    Send(w, WM_POINTERDOWN, 1, tx, ty);
    Send(w, WM_POINTERDOWN, 2, tx, ty, tx + 40);
    Send(w, WM_POINTERUPDATE, 1, tx - shift, ty, tx + 40 - shift);
    VERIFY(app.TimelineStartFrame() == first + 2 && layout.FramePitch() == pitch && app.CurrentFrame() == start);
    Send(w, WM_POINTERUP, 1, tx - shift, ty, tx + 40 - shift);
    SendMessageW(w, WM_POINTERUP, 2, 0);
    VERIFY(!plugins::UiPointerActive(&app) && app.TimelineStartFrame() == first + 2);
    std::puts("PASS timeline two-finger pan retains pitch and playhead");
    Settle(app);
    Send(w, WM_POINTERDOWN, 1, tx, ty);
    VERIFY(plugins::UiPointerActive(&app));
    Send(w, WM_POINTERDOWN, 2, tx, ty, tx + 40);
    Send(w, WM_POINTERUPDATE, 2, tx, ty, tx + 80);
    VERIFY(layout.FramePitch() == pitch * 2);
    SendMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
    VERIFY(layout.FramePitch() == pitch && app.TimelineStartFrame() == first + 2 && !plugins::UiPointerActive(&app));
    SendMessageW(w, WM_POINTERUP, 1, 0);
    SendMessageW(w, WM_POINTERUP, 2, 0);
    VERIFY(app.CurrentFrame() == start);
    Settle(app);
    // The first usable pair may already include accumulated motion.
    SendPad(w, WM_POINTERDOWN, tx, ty, -shift);
    VERIFY(app.TimelineStartFrame() == first + 4);
    SendPad(w, WM_POINTERUPDATE, tx, ty, -shift);
    SendPad(w, WM_POINTERUP, tx, ty, -shift);
    VERIFY(!plugins::UiPointerActive(&app) && app.TimelineStartFrame() == first + 4 &&
           layout.FramePitch() == pitch && app.CurrentFrame() == start);
    SendPad(w, WM_POINTERDOWN, tx, ty);
    SendPad(w, WM_POINTERUPDATE, tx, ty, 0, 0, 2);
    VERIFY(layout.FramePitch() == pitch * 2);
    SendMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
    SendPad(w, WM_POINTERUP, tx, ty, 0, 0, 2);
    VERIFY(!plugins::UiPointerActive(&app) && app.TimelineStartFrame() == first + 4 &&
           layout.FramePitch() == pitch && app.CurrentFrame() == start);
    std::puts("PASS touchpad timeline pan, pinch and escape keep playhead");
    Settle(app);
    const int ruler = (hits.ruler.top + hits.ruler.bottom)/2;
    const int target = app.TimelineStartFrame() + layout.FrameColumn(layout.DesignX(tx));
    Send(w, WM_POINTERDOWN, 1, tx, ruler);
    VERIFY(plugins::UiPointerActive(&app));
    Send(w, WM_POINTERUP, 1, tx, ruler);
    VERIFY(!plugins::UiPointerActive(&app) && app.CurrentFrame() == target && target != start);
    VERIFY(app.SceneModified() == dirty && app.CameraYaw() == yaw);
    std::puts("PASS timeline pinch, cancel, signed ruler seek and clean scene");
}

void ExerciseCurve(MMDApp& app) {
    curve_host::Open(&app);
    Settle(app);
    const HWND editor = FindWindowW(L"MikuMikuStudioCurveEditorWindow", nullptr);
    VERIFY(editor && GetWindow(editor, GW_OWNER) == app.MainWindow());
    curveCanvas = GetDlgItem(editor, 1020);
    VERIFY(curveCanvas && IsWindowVisible(curveCanvas));
    const auto axes = [&] {
        CurveEditorAxisState a{};
        VERIFY(SendMessageW(editor, WM_APP + 394, 0, reinterpret_cast<LPARAM>(&a)));
        return a;
    };
    const auto same = [](const auto& a, const auto& b) {
        return a.timeStart == b.timeStart && a.timeEnd == b.timeEnd &&
               a.viewLow == b.viewLow && a.viewHigh == b.viewHigh && a.viewMode == b.viewMode;
    };
    const auto history = [&] {
        std::array<uint64_t, 5> counts{};
        VERIFY(SendMessageW(editor, WM_APP + 397, 0, reinterpret_cast<LPARAM>(counts.data())));
        return counts;
    };
    const auto focus = GetFocus();
    const auto dirty = app.SceneModified();
    const auto playhead = app.CurrentFrame();
    const auto keys = SendMessageW(editor, WM_APP + 303, WPARAM(-1), 0);
    const auto journal = history();
    const auto initial = axes();
    const int x = (initial.plot.left + initial.plot.right) / 2;
    const int y = (initial.plot.top + initial.plot.bottom) / 2;
    const double width = initial.plot.right - initial.plot.left;
    const double height = initial.plot.bottom - initial.plot.top;
    VERIFY(width > 100 && height > 40);
    const auto closeEnough = [](double a, double b) { return std::abs(a - b) < 1e-7; };
    for (auto bar : {initial.timeBar, initial.valueBar}) {
        SendPad(curveCanvas, WM_POINTERDOWN, (bar.left + bar.right)/2, (bar.top + bar.bottom)/2);
        VERIFY(!plugins::UiPointerActive(&app));
    }
    SendPad(curveCanvas, WM_POINTERDOWN, x, y);
    VERIFY(plugins::UiPointerActive(&app));
    SendPad(curveCanvas, WM_POINTERUPDATE, x, y, -12, 6);
    // Playhead refreshes send edit notifications while both contacts are down.
    const HWND field = GetDlgItem(editor, 1024);
    VERIFY(field && SetWindowTextW(field, L"200"));
    SendMessageW(editor, WM_TIMER, 1, 0);
    Settle(app);
    VERIFY(plugins::UiPointerActive(&app) && !same(axes(), initial));
    SendPad(curveCanvas, WM_POINTERUPDATE, x, y, -24, 12);
    SendPad(curveCanvas, WM_POINTERUP, x, y, -24, 12);
    const auto panned = axes();
    VERIFY(!plugins::UiPointerActive(&app) && GetFocus() == focus && !GetCapture());
    VERIFY(closeEnough(panned.timeStart, initial.timeStart + 24 * (initial.timeEnd - initial.timeStart) / width));
    VERIFY(closeEnough(panned.viewLow, initial.viewLow + 12 * (initial.viewHigh - initial.viewLow) / height));
    VERIFY(closeEnough(panned.timeEnd - panned.timeStart, initial.timeEnd - initial.timeStart));
    VERIFY(closeEnough(panned.viewHigh - panned.viewLow, initial.viewHigh - initial.viewLow));
    const int anchor = x - int(width / 5);
    SendPad(curveCanvas, WM_POINTERDOWN, anchor, y);
    SendPad(curveCanvas, WM_POINTERUPDATE, anchor, y, 0, 0, .5);
    const auto zoom = axes();
    VERIFY(closeEnough(zoom.timeEnd - zoom.timeStart, 2 * (panned.timeEnd - panned.timeStart)));
    VERIFY(closeEnough(zoom.viewHigh - zoom.viewLow, 2 * (panned.viewHigh - panned.viewLow)));
    VERIFY(closeEnough(zoom.viewLow + (zoom.viewHigh - zoom.viewLow) * (zoom.plot.bottom - y) / height,
                panned.viewLow + (panned.viewHigh - panned.viewLow) * (panned.plot.bottom - y) / height));
    SendMessageW(field, WM_KEYDOWN, VK_ESCAPE, 0);
    SendPad(curveCanvas, WM_POINTERUP, anchor, y, 0, 0, .5);
    VERIFY(!plugins::UiPointerActive(&app) && same(axes(), panned));
    Send(curveCanvas, WM_POINTERDOWN, 1, x, y);
    Send(curveCanvas, WM_POINTERUPDATE, 1, x - 20, y);
    const auto dragged = axes();
    VERIFY(dragged.timeStart > panned.timeStart);
    Send(curveCanvas, WM_POINTERDOWN, 2, x - 20, y, x + 20);
    VERIFY(same(axes(), dragged));
    Send(curveCanvas, WM_POINTERUPDATE, 1, x - 44, y + 12, x + 16);
    VERIFY(!same(axes(), dragged));
    SendMessageW(editor, WM_CANCELMODE, 0, 0);
    Send(curveCanvas, WM_POINTERUP, 1, x - 44, y + 12, x + 16);
    Send(curveCanvas, WM_POINTERUP, 2, x - 44, y + 12, x + 16);
    VERIFY(!plugins::UiPointerActive(&app) && same(axes(), panned));
    const auto pen = [&](UINT msg, int px) {
        Send(curveCanvas, msg, 1, px, y, 0, MMS_UI_GESTURE_SOURCE_PEN);
    };
    pen(WM_POINTERDOWN, x);
    VERIFY(!plugins::UiPointerActive(&app));  // Select keeps normal pen editing.
    pen(WM_POINTERUP, x);
    const HWND tool = GetDlgItem(editor, 1009);
    const auto setTool = [&](int index) {
        VERIFY(SendMessageW(tool, CB_SETCURSEL, index, 0) == index);
        SendMessageW(editor, WM_COMMAND, MAKEWPARAM(1009, CBN_SELCHANGE), reinterpret_cast<LPARAM>(tool));
    };
    setTool(1);
    pen(WM_POINTERDOWN, x);
    pen(WM_POINTERUPDATE, x - 30);
    VERIFY(plugins::UiPointerActive(&app) && axes().timeStart > panned.timeStart);
    pen(WM_POINTERUP, x - 30);
    VERIFY(!plugins::UiPointerActive(&app) && axes().timeStart > panned.timeStart);
    setTool(0);
    VERIFY(SendMessageW(editor, WM_APP + 303, WPARAM(-1), 0) == keys && history() == journal);
    const HWND mode = GetDlgItem(editor, 1007);
    VERIFY(SendMessageW(mode, CB_SETCURSEL, 1, 0) == 1);
    SendMessageW(editor, WM_COMMAND, MAKEWPARAM(1007, CBN_SELCHANGE), reinterpret_cast<LPARAM>(mode));
    const auto speed = axes();
    VERIFY(speed.viewMode == 1);
    SendPad(curveCanvas, WM_POINTERDOWN, x, y, -9, 10);
    VERIFY(!same(axes(), speed));
    SendMessageW(curveCanvas, WM_POINTERCAPTURECHANGED, 1, 0);
    VERIFY(!plugins::UiPointerActive(&app) && same(axes(), speed));
    SendPad(curveCanvas, WM_POINTERDOWN, x, y);
    SendPad(curveCanvas, WM_POINTERUPDATE, x, y, -10, 8);
    VERIFY(axes().viewLow > speed.viewLow);
    SendPad(curveCanvas, WM_POINTERUP, x, y, -10, 8);
    VERIFY(!plugins::UiPointerActive(&app) && app.CurrentFrame() == playhead && app.SceneModified() == dirty);
    SendPad(curveCanvas, WM_POINTERDOWN, x, y);
    VERIFY(plugins::UiPointerActive(&app));
    curve_editor::CloseOwned(app.MainWindow());
    curveCanvas = nullptr;
    VERIFY(!IsWindow(editor) && !plugins::UiPointerActive(&app));
    std::puts("PASS native curve editor pan, pinch, touch, pen tools, speed axis, cancellation and unchanged history");
}

// A hidden desktop can lack a usable DX12 device. Reproduce the native
// windows' hit testing and styles there, without changing the renderer.
HWND PresentationChild(HWND parent, const wchar_t* name, RECT bounds) {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        return DefWindowProcW(w, msg, wp, lp);
    };
    VERIFY(RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
    auto child = CreateWindowExW(WS_EX_NOACTIVATE, name, nullptr, WS_CHILD | WS_VISIBLE,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        parent, nullptr, wc.hInstance, nullptr);
    VERIFY(child && IsWindowVisible(child));
    return child;
}

POINTER_TOUCH_INFO padSamples[2]{};
POINTER_TOUCH_INFO padHistory[10][2]{};
int historyReads{};
POINT padCursor{};
int cursorReads{};
BOOL WINAPI ReadPadCursor(POINT* out) {
    ++cursorReads;
    *out = padCursor;
    return TRUE;
}
BOOL WINAPI ReadPadHistory(UINT32 id, UINT32* rows, UINT32* count, POINTER_TOUCH_INFO* out) {
    if (*rows < 10 || *count != 2 || id < 1 || id > 2) return FALSE;
    ++historyReads;
    *rows = 10;
    for (unsigned i = 0; i < 10; ++i)
        for (unsigned j = 0; j < 2; ++j) out[i * 2 + j] = padHistory[i][j];
    return TRUE;
}
BOOL WINAPI ReadPad(UINT32 id, UINT32* count, POINTER_TOUCH_INFO* out) {
    if (*count < 2 || id < 1 || id > 2) return FALSE;
    out[0] = padSamples[0];
    out[1] = padSamples[1];
    *count = 2;
    return TRUE;
}

// Leave the cursor and keyboard focus alone. The only substituted system
// input is the device sample, before decoding and gesture recognition.
void ExerciseDevicePan(MMDApp& app, POINT screen) {
    const auto device = gesture_fixture::FindTouchpad();
    TOUCHPAD_PARAMETERS_V1 prefs{};
    prefs.versionNumber = TOUCHPAD_PARAMETERS_VERSION_1;
    if (!device || !SystemParametersInfoW(0xAE, sizeof prefs, &prefs, 0) ||
        !prefs.touchpadActive || !prefs.panEnabled) {
        std::puts("SKIP raw touchpad frames: no active precision touchpad with pan");
        return;
    }
    HWND host = app.MainWindow();
    const auto focus = GetFocus();
    const auto clientScreen = screen;
    VERIFY(LogicalToPhysicalPointForPerMonitorDPI(host, &screen));
    VERIFY(plugins::SetEditorGestureTestSource(&app, {Sources, nullptr, Classify, Multi, ReadPad, ReadPadHistory, ReadPadCursor}));
    frame.source = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
    double original{};
    for (int pass : {0, 1, 2, 3, 4}) {
        for (int step = 0; step <= 11; ++step) {
            // The initial cursor is in the viewport, but virtualized packet
            // coordinates and a later cursor read both miss the viewport.
            padCursor = !step ? clientScreen : POINT{-4096, -4096};
            const auto msg = step == 0 ? WM_POINTERDOWN : step == 11 ? WM_POINTERUP : WM_POINTERUPDATE;
            for (int i = 0; i < 2; ++i) {
                auto& p = padSamples[i].pointerInfo;
                p.pointerType = PT_TOUCHPAD;
                p.sourceDevice = device;
                p.hwndTarget = host;
                p.pointerId = i + 1;
                p.frameId = 100 + pass * 20 + step;
                p.historyCount = 1;
                p.dwTime = 100 + pass * 200 + step * 10;
                p.pointerFlags = POINTER_FLAG_CONFIDENCE | (step == 11 ? POINTER_FLAG_UP :
                    POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                    (step == 0 ? POINTER_FLAG_NEW | POINTER_FLAG_DOWN : POINTER_FLAG_UPDATE));
                p.ptPixelLocation = p.ptPixelLocationRaw = pass == 0 ? screen : POINT{-4096, -4096};
                p.ptHimetricLocation = p.ptHimetricLocationRaw = {3000 + 4000 * i + 90 * (step < 11 ? step : 10), 3000};
            }
            // Pass 3 leaves contact 1 resting on the pad. Its UPDATE on the
            // next frame precedes the second finger's DOWN notification.
            if ((pass == 3 && step == 11) || (pass == 4 && !step))
                padSamples[0].pointerInfo.pointerFlags = POINTER_FLAG_CONFIDENCE | POINTER_FLAG_INRANGE |
                    POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
            // A busy UI thread can dequeue all ten moves in one UPDATE.
            if (pass == 2 && step > 0 && step <= 10) {
                for (int i = 0; i < 2; ++i) padHistory[10 - step][i] = padSamples[i];
                if (step != 10) continue;
                for (auto& c : padSamples) c.pointerInfo.historyCount = 10;
            }
            // Only one message per frame in the first run, alternating IDs.
            // The second run includes both siblings and reuses the IDs.
            const auto send = [&](UINT id) {
                const WORD flags = WORD(padSamples[id - 1].pointerInfo.pointerFlags);
                const auto message = padSamples[id - 1].pointerInfo.pointerFlags & POINTER_FLAG_UPDATE
                    ? WM_POINTERUPDATE : msg;
                SendMessageW(host, message, MAKEWPARAM(id, flags), MAKELPARAM(screen.x, screen.y));
            };
            send(1 + step % 2);
            if (pass) send(2 - step % 2);
            VERIFY(plugins::UiPointerActive(&app) == (step != 11));
        }
        const float shiftX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
        const float shiftY = app.CameraMode() ? app.CameraPositionY() : app.ViewOffsetY();
        std::printf("touchpad replay %d shiftX=%.6f shiftY=%.6f\n", pass, shiftX, shiftY);
        if (!pass) original = shiftX;
        VERIFY(std::abs(shiftX) > .001f && std::abs(shiftY) < .01f);
        VERIFY(std::abs(shiftX - original) < std::abs(original) * .25f + .05f);
        VERIFY(GetFocus() == focus && !GetCapture());
        app.CameraPositionX() = 0; app.CameraPositionY() = 0;
        app.ViewOffsetX() = 0; app.ViewOffsetY() = 0;
    }
    VERIFY(historyReads == 1 && cursorReads == 5);
    VERIFY(plugins::SetEditorGestureTestSource(&app, {Sources, Read, Classify, Multi}));
    std::puts("PASS device-frame touchpad pan via NInput, alternating, paired, coalesced and resting-finger messages");
}

void ExercisePadRestart(MMDApp& app, int x, int y) {
    const auto host = app.MainWindow();
    const auto send = [&](UINT msg, UINT id, UINT a, UINT b, double dx) {
        ++frame.frameId;
        frame.source = MMS_UI_GESTURE_SOURCE_TOUCHPAD;
        frame.count = b ? 2 : 1;
        frame.padTranslationPx = {dx, 0};
        frame.padScale = 1;
        for (UINT i = 0; i < frame.count; ++i) {
            auto& c = frame.contacts[i];
            c = {};
            c.h = {sizeof(c), 1, 0};
            c.contactId = id + i;
            c.phase = i ? b : a;
            c.clientPx = {double(x), double(y)};
        }
        const UINT trigger = id + (msg == WM_POINTERDOWN && b == MMS_UI_CONTACT_DOWN ? 1 : 0);
        SendMessageW(host, msg, trigger, MAKELPARAM(x, y));
    };
    constexpr auto down = MMS_UI_CONTACT_DOWN, move = MMS_UI_CONTACT_MOVE, up = MMS_UI_CONTACT_UP;
    // Lift one finger and replant without a separate UP for the trailing ID.
    // The replant may retain one contact, or start a completely fresh pair.
    const float basePanX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
    float expectedPanX = basePanX;
    UINT id = 10;
    for (UINT i = 0; i < 24; ++i) {
        const bool retained = i % 3 == 2;
        if (i) id += retained ? 1 : 3;
        if (i % 3 == 1) send(WM_POINTERDOWN, id, down, 0, 0);
        send(WM_POINTERDOWN, id, i % 3 == 0 ? down : move, down, 3);
        VERIFY(plugins::UiPointerActive(&app));
        const float midX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
        VERIFY(midX < expectedPanX);
        if (i && !retained) send(WM_POINTERUP, id - 2, up, 0, 0); // delayed old tail
        VERIFY(plugins::UiPointerActive(&app));
        send(WM_POINTERUPDATE, id, move, move, 8);
        send(WM_POINTERUP, id, up, i == 23 ? up : move, 8);
        const float endX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
        VERIFY(!plugins::UiPointerActive(&app) && endX < expectedPanX);
        expectedPanX = endX;
    }
    app.CameraPositionX() = 0; app.ViewOffsetX() = 0;
    std::puts("PASS 24 consecutive pans, staggered starts, delayed or missing tail");
}

void ExercisePresentation(MMDApp& app) {
    using namespace viewport_presentation_windows;
    Settle(app);
    HWND w = app.MainWindow();
    const auto render = [&] {
        updates::FrameScope tick;
        VERIFY(bool(tick));
        return PresentViewportPreview(&app);
    };
    HWND scene{}, background{};
    for (int pass = 0; pass != 3 && D3D12NativeEligible(&app); ++pass) {
        render();
        scene = FindWindowExW(w, nullptr, kNativeScene, nullptr);
        background = FindWindowExW(w, nullptr, kNativeBackground, nullptr);
        if (IsWindowVisible(scene) && IsWindowVisible(background)) break;
        Settle(app);
    }
    const bool native = IsWindowVisible(scene) && IsWindowVisible(background);
    std::printf("Viewport child hit test: %s (%s)\n", native ? "native DX12" : "fixture", D3D12NativeStatus());
    const RECT vp = app.ViewportRect();
    const int x = (vp.left + vp.right) / 2, y = (vp.top + vp.bottom) / 2;
    if (!native) {
        background = PresentationChild(w, kNativeBackground, vp);
        scene = PresentationChild(w, kNativeScene, vp);
    }
    const auto child = [&] {
        return ChildWindowFromPointEx(w, {x, y}, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
    };
    POINT screen{x, y};
    VERIFY(ClientToScreen(w, &screen));
    VERIFY(child() == scene || child() == background);
    for (auto layer : {scene, background})
        VERIFY(SendMessageW(layer, WM_NCHITTEST, 0, MAKELPARAM(screen.x, screen.y)) == HTTRANSPARENT);
    VERIFY(!GetCapture() && !plugins::UiPointerActive(&app));
    const auto focus = GetFocus();
    // Windows can end the entire pair with just one capture notification.
    SendPad(w, WM_POINTERDOWN, x, y);
    VERIFY(plugins::UiPointerActive(&app));
    SendMessageW(w, WM_POINTERCAPTURECHANGED, 1, 0);
    VERIFY(!plugins::UiPointerActive(&app));
    const float prePresX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
    const float prePresY = app.CameraMode() ? app.CameraPositionY() : app.ViewOffsetY();
    SendPad(w, WM_POINTERDOWN, x, y);
    VERIFY(plugins::UiPointerActive(&app));
    SendPad(w, WM_POINTERUPDATE, x, y, 24, -16);
    SendPad(w, WM_POINTERUP, x, y, 24, -16);
    const float postPresX = app.CameraMode() ? app.CameraPositionX() : app.ViewOffsetX();
    const float postPresY = app.CameraMode() ? app.CameraPositionY() : app.ViewOffsetY();
    VERIFY(!plugins::UiPointerActive(&app) && GetFocus() == focus && !GetCapture());
    VERIFY(postPresX < prePresX && postPresY < prePresY);
    if (native) {
        VERIFY(render() && IsWindowVisible(scene) && IsWindowVisible(background));
    }
    app.CameraPositionX() = 0; app.CameraPositionY() = 0;
    app.ViewOffsetX() = 0; app.ViewOffsetY() = 0;
    auto button = CreateWindowExW(0, L"BUTTON", L"Test", WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
        x - 32, y - 12, 64, 24, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    VERIFY(button && SetWindowPos(button, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
    VERIFY(child() == button);
    SendPad(w, WM_POINTERDOWN, x, y);
    VERIFY(!plugins::UiPointerActive(&app));
    SendPad(w, WM_POINTERUPDATE, x, y, 24, -16);
    SendPad(w, WM_POINTERUP, x, y, 24, -16);
    VERIFY(app.CameraPositionX() == 0 && app.CameraPositionY() == 0 &&
           app.ViewOffsetX() == 0 && app.ViewOffsetY() == 0);
    DestroyWindow(button);
    ExerciseDevicePan(app, screen);
    ExercisePadRestart(app, x, y);
    if (!native) {
        DestroyWindow(scene);
        DestroyWindow(background);
    }
    std::puts("PASS touchpad pan through presentation children without click, real button excluded");
}
}
int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 4 || !VerifyHostFixtureDesktop(argc, argv)) return 2;
    auto app = std::make_unique<MMDApp>();
    g_Block = app.get();
    app->state = {};
    app->InitDefaults();
    if (!InitMainWindowAndD3D(app.get(), GetModuleHandleW(nullptr), SW_HIDE)) return 2;
    int result = 0;
    try {
        Exercise(*app);
        ExerciseCurve(*app);
        // The private desktop's D3D9 adapter may be absent from the DXGI
        // enumeration. Use WARP here to exercise the native swap chain.
        EnableD3D12Cpu(true);
        EnableD3D12Native(true);
        plugins::SelectMmeRenderBackend(true);
        ExercisePresentation(*app);
    }
    catch (const std::exception& ex) { std::fprintf(stderr, "FAIL %s\n", ex.what()); result = 1; }
    ShutdownCleanup(app.get());
    g_Block = nullptr;
    if (!result) std::puts("PASS MainWndProc viewport and timeline contacts");
    return result;
}
