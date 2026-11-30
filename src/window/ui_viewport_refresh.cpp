// ===========================================================================
// VA 0x0042C810 - main-window D3D viewport refresh
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/rotation_edit.hpp"
#include <Windows.h>
#include <d3d9.h>
#include <dcomp.h>
#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/window_dpi_scope.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/viewport_bounds.hpp"
#include "mikumikustudio/viewport_composition.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "viewport_resize_layers.hpp"
#include "mikumikustudio/viewport_resize_preview.hpp"
#include "../app/device_lost_wait.hpp"

namespace mikumikustudio {
namespace viewport_composition {
namespace {
using Microsoft::WRL::ComPtr;

struct Presentation {
    ComPtr<IDCompositionDesktopDevice> device;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual2> visual;
    const void* owner = nullptr;
    IUnknown* content = nullptr;
    HWND window = nullptr;
    RECT destination{};
    RECT previewBounds{};
    std::uint64_t publication = 0;
    bool previewPlacement = false;

    HRESULT Clear() noexcept {
        if (!target) return S_FALSE;
        const auto contentResult = visual ? visual->SetContent(nullptr) : S_OK;
        const auto rootResult = target->SetRoot(nullptr);
        const auto commitResult = device->Commit();
        visual.Reset();
        target.Reset();
        owner = nullptr;
        content = nullptr;
        window = nullptr;
        destination = {};
        previewPlacement = false;
        ++publication;
        if (FAILED(contentResult)) return contentResult;
        return FAILED(rootResult) ? rootResult : commitResult;
    }

    HRESULT EnsureTarget(HWND parent) noexcept {
        if (!device) {
            static const auto create = []() -> decltype(&DCompositionCreateDevice2) {
                // The compatibility product can still start without DirectComposition.
                auto module = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                return module ? reinterpret_cast<decltype(&DCompositionCreateDevice2)>(
                    GetProcAddress(module, "DCompositionCreateDevice2")) : nullptr;
            }();
            if (!create) return E_NOTIMPL;
            const auto result = create(nullptr, IID_PPV_ARGS(&device));
            if (FAILED(result)) return result;
        }
        if (target) return S_OK;
        auto result = device->CreateTargetForHwnd(parent, FALSE, &target);
        if (FAILED(result)) return result;
        result = device->CreateVisual(&visual);
        if (SUCCEEDED(result)) result = target->SetRoot(visual.Get());
        return result;
    }

    HRESULT Publish(const void* producer, HWND parent, const RECT& bounds, IUnknown* frame) noexcept {
        if (owner && (owner != producer || window != parent)) Clear();
        auto result = EnsureTarget(parent);
        if (SUCCEEDED(result) && previewPlacement) {
            const D2D_MATRIX_3X2_F identity{1, 0, 0, 1, 0, 0};
            result = visual->SetTransform(identity);
            if (SUCCEEDED(result)) result = target->SetRoot(visual.Get());
        }
        if (SUCCEEDED(result) && content != frame) result = visual->SetContent(frame);
        if (SUCCEEDED(result)) result = visual->SetOffsetX(static_cast<float>(bounds.left));
        if (SUCCEEDED(result)) result = visual->SetOffsetY(static_cast<float>(bounds.top));
        const D2D_RECT_F clip{0.0f, 0.0f, static_cast<float>(bounds.right - bounds.left),
            static_cast<float>(bounds.bottom - bounds.top)};
        if (SUCCEEDED(result)) result = visual->SetClip(clip);
        if (SUCCEEDED(result)) result = device->Commit();
        if (FAILED(result)) {
            Clear();
            device.Reset();
            return result;
        }
        owner = producer;
        window = parent;
        content = frame;
        destination = bounds;
        previewPlacement = false;
        ++publication;
        return S_OK;
    }

