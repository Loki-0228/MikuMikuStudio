#include "mikumikustudio/viewport_resize_preview.hpp"
#include "mikumikustudio/viewport_resize_snapshot.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/window_dpi_scope.hpp"
#include "viewport_resize_layers.hpp"

namespace mikumikustudio::viewport_resize_preview {
namespace {
struct State {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    std::uint64_t scene = 0;
    RECT source{}, target{};
    bool frozen = false, layers = false, restored = false, refreshing = false, attempted = false;
};
thread_local State state;
thread_local MMDApp* movingApp = nullptr;
thread_local std::uint64_t publication = 0;
HWND Editor(MMDApp* app) noexcept {
    return app && !app->FullscreenMode() && !app->RecordingWindow()
        ? (app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow()) : nullptr;
}
bool Current(MMDApp* app) noexcept {
    return app && state.app == app && state.window == Editor(app) && state.window &&
        state.scene == app->SceneGeneration();
}
bool Dragging(MMDApp* app) noexcept {
    return movingApp == app || app->sidebarSizing.active || app->SidebarResizeDragging() ||
        app->bottomPanelSizing.dragging >= 0;
}
}
void Reset(MMDApp* app) noexcept {
    if (movingApp == app) movingApp = nullptr;
    viewport_resize_snapshot::Clear(app);
    if (state.app != app) return;
    state = {};
    ++publication;
    viewport_resize_layers::Clear();
}
RECT Target(MMDApp* app) noexcept {
    return Current(app) && state.frozen ? FrameLayoutPresentationRect(app) : RECT{};
}
void ObserveSizeMove(MMDApp* app, bool active) noexcept {
    if (build_profile::original || !app) return;
    if (active) movingApp = app;
    else if (movingApp == app) movingApp = nullptr;
}
bool Refresh(MMDApp* app) noexcept {
    if (build_profile::original || !app || state.app != app) return false;
    if (!Current(app) || app->sceneRecoveryPending || app->SceneMutationInProgress()) {
        Reset(app); return false;
    }
    if (state.refreshing) return state.frozen;
    if (!state.frozen && !Dragging(app)) return false;
    state.refreshing = true;
    const auto serial = publication;
    struct Guard { std::uint64_t serial; ~Guard() { if (serial == publication) state.refreshing = false; } } guard{serial};
    const RECT target = FrameLayoutPresentationRect(app);
    if (state.frozen && !state.layers && !viewport_resize_snapshot::Ready(app)) state.frozen = false;
    if (!state.frozen && !state.attempted && Dragging(app) && !EqualRect(&state.source, &target) && !IsRectEmpty(&state.source)) {
        state.attempted = true;
        const bool layers = viewport_resize_layers::Freeze(state.window, state.source);
        if (publication != serial || !Current(app)) return false;
        const bool snapshot = !layers && viewport_resize_snapshot::Capture(app);
        if (publication != serial || !Current(app)) return false;
        state.layers = layers;
        state.frozen = layers || snapshot;
    }
    if (!state.frozen) return false;
    if (state.layers && (!state.restored || Dragging(app))) {
        state.restored = false;
        viewport_resize_layers::Resize(state.window, target);
    }
    if (publication != serial || !Current(app)) return false;
    if (!EqualRect(&state.target, &target)) {
        state.target = target;
        // The new viewport may be larger than the last valid device buffer.
        // WM_PAINT can still draw its retained image without a GPU viewport.
        InvalidateRect(state.window, &target, FALSE);
    }
    return true;
}
bool Frozen(MMDApp* app) noexcept {
    return Current(app) && state.frozen && Dragging(app) &&
        (state.layers || viewport_resize_snapshot::Ready(app));
}
bool Paint(MMDApp* app, HWND window, HDC dc) noexcept {
    if (!Current(app) || !state.frozen || window != state.window || !dc) return false;
    const WindowDpiScope dpi(window);
    const RECT target = FrameLayoutPresentationRect(app);
    if (IsRectEmpty(&target)) return true;
    if (!state.layers) return viewport_resize_snapshot::Paint(app, dc, target);
    // Flip children and DirectComposition cover this black, letterboxed base.
    FillRect(dc, &target, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    return true;
}
void BeforeLiveFrame(MMDApp* app) noexcept {
    if (!Current(app) || !state.frozen || Dragging(app) || state.restored ||
        !FrameViewportRenderable(app)) return;
    state.restored = true;
    if (state.layers) viewport_resize_layers::Restore(state.window, FrameLayoutPresentationRect(app));
}
void Presented(MMDApp* app, bool success) noexcept {
    if (build_profile::original || !app || !success) return;
    const auto window = Editor(app);
    if (!window) { Reset(app); return; }
    const RECT frame = FramePresentationRect(app);
    if (IsRectEmpty(&frame)) return;
    viewport_resize_layers::Commit();
    // A real successful presentation is the only point that retires a preview.
    viewport_resize_snapshot::DiscardFrozen(app);
    state = {};
    ++publication;
    state.app = app; state.window = window; state.scene = app->SceneGeneration();
    state.source = frame;
}
}
