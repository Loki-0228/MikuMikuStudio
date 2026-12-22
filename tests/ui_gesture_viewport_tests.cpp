#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include "../src/app/viewport_gestures.hpp"
#include "ui_gesture_triangle.hpp"
#include "../src/plugins/ui_gesture_recognizer.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace mikumikustudio {
void ConsumeRightButtonDrag(MMDApp* app);
}

using namespace mikumikustudio;
namespace {
int failures;
void Check(bool condition, const char* name) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", name);
    failures += !condition;
}
bool Near(double a, double b) { return std::abs(a - b) < .001; }

struct Input {
    MMDApp* app;
    mms_gesture::Recognizer recognizer;
    MmsUiGestureEventV1 event{};
    MmsUiContactV1 points[2]{};
    bool Send(uint32_t phase, int x, int y, int x2 = -1, int y2 = -1) {
        if (phase == MMS_UI_GESTURE_BEGIN) { ++event.sequenceId; event.contacts = {}; }
        const auto oldCount = event.contacts.count;
        event.contacts = {points, x2 < 0 ? 1u : 2u, sizeof(points[0]), 1};
        event.source = MMS_UI_GESTURE_SOURCE_TOUCH;
        event.phase = phase;
        event.timeUs += 16000;
        for (unsigned i = 0; i < event.contacts.count; ++i) {
            auto& c = points[i];
            c.contactId = i + 1;
            c.phase = i >= oldCount ? MMS_UI_CONTACT_DOWN :
                phase == MMS_UI_GESTURE_END ? MMS_UI_CONTACT_UP : MMS_UI_CONTACT_MOVE;
            c.clientPx = {double(i ? x2 : x), double(i ? y2 : y)};
            // Simulate 150% with an inset viewport.
            c.localDip = {(c.clientPx.x - 32) / 1.5, (c.clientPx.y - 40) / 1.5};
        }
        return recognizer.update(event, MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_DRAG |
            MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH, 6, 500000) && ViewportGesture(app, event);
    }
};

using gesture_fixture::Triangle;

struct Frame {
    D3DMATRIX world{}, view{}, projection{};
    explicit Frame(MMDApp* app, bool editor = true) {
        ViewportObservation observation;
        if (editor && ReadViewportObservation(app, observation))
            SetupFrameWorldTransform(app, &observation);
        else SetupFrameWorldTransform(app);
        auto* device = app->Renderer()->device;
        device->GetTransform(D3DTS_WORLD, &world);
        device->GetTransform(D3DTS_VIEW, &view);
        device->GetTransform(D3DTS_PROJECTION, &projection);
        if (editor) model_duplicate::RememberViewportCamera(app, world, view, projection);
    }
    bool Same(const Frame& other) const { return !std::memcmp(this, &other, sizeof(*this)); }
};