    bool PlacePreview(const RECT& fitted) noexcept {
        if (previewPlacement && EqualRect(&fitted, &previewBounds)) return true;
        previewPlacement = true;
        HRESULT result;
        if (IsRectEmpty(&fitted)) {
            // Detach only the root. The visual retains the last swapchain
            // image so a divider dragged back from zero can show it again.
            result = target->SetRoot(nullptr);
        } else {
            const double width = destination.right - destination.left;
            const double height = destination.bottom - destination.top;
            const double fitWidth = fitted.right - fitted.left;
            const double fitHeight = fitted.bottom - fitted.top;
            const auto scale = std::min(fitWidth / width, fitHeight / height);
            const D2D_MATRIX_3X2_F transform{float(scale), 0, 0, float(scale),
                float(fitted.left + (fitWidth - width * scale) / 2),
                float(fitted.top + (fitHeight - height * scale) / 2)};
            result = visual->SetOffsetX(0.0f);
            if (SUCCEEDED(result)) result = visual->SetOffsetY(0.0f);
            if (SUCCEEDED(result)) result = visual->SetClip(static_cast<IDCompositionClip*>(nullptr));
            if (SUCCEEDED(result)) result = visual->SetTransform(transform);
            if (SUCCEEDED(result)) result = target->SetRoot(visual.Get());
        }
        if (SUCCEEDED(result)) result = device->Commit();
        if (SUCCEEDED(result)) previewBounds = fitted;
        else Clear();
        return SUCCEEDED(result);
    }
};

Presentation& Current() noexcept {
    static thread_local Presentation value;
    return value;
}
}

HRESULT Set(const void* owner, HWND window, const RECT* destination, IUnknown* content) noexcept {
    if (!owner) return E_INVALIDARG;
    auto& view = Current();
    if (!content) return view.owner == owner ? view.Clear() : S_FALSE;
    if (destination && !view.previewPlacement && view.owner == owner && view.window == window && view.content == content &&
        EqualRect(&view.destination, destination)) return S_OK;
    RECT client{};
    if (!destination || !window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId() ||
        !GetClientRect(window, &client) || !FrameRectWithin(*destination, client)) return E_INVALIDARG;
    return view.Publish(owner, window, *destination, content);
}

void Hide() noexcept { Current().Clear(); }

void HideStale(HWND window, const RECT& viewport) noexcept {
    auto& view = Current();
    if (view.owner && view.window == window && !FrameRectWithin(view.destination, viewport)) view.Clear();
}
}

namespace viewport_resize_layers {
RECT Fit(const RECT& source, const RECT& frame) noexcept {
    const std::int64_t sw = std::int64_t(source.right) - source.left, sh = std::int64_t(source.bottom) - source.top;
    const std::int64_t fw = std::int64_t(frame.right) - frame.left, fh = std::int64_t(frame.bottom) - frame.top;
    if (sw <= 0 || sh <= 0 || fw <= 0 || fh <= 0 ||
        std::max({sw, sh, fw, fh}) > LONG_MAX) return {};
    auto width = fw, height = fh;
    if (fw * sh <= fh * sw) height = std::max<std::int64_t>(1, (fw * sh + sw / 2) / sw);
    else width = std::max<std::int64_t>(1, (fh * sw + sh / 2) / sh);
    const auto left = frame.left + (fw - width) / 2, top = frame.top + (fh - height) / 2;
    return {LONG(left), LONG(top), LONG(left + width), LONG(top + height)};
}

namespace {
constexpr wchar_t layerProperty[] = L"MMS.ViewportResizeLayer";
struct Child {
    HWND window;
    RECT source;
    bool background;
};
enum class Placement { Preview, Live };
struct Frozen {
    HWND parent = nullptr;
    std::vector<Child> children;
    RECT compositionSource{};
    RECT requested{};
    Placement placement = Placement::Preview;
    std::uint64_t publication = 0;
    bool placing = false;
    bool Owns(const Child& child) const noexcept {
        return GetParent(child.window) == parent && GetPropW(child.window, layerProperty) == this;
    }
    bool OwnsComposition() const noexcept {
        const auto& view = viewport_composition::Current();
        return !IsRectEmpty(&compositionSource) && view.window == parent && view.owner &&
               view.publication == publication;
    }
    ~Frozen() {
        for (const auto& child : children)
            if (GetPropW(child.window, layerProperty) == this) RemovePropW(child.window, layerProperty);
    }
};
thread_local std::shared_ptr<Frozen> active;

bool PlaceChild(HWND child, const RECT& bounds) noexcept {
    constexpr UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
    const bool visible = (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
    if (IsRectEmpty(&bounds)) {
        if (!visible) return true;
        return SetWindowPos(child, nullptr, 0, 0, 0, 0,
                            flags | SWP_HIDEWINDOW | SWP_NOSIZE | SWP_NOMOVE) != FALSE;
    }
    RECT current{};
    if (visible && GetWindowRect(child, &current)) {
        MapWindowPoints(nullptr, GetParent(child), reinterpret_cast<POINT*>(&current), 2);
        if (EqualRect(&current, &bounds)) return true;
    }
    return SetWindowPos(child, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                        bounds.bottom - bounds.top, flags | SWP_SHOWWINDOW) != FALSE;
}

RECT ClientFrame(HWND parent, const RECT& frame) noexcept {
    RECT client{}, clipped{};
    if (GetClientRect(parent, &client)) IntersectRect(&clipped, &client, &frame);
    return clipped;
}
}

bool Freeze(HWND parent, const RECT& frame) noexcept {
    if (!parent || GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId()) return false;
    if (active && active->parent == parent) return true;
    if (active) Clear();
    if (active) return false; // Hiding the old layers can start another gesture.
    const WindowDpiScope dpi(parent);
    try {
        auto next = std::make_shared<Frozen>();
        next->parent = parent;
        const auto& view = viewport_composition::Current();
        if (view.window == parent && view.owner && !IsRectEmpty(&view.destination)) {
            next->compositionSource = view.destination;
            next->publication = view.publication;
        }
        bool hasScene = next->OwnsComposition();
        using namespace viewport_presentation_windows;
        for (const auto* name : {kNativeScene, kNativeBackground, kOn12Scene}) {
            for (HWND child = FindWindowExW(parent, nullptr, name, nullptr); child;
                 child = FindWindowExW(parent, child, name, nullptr)) {
                RECT source{}, overlap{};
                if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) || !GetWindowRect(child, &source)) continue;
                MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&source), 2);
                if (IsRectEmpty(&source) || (!IsRectEmpty(&frame) && !IntersectRect(&overlap, &source, &frame))) continue;
                // The tag disappears on destruction. A recycled HWND, even
                // with an identical class and parent, cannot take this lease.
                next->children.push_back({child, source, name == kNativeBackground});
                if (!SetPropW(child, layerProperty, next.get())) { next->children.pop_back(); continue; }
                if (!next->children.back().background) hasScene = true;
            }
        }
        if (!hasScene) return false;
        active = std::move(next);
        return true;
    } catch (...) { return false; }
}

namespace {
bool Place(HWND parent, const RECT& frame, Placement placement) noexcept {
    const auto state = active;
    if (!state || state->parent != parent) return false;
    const WindowDpiScope dpi(parent);
    state->requested = ClientFrame(parent, frame);
    state->placement = placement;
    if (state->placing) return true;
    state->placing = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{state->placing};
    // Moving a child can dispatch another layout synchronously. Apply its
    // latest rectangle after the current SetWindowPos has returned.
    for (;;) {
        const RECT client = state->requested;
        const auto mode = state->placement;
        bool shown = state->OwnsComposition();
        // A live producer restores the original transform when it publishes
        // its next frame. Until then keep displaying the fitted composition.
        if (shown && (mode == Placement::Preview || IsRectEmpty(&client)))
            shown = viewport_composition::Current().PlacePreview(Fit(state->compositionSource, client));
        for (const auto& child : state->children) {
            if (active != state) return false;
            if (mode != state->placement || !EqualRect(&client, &state->requested)) break;
            if (!state->Owns(child)) continue;
            const auto target = mode == Placement::Live || child.background ? client : Fit(child.source, client);
            if (PlaceChild(child.window, target) && !child.background) shown = true;
        }
        if (active != state) return false;
        if (mode == state->placement && EqualRect(&client, &state->requested)) return shown;
    }
}
}

bool Resize(HWND parent, const RECT& frame) noexcept {
    return Place(parent, frame, Placement::Preview);
}

void Restore(HWND parent, const RECT& frame) noexcept {
    // The renderer caches its window rectangle. Restore it before rendering,
    // but retain the source to fit it again if the next frame fails.
    Place(parent, frame, Placement::Live);
}

void Commit() noexcept {
    // The successful producer now owns placement and visibility.
    active.reset();
}

void Clear() noexcept {
    const auto state = std::move(active);
    auto& view = viewport_composition::Current();
    if (!state) {
        // Restore leaves the transformed visual in place until a real Set.
        // An abandoned first render must still be able to release that frame.
        if (view.previewPlacement) view.Clear();
        return;
    }
    if (state->OwnsComposition()) view.Clear();
    for (const auto& child : state->children)
        if (!active && state->Owns(child)) PlaceChild(child.window, {});
}
}