void Exercise(MMDApp* app, HWND combo, Triangle& front) {
    const auto revision = app->SceneRevision();
    Input input{app};
    const auto initial = Frame(app);
    Check(!ViewportGestureHit(app, 31, 300) && !ViewportGestureHit(app, 480, 264) &&
          ViewportGestureHit(app, 256, 264), "inset viewport excludes letterboxing and right edge");
    MmsUiHudHitV1 hit{};
    Check(PickViewportModel(app, 256, 264, &hit) == 7 && hit.triangle == 0 && hit.projectedMask == 7 &&
          hit.vertex[0] == 2 && hit.vertex[1] == 0 && hit.vertex[2] == 1 &&
          Near(hit.barycentric[0], .25) && Near(hit.barycentric[1], .5) && Near(hit.barycentric[2], .25) &&
          Near(hit.position[2], 0) && Near(hit.normal[2], -1) &&
          Near(hit.projectedPx[1].x, 256) && Near(hit.projectedPx[1].y, app->CameraPerspective() ? 174.4 : 219.2),
          "nearest posed triangle, ordered corners, weights and pixel projection");
    front.material.diffuse[3] = 0;
    Check(PickViewportModel(app, 256, 264) == 2, "alpha-zero material exposes next mesh");
    front.material.diffuse[3] = .5f;
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 256, 264) && input.Send(MMS_UI_GESTURE_END, 256, 264) &&
          SendMessageW(combo, CB_GETCURSEL, 0, 0) == 2, "tap uses the model selector");
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 256, 264) && input.Send(MMS_UI_GESTURE_END, 286, 264) &&
          initial.Same(Frame(app)), "drag starting over a mesh cannot orbit or attach a bone");
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 182, 264) &&
          input.Send(MMS_UI_GESTURE_UPDATE, 182, 264, 330, 264) &&
          input.Send(MMS_UI_GESTURE_UPDATE, 294, 320, 442, 320) &&
          input.event.gesture == MMS_UI_GESTURE_PAN && input.event.scale == 1,
          "two parallel fingers are pure pan");
    const auto pan = Frame(app);
    const int offsetRow = app->CameraPerspective() ? 3 : 2;
    Check(Near(pan.projection.m[offsetRow][0], .5) && Near(pan.projection.m[offsetRow][1], -.25) &&
          pan.projection._11 == initial.projection._11 && pan.projection._22 == initial.projection._22 &&
          !std::memcmp(&pan.world, &initial.world, sizeof(pan.world)),
          "parallel pan moves pixels without rotation or scale");
    // Simulate a post-effect overwriting the D3D transform after presentation.
    app->Renderer()->device->SetTransform(D3DTS_PROJECTION, &initial.projection);
    Check(PickViewportModel(app, 256, 264) == -1 && PickViewportModel(app, 368, 320, &hit) == 7 &&
          Near(hit.projectedPx[1].x, 368), "HUD and Alt ray use the captured editor projection");
    Check(input.Send(MMS_UI_GESTURE_CANCEL, 294, 320, 442, 320) && initial.Same(Frame(app)),
          "cancelling pan restores all three D3D transforms");
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 192, 264, 320, 264) &&
          input.Send(MMS_UI_GESTURE_END, 160, 320, 416, 320), "combined pan and pinch completes");
    const auto zoom = Frame(app);
    Check(Near(zoom.projection._11, 2 * initial.projection._11) &&
          Near(zoom.projection.m[offsetRow][0], 1.0 / 7) && Near(zoom.projection.m[offsetRow][1], -.25) &&
          initial.Same(Frame(app, false)), "pinch anchored at contact centroid is excluded from output");
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 68, 85) && input.Send(MMS_UI_GESTURE_UPDATE, 113, 115) &&
          !zoom.Same(Frame(app)) && input.Send(MMS_UI_GESTURE_CANCEL, 113, 115) && zoom.Same(Frame(app)),
          "empty-space drag orbits and cancel returns to committed zoom");
    const auto yawBefore = app->CameraYaw(), pitchBefore = app->CameraPitch();
    const auto inputActiveBefore = app->ViewportInputActive();
    const auto rightButtonBefore = app->state.rightMouseButtonState;
    const auto prevMouseX = app->PreviousMouseX(), prevMouseY = app->PreviousMouseY();
    const auto mouseX = app->MouseX(), mouseY = app->MouseY();
    app->ViewportInputActive() = 1;
    app->state.rightMouseButtonState = 3;
    app->PreviousMouseX() = 200;
    app->PreviousMouseY() = 200;
    app->MouseX() = 225;
    app->MouseY() = 210;
    ConsumeRightButtonDrag(app);
    const auto afterRightDrag = Frame(app);
    ViewportObservation kept{};
    Check(ReadViewportObservation(app, kept) &&
          Near(afterRightDrag.projection._11, zoom.projection._11) &&
          Near(afterRightDrag.projection.m[offsetRow][0], zoom.projection.m[offsetRow][0]) &&
          Near(afterRightDrag.projection.m[offsetRow][1], zoom.projection.m[offsetRow][1]) &&
          app->CameraYaw() != yawBefore && app->CameraPitch() != pitchBefore,
          "right-click orbit preserves touchpad pan and zoom");
    app->CameraYaw() = yawBefore;
    app->CameraPitch() = pitchBefore;
    app->ViewportInputActive() = inputActiveBefore;
    app->state.rightMouseButtonState = rightButtonBefore;
    app->PreviousMouseX() = prevMouseX;
    app->PreviousMouseY() = prevMouseY;
    app->MouseX() = mouseX;
    app->MouseY() = mouseY;
    // Simulate an external authored camera change (e.g. keyframe/preset)
    // invalidating the observation, followed by a right-click drag which must
    // not resurrect the stale observation.
    app->CameraYaw() = yawBefore + 0.1f;
    Check(!ReadViewportObservation(app, kept), "external camera edit invalidates observation");
    app->ViewportInputActive() = 1;
    app->state.rightMouseButtonState = 3;
    app->PreviousMouseX() = 200;
    app->PreviousMouseY() = 200;
    app->MouseX() = 210;
    app->MouseY() = 205;
    ConsumeRightButtonDrag(app);
    Check(!ReadViewportObservation(app, kept), "right-click drag does not resurrect invalidated observation");
    app->CameraYaw() = yawBefore;
    app->CameraPitch() = pitchBefore;
    app->ViewportInputActive() = inputActiveBefore;
    app->state.rightMouseButtonState = rightButtonBefore;
    app->PreviousMouseX() = prevMouseX;
    app->PreviousMouseY() = prevMouseY;
    app->MouseX() = mouseX;
    app->MouseY() = mouseY;
    // Re-apply a pinch/pan and verify explicit reset still clears it.
    Check(input.Send(MMS_UI_GESTURE_BEGIN, 192, 264, 320, 264) &&
          input.Send(MMS_UI_GESTURE_END, 160, 320, 416, 320), "re-apply pan and pinch for reset");
    Check(ResetViewportObservation(app) && initial.Same(Frame(app)) && !ResetViewportObservation(app),
          "explicit reset returns to authored view");
    Check(app->CameraYaw() == 0 && app->CameraPitch() == 0 && app->CameraDistance() == -10 &&
          app->ViewOffsetX() == 0 && app->ViewOffsetY() == 0 && app->SceneRevision() == revision &&
          !app->SceneModified(), "gesture never edits camera or project revision");
}
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (!d3dx::Get().Load()) return 2;
    HWND host = CreateWindowW(L"STATIC", L"Gesture test", WS_POPUP,
        0, 0, 640, 820, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 20, 20,
        host, reinterpret_cast<HMENU>(INT_PTR(panel::kMainComboModel)), nullptr, nullptr);
    auto* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!host || !combo || !d3d) return 2;
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = pp.BackBufferHeight = 512;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    auto renderer = std::make_unique<D3DRenderer>();
    if (FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, host, D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                 &pp, &renderer->device))) return 2;
    auto app = std::make_unique<MMDApp>();
    app->state = {};
    g_Block = app.get();
    app->Renderer() = renderer.get();
    app->MainWindow() = host;
    renderer->viewScale = renderer->aspectRatio = 1;
    app->ViewportRect() = {32, 40, 480, 488};
    app->RenderWidth() = app->RenderHeight() = 448;
    app->CameraParentModel() = -1;
    app->CameraDistance() = -10;
    app->CameraFov() = 90;
    auto front = std::make_unique<Triangle>(0.f, 2);
    auto back = std::make_unique<Triangle>(4.f, 1);
    app->ModelSlot(7) = reinterpret_cast<unsigned char*>(&front->model);
    app->ModelSlot(2) = reinterpret_cast<unsigned char*>(&back->model);
    for (const auto label : {L"Camera", L"Back", L"Front"})
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    for (int camera : {0, 1}) for (int ortho : {0, 1}) {
        app->CameraMode() = uint8_t(camera);
        app->CameraPerspective() = uint8_t(ortho);
        app->SelectedModelSlot() = 2;
        SendMessageW(combo, CB_SETCURSEL, camera ? 0 : 1, 0);
        Exercise(app.get(), combo, *front);
    }
    app->ModelSlot(2) = app->ModelSlot(7) = nullptr;
    app->Renderer() = nullptr;
    g_Block = nullptr;
    renderer->device->Release();
    d3d->Release();
    DestroyWindow(host);
    return failures ? 1 : 0;
}