void PicBgOverlayRefresh(MMDApp* app);  // VA 0x00417130
namespace {

struct ScreenVertex {
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
    float u;
    float v;
};
static_assert(sizeof(ScreenVertex) == 28);

void HideStalePresentationWindows(HWND parent, const RECT& frame) {
    if (!parent) return;
    const WindowDpiScope dpi(parent);
    viewport_composition::HideStale(parent, frame);
    using namespace viewport_presentation_windows;
    for (const auto* name : {kNativeScene, kNativeBackground, kOn12Scene}) {
        for (HWND child = FindWindowExW(parent, nullptr, name, nullptr); child;
             child = FindWindowExW(parent, child, name, nullptr)) {
            if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
            RECT bounds{};
            if (GetWindowRect(child, &bounds)) {
                MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&bounds), 2);
                if (FrameRectWithin(bounds, frame)) continue;
            }
            // Flip-model children retain their last frame when Present stops.
            SetWindowPos(child, nullptr, 0, 0, 0, 0,
                         SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
}

struct EditorRefreshCompletion {
    MMDApp* app;
    bool editor;
    ~EditorRefreshCompletion() {
        if (!editor) return;
        FrameEditorViewportRefreshed(app);
        if (viewport_resize_preview::Refresh(app)) return;
        // A scene mutation suppresses frames until it ends, so hiding the
        // preview children now would expose the unpainted window background
        // with no frame able to fill it. The mutation republishes the final
        // layout and the next present repositions the children.
        if (app->SceneMutationInProgress()) return;
        const HWND floating = app->FloatingWindow();
        const bool useFloating = floating && !app->FullscreenMode();
        const RECT frame = FramePresentationRect(app);
        HideStalePresentationWindows(app->MainWindow(), useFloating ? RECT{} : frame);
        HideStalePresentationWindows(floating, useFloating ? frame : RECT{});
    }
};

bool PublishEditorViewport(MMDApp* app,IDirect3DDevice9* device,const D3DVIEWPORT9& viewport) {
    IDirect3DSurface9* target=nullptr;
    D3DSURFACE_DESC desc{};
    HRESULT result=device->GetRenderTarget(0,&target);
    if(SUCCEEDED(result))result=target?target->GetDesc(&desc):E_FAIL;
    if(target)target->Release();
    if(SUCCEEDED(result)){
        // Subtraction avoids wrapping X+Width/Y+Height at the DWORD boundary.
        if(!viewport.Width||!viewport.Height||viewport.X>=desc.Width||viewport.Y>=desc.Height||
            viewport.Width>desc.Width-viewport.X||viewport.Height>desc.Height-viewport.Y)result=D3DERR_INVALIDCALL;
        else result=device->SetViewport(&viewport);
    }
    if(SUCCEEDED(result)){FrameViewportPublished(app);return true;}
    app->ViewportRect()={};
    if(result==D3DERR_DEVICELOST||result==D3DERR_DEVICENOTRESET){
        // The render gate must not hide a lost device indefinitely. Resume
        // already owns Reset, whose successful tail rebuilds this viewport.
        device_lost_wait::ResetScope pending(app);
    }
    return false;
}

}  // namespace

// ===========================================================================
// Camera projection funnel - the single perspective/orthographic builder.
// ===========================================================================
// Original call sites of the perspective build (all five use the same shape:
// fov = cameraFov(0x9F0B4) * 0.01745329238474369, aspect = wrapper+0x3A9D0,
// zn = 1.0f, zf = 100000.0f, then SetTransform(D3DTS_PROJECTION = 3)):
//   447 FOV slider   0x14003ED20..0x14003EE33   (ui_hscroll.cpp)
//   448 FOV edit     0x14005489B..0x140054975   (ui_edit_commit.cpp)
//   camera key seek  0x140059D73..0x140059DEF   (timeline_advance.cpp)
//   viewport refresh 0x1400218B0..0x140021912   (RefreshMainWindowViewport)
//   device init      0x1400379C0..             (d3d_init.cpp, PI/4 seed)
// The per-frame orthographic override (cameraPerspective != 0, byte 0x354)
// is 0x140027E96..0x140027F1F: memset(0), m00 = -2/cameraDistance,
// m11 = aspect*m00, m22 = 0.0013f, m33 = 1.0f, SetTransform(3).
// ===========================================================================

// Perspective matrix of the live camera state into `out` (row-major float[16],
// D3DXMatrixPerspectiveFovLH layout).  Pure: no device required, so the FOV
// data flow is assertable without a window (tests/panel_key_tests.cpp).
bool BuildCameraPerspectiveProjection(const MMDApp* app, float aspect,
                                      float out[16]) {
    if (app == nullptr || out == nullptr || !(aspect > 0.0f)) {
        return false;
    }
    // dbl_52BB20 (0x140132BA8) = 0.01745329238474369, mulss: the original
    // converts degrees to radians in single precision; the two other
    // conversion sites in this file do the same.  (The state member is read directly -
    // CameraFov() has no const overload. Defect B1-07.
    const float fovDegrees = app->state.cameraFov;
    const float fovRadians = fovDegrees * 0.01745329238474369f;
    if (!(fovRadians > 0.0f)) {
        return false;
    }

    auto& api = d3dx::Get();
    if (api.Load()) {
        d3dx::D3DXMATRIXF matrix{};
        // zn = flt_140132984 (1.0f), zf = flt_140132B44 (100000.0f).
        api.perspectiveFovLH(&matrix, fovRadians, aspect, 1.0f, 100000.0f);
        std::memcpy(out, &matrix, sizeof(matrix));
        return true;
    }
    // The original cannot start without the d3dx import; keep the restored
    // build operable with the identical closed form (same constants, same
    // row-major layout D3DXMatrixPerspectiveFovLH writes).
    constexpr float kNear = 1.0f;
    constexpr float kFar = 100000.0f;
    const float yScale = 1.0f / std::tan(fovRadians * 0.5f);
    const float xScale = yScale / aspect;
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = xScale;
    out[5] = yScale;
    out[10] = kFar / (kFar - kNear);
    out[11] = 1.0f;
    out[14] = -kNear * kFar / (kFar - kNear);
    return true;
}

CameraFrameProjection CameraFrameProjectionFor(const MMDApp* app) {
    if (app == nullptr) {
        return CameraFrameProjection::None;
    }
    return app->state.cameraPerspective != 0
        ? CameraFrameProjection::Orthographic
        : CameraFrameProjection::Perspective;
}

CameraFrameProjection ApplyFrameCameraProjection(MMDApp* app) {
    const CameraFrameProjection kind = CameraFrameProjectionFor(app);
    if (kind == CameraFrameProjection::None) {
        return kind;
    }
    D3DRenderer* wrapper = app->Renderer();
    if (wrapper == nullptr) {
        return kind;
    }
    IDirect3DDevice9* device = wrapper->device;
    if (device == nullptr) {
        return kind;
    }
    float aspect = wrapper->aspectRatio;
    if (!(aspect > 0.0f)) {
        aspect = 4.0f / 3.0f;
    }

    float projection[16]{};
    if (kind == CameraFrameProjection::Orthographic) {
        // x64 0x140027E96..0x140027F1F (the port's previous inline copy).
        const float distance = app->CameraDistance();
        if (distance == 0.0f || !std::isfinite(distance)) return CameraFrameProjection::None;
        const float m00 = -2.0f / distance;
        const float m11 = aspect * m00;
        // A legacy or adjacent registration may still yield a singular pose.
        // Retain the last device projection instead of publishing infinities.
        if (!std::isfinite(m00) || !std::isfinite(m11)) return CameraFrameProjection::None;
        projection[0] = m00;
        projection[5] = m11;
        projection[10] = 0.0013f;
        projection[15] = 1.0f;
    } else if (!BuildCameraPerspectiveProjection(app, aspect, projection)) {
        return CameraFrameProjection::None;
    }
    device->SetTransform(
        D3DTS_PROJECTION,
        reinterpret_cast<const D3DMATRIX*>(projection));
    return kind;
}

// The 447 slider body (0x14003ED20..0x14003EE33), split from the WM_HSCROLL
// dispatch so the value flow is testable: TBM_GETPOS -> cameraFov ->
// perspective build -> SetTransform.  Returns true when the value changed.
bool ApplyCameraFovSlider(MMDApp* app, int position) {
    if (app == nullptr) {
        return false;
    }
    const float value = static_cast<float>(position);
    const bool changed = app->CameraFov() != value;
    app->CameraFov() = value;
    ApplyFrameCameraProjection(app);
    return changed;
}

namespace {

void WriteQuad(IDirect3DVertexBuffer9* buffer, float left, float top,
               float right, float bottom, float uRight, float vBottom) {
    if (buffer == nullptr)
        return;

    ScreenVertex* out = nullptr;
    if (FAILED(buffer->Lock(0, 6 * sizeof(ScreenVertex),
                            reinterpret_cast<void**>(&out), 0)) ||
        out == nullptr)
        return;

    const ScreenVertex vertices[6] = {
        {right, top,    0.0f, 1.0f, 0xFFFFFFFFu, uRight, 0.0f},
        {right, bottom, 0.0f, 1.0f, 0xFFFFFFFFu, uRight, vBottom},
        {left,  top,    0.0f, 1.0f, 0xFFFFFFFFu, 0.0f,   0.0f},
        {left,  top,    0.0f, 1.0f, 0xFFFFFFFFu, 0.0f,   0.0f},
        {right, bottom, 0.0f, 1.0f, 0xFFFFFFFFu, uRight, vBottom},
        {left,  bottom, 0.0f, 1.0f, 0xFFFFFFFFu, 0.0f,   vBottom},
    };
    std::copy(std::begin(vertices), std::end(vertices), out);
    buffer->Unlock();
}

}  // namespace

void RefreshMainWindowViewport(MMDApp* app) {  // was Sub42C810
    if(FrameEditorViewportRebuilding(app))return;
    auto& s = *app;
    RECT& view = s.ViewportRect();                     // 0xA0D40
    const bool editor=!build_profile::original&&!s.RecordingWindow();
    const EditorRefreshCompletion completion{app,editor};
    const HWND hwnd = app->MainWindow();
    if (hwnd == nullptr){
        if(editor)view={};
        return;
    }

    const WindowDpiScope dpi(hwnd);
    if(!GetClientRect(hwnd,&view)&&editor){view={};return;} // 0x42C82D/85F

    // Fullscreen uses the whole main-window client area. Do not reserve the
    // sidebar and bottom panels as the normal window layout does.
    if (s.FullscreenMode() != 0) {
        RefreshSeparateWindowViewport(app);
        return;
    }

    // A0D38 selects the separate render window.  The original delegates the
    // remainder to 0x4290F0; its main-window-independent RECT/sidebar stores
    // still have to happen here before that call.
    if (s.FloatingWindow() != nullptr) {
        s.SidebarWidth() = view.right - 3;
        RefreshSeparateWindowViewport(app);
        return;
    }

    const int renderWidth = s.RenderWidth();
    const int renderHeight = s.RenderHeight();
    if (renderWidth <= 0 || renderHeight <= 0){
        if(editor)view={};
        return;
    }

    const int pluginHeight = plugins::ToolbarHeight(app);
    const int propertyHeight = plugins::PropertyAreaHeight(app);
    const auto nativePanels = MainPanelLayout(app, view.bottom);
    const int bottomExtra = nativePanels.bottomExtra;
    if(editor){
        FrameViewportGeometry geometry;
        const auto rows = FitViewportToolbarRows(nativePanels.bottomTop,ui_scale::Percent());
        if(IsIconic(hwnd)||!CalculateFrameViewport(view,s.SidebarWidth(),pluginHeight,FrameViewportMode::Docked,
            renderWidth,renderHeight,geometry,propertyHeight,plugins::LeftAreaWidth(app),plugins::RightAreaWidth(app),
            bottomExtra,rows)){view={};return;}
        const auto panels = MakeViewportPanelLayout(geometry.available,geometry.scene,true,
            s.state.optflag[0]==0,s.state.optflag[0]==0?ViewportScaleCaptionWidth(app):36,rows,rotation_edit::QuaternionInput());
        view=FitViewportPanelScene(geometry,panels,renderWidth,renderHeight);
        if(IsRectEmpty(&view))return;
    }else{
    const int availableHeight = std::max(1L, view.bottom - 217 - bottomExtra - pluginHeight - propertyHeight);
    const int sidebar = s.SidebarWidth();
    const int availableWidth = view.right - sidebar - 9;
    const int fittedWidth = availableHeight * renderWidth / renderHeight;

    if (availableWidth >= fittedWidth) {                // 0x42C8DD
        view.top += 25 + pluginHeight;
        view.bottom -= 192 + bottomExtra + propertyHeight;
        const int center = availableWidth / 2 + sidebar + 9;
        view.left = center - fittedWidth / 2;
        view.right = center + fittedWidth / 2;
    } else {                                            // 0x42C89C
        const int fittedHeight =
            availableWidth * renderHeight / renderWidth;
        view.left = sidebar + 9;
        view.top = availableHeight / 2 - fittedHeight / 2 + 25 + pluginHeight;
        view.bottom = fittedHeight / 2 + availableHeight / 2 + 25 + pluginHeight;
    }

    if (view.left < 0)
        view.left = 0;
    if (view.right < view.left)
        view.right = view.left + 1;
    if (view.top < 0)
        view.top = 0;
    if (view.bottom < view.top)
        view.bottom = view.top + 1;
    }

    D3DRenderer* wrapper = app->Renderer();
    if (wrapper == nullptr){
        if(editor)view={};
        return;
    }
    IDirect3DDevice9* device = wrapper->device;
    if (device == nullptr){
        if(editor)view={};
        return;
    }

    D3DVIEWPORT9 viewport{};
    if (s.RecordingWindow() != nullptr) {
        viewport.Width = wrapper->multisampleAvailable == 0
            ? static_cast<DWORD>(wrapper->screenWidth)
            : static_cast<DWORD>(renderWidth);
        viewport.Height = wrapper->multisampleAvailable == 0
            ? static_cast<DWORD>(wrapper->screenHeight)
            : static_cast<DWORD>(renderHeight);
    } else {
        viewport.X = static_cast<DWORD>(view.left);
        viewport.Y = static_cast<DWORD>(view.top);
        viewport.Width = static_cast<DWORD>(view.right - view.left);
        viewport.Height = static_cast<DWORD>(view.bottom - view.top);
    }
    viewport.MinZ = 0.0f;
    viewport.MaxZ = 1.0f;
    if(editor){if(!PublishEditorViewport(app,device,viewport))return;}
    else device->SetViewport(&viewport);                // 0x42C9E5

    const float aspect = static_cast<float>(renderWidth) /
                         static_cast<float>(renderHeight);
    wrapper->aspectRatio = aspect;
    auto& api = d3dx::Get();
    if (api.Load()) {
        d3dx::D3DXMATRIXF projection{};
        const float fovRadians =
            s.CameraFov() * 0.01745329238474369f;
        api.perspectiveFovLH(&projection, fovRadians, aspect,
                             1.0f, 100000.0f);
        device->SetTransform(D3DTS_PROJECTION,
            reinterpret_cast<const D3DMATRIX*>(&projection));
    }

    // Background placement is stored in editor coordinates. Its recording
    // quad applies the output-to-editor ratio separately, just as the floating
    // viewport path below does; using the output width here scales it twice.
    wrapper->viewScale = static_cast<float>(
        static_cast<double>(view.right - view.left) * 1.2 / 1280.0);

    const float width = static_cast<float>(view.right - view.left);
    WriteQuad(s.LeftViewportVertices(),
              static_cast<float>(view.right) - width / 3.0f,
              static_cast<float>(view.top),
              static_cast<float>(view.right),
              static_cast<float>(view.top) + width / 3.0f,
              1.0f, 1.0f);
    WriteQuad(s.RightViewportVertices(),
              static_cast<float>(view.right) - 220.0f,
              static_cast<float>(view.top),
              static_cast<float>(view.right) - 60.0f,
              static_cast<float>(view.top) + 120.0f,
              0.625f, 0.9375f);

    // Layout is complete: prepare the text batch for the next draw. The frame
    // driver prepares at frame end, too late for an immediate refresh like this.
    if(editor&&FrameViewportRenderable(app))PrepareFrameTextOverlay(app);
}

void RefreshSeparateWindowViewport(MMDApp* app) {  // was Sub4290F0, 0x4290F0..0x42976B
    if(FrameEditorViewportRebuilding(app))return;
    auto& s = *app;
    RECT& view = s.ViewportRect();
    const bool editor=!build_profile::original&&!s.RecordingWindow();
    const EditorRefreshCompletion completion{app,editor};
    const int renderWidth = s.RenderWidth();
    const int renderHeight = s.RenderHeight();
    if (renderWidth <= 0 || renderHeight <= 0){
        if(editor)view={};
        return;
    }

    const bool fullScreen = s.FullscreenMode() != 0;
    HWND target = fullScreen
        ? app->MainWindow()
        : s.FloatingWindow();
    const WindowDpiScope dpi(target);
    if (target == nullptr || !GetClientRect(target, &view)){
        if(editor)view={};
        return;
    }

    const int bottomExtra = MainPanelLayout(app, view.bottom).bottomExtra;
    if(editor){
        FrameViewportGeometry geometry;
        const auto rows = FitViewportToolbarRows(view.bottom,ui_scale::Percent());
        if(IsIconic(target)||!CalculateFrameViewport(view,0,0,
            fullScreen?FrameViewportMode::Fullscreen:FrameViewportMode::Floating,renderWidth,renderHeight,geometry,
            0,0,0,0,rows)){
            view={};return;}
        const auto panels = MakeViewportPanelLayout(geometry.available,geometry.scene,!fullScreen,
            s.state.optflag[0]==0,!fullScreen&&s.state.optflag[0]==0?ViewportScaleCaptionWidth(app):36,
            fullScreen?ViewportToolbarRows{}:rows,rotation_edit::QuaternionInput());
        view=FitViewportPanelScene(geometry,panels,renderWidth,renderHeight);
        if(IsRectEmpty(&view))return;
    }else{
    int clientWidth = view.right;
    int clientHeight = view.bottom;
    int desiredWidth = clientHeight * renderWidth / renderHeight;
    if (fullScreen) {
        if (clientWidth < desiredWidth) {
            const int fitted = clientWidth * renderHeight / renderWidth;
            const int center = clientHeight / 2;
            view.top = center - fitted / 2;
            view.bottom = center + fitted / 2;
        }
    } else {
        const int availableHeight = clientHeight - 57;
        desiredWidth = availableHeight * renderWidth / renderHeight;
        if (clientWidth >= desiredWidth) {
            view.top += 25;
            view.bottom -= 32;
        } else {
            const int fitted = clientWidth * renderHeight / renderWidth;
            const int center = availableHeight / 2;
            view.top = center - fitted / 2 + 25;
            view.bottom = center + fitted / 2 + 25;
        }
    }
    if (clientWidth >= desiredWidth) {
        const int width = desiredWidth;
        const int center = clientWidth / 2;
        view.left = center - width / 2;
        view.right = center + width / 2;
    }
    }

    D3DRenderer* wrapper = app->Renderer();
    if (wrapper == nullptr){
        if(editor)view={};
        return;
    }
    IDirect3DDevice9* device = wrapper->device;
    if (device == nullptr){
        if(editor)view={};
        return;
    }

    D3DVIEWPORT9 viewport{};
    if (s.RecordingWindow() != nullptr) {
        viewport.Width = wrapper->multisampleAvailable == 0
            ? static_cast<DWORD>(wrapper->screenWidth)
            : static_cast<DWORD>(renderWidth);
        viewport.Height = wrapper->multisampleAvailable == 0
            ? static_cast<DWORD>(wrapper->screenHeight)
            : static_cast<DWORD>(renderHeight);
    } else {
        viewport.X = static_cast<DWORD>(view.left);
        viewport.Y = static_cast<DWORD>(view.top);
        viewport.Width = static_cast<DWORD>(view.right - view.left);
        viewport.Height = static_cast<DWORD>(view.bottom - view.top);
    }
    viewport.MinZ = 0.0f;
    viewport.MaxZ = 1.0f;
    if(editor){if(!PublishEditorViewport(app,device,viewport))return;}
    else device->SetViewport(&viewport);

    const float aspect = static_cast<float>(renderWidth) /
                         static_cast<float>(renderHeight);
    wrapper->aspectRatio = aspect;
    auto& api = d3dx::Get();
    if (api.Load()) {
        d3dx::D3DXMATRIXF projection{};
        api.perspectiveFovLH(&projection,
            s.CameraFov() * 0.01745329238474369f,
            aspect, 1.0f, 100000.0f);
        device->SetTransform(D3DTS_PROJECTION,
            reinterpret_cast<const D3DMATRIX*>(&projection));
    }
    wrapper->viewScale = static_cast<float>(
        static_cast<double>(view.right - view.left) * 1.2 / 1280.0);

    if (s.WaveEnabled() != 0)
        TimelineDrawTicks(s.TimelineStartFrame(),
                          s.SidebarWidth());
    if (s.PictureBackgroundEnabled() != 0)
        PicBgOverlayRefresh(app);

    const float width = static_cast<float>(view.right - view.left);
    WriteQuad(s.LeftViewportVertices(),
              static_cast<float>(view.right) - width / 3.0f,
              static_cast<float>(view.top),
              static_cast<float>(view.right),
              static_cast<float>(view.top) + width / 3.0f,
              1.0f, 1.0f);
    WriteQuad(s.RightViewportVertices(),
              static_cast<float>(view.right) - 220.0f,
              static_cast<float>(view.top),
              static_cast<float>(view.right) - 60.0f,
              static_cast<float>(view.top) + 120.0f,
              0.625f, 0.9375f);

    // Layout is complete: prepare the text batch for the next draw. The frame
    // driver prepares at frame end, too late for an immediate refresh like this.
    if(editor&&FrameViewportRenderable(app))PrepareFrameTextOverlay(app);
}

}  // namespace mikumikustudio
