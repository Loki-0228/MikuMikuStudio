#pragma once

#include <algorithm>

#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "mikumikustudio/viewport_bounds.hpp"

namespace mikumikustudio {

inline constexpr int kTimelineHeightGrip = 9;
inline constexpr int kBottomHeightGrip = 10;
inline constexpr int kTimelineRulerTop = 95;
inline constexpr int kTimelineGridTop = 145;
inline constexpr int kBottomPanelHeight = 160;
inline constexpr int kDefaultTimelineNameColumnRight = 96;
inline constexpr int kMinTimelineNameColumnRight = 72;
inline constexpr int kMaxTimelineNameColumnRight = 260;

// Geometry authored against the 160-pixel bottom-panel template. Keep the
// outer padding fixed and distribute the added height between template rows.
struct BottomPanelTemplate {
    int clientBottom;
    int extraHeight;

    int Y(int templateY) const {
        const int fromBottom = clientBottom - templateY;
        return clientBottom - ui_scale::Pixels(fromBottom) -
            MulDiv(fromBottom - 3, extraHeight, kBottomPanelHeight - 6);
    }

    int ContentY(int templateY, bool playback = false) const {
        if (extraHeight == 0) return Y(templateY);
        const int anchor = clientBottom - (playback ? 79 : 157);
        const int distance = templateY - anchor;
        const int extra = std::min(playback ? MulDiv(extraHeight, 76, 154) : extraHeight, ui_scale::Pixels(24));
        const int top = playback ? ContentY(anchor) : Y(anchor);
        return top + ui_scale::Pixels(distance) +
            MulDiv(distance, extra, playback ? 76 : 154);
    }

    bool StackNameSelectors() const { return extraHeight >= ui_scale::Pixels(60); }

    RECT CurveRect() const {
        return {8, ContentY(clientBottom - 135), 136, Y(clientBottom - 7)};
    }
};

// Main client pixels, with the Win32 half-open right/bottom convention.
// The ruler is the clickable frame-number strip below the audio waveform.
struct TimelineHitRegions {
    RECT margin, tracks, grid, ruler;
};

// One native editor per UI thread. Zoom and the temporary scrub cursor are
// view state, outside the serialized application block and the plugin ABI.
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
namespace timeline_navigation {
inline constexpr int minPitch = 11; // Key icon width.
inline constexpr int maxPitch = 52;
inline thread_local int framePitch = 13;
inline thread_local MMDApp* scrubOwner = nullptr;
inline thread_local int scrubFrame = 0;
}
#endif

inline int TimelineLabelRight(const MMDApp* app) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    return std::clamp(app->timelineNameWidthDesign, kMinTimelineNameColumnRight, kMaxTimelineNameColumnRight) - 5;
#else
    return 91;
#endif
}

struct MainPanelVerticalLayout {
    int timelineOffset;
    int bottomExtra;
    int heightBudget;
    int timelineBottom;
    int bottomTop;
    int timelinePercent;
    int nameColumnRight = kDefaultTimelineNameColumnRight;

    int NameColumnShift() const { return nameColumnRight - kDefaultTimelineNameColumnRight; }
    int Pixels(int design) const { return MulDiv(design, timelinePercent, 100); }
    int RulerTop() const { return GridTop() - Pixels(kTimelineGridTop - kTimelineRulerTop); }
    int GridTop() const { return Pixels(kTimelineGridTop) + timelineOffset; }
    int FooterY(int offset) const { return bottomTop - Pixels(offset - kBottomPanelHeight); }

    // Ruler, grid and key icons share the 100% bitmap coordinates.
    // Invert rounded edges so neighbouring hit cells share a boundary.
    int DesignPixels(int pixels) const {
        if (timelinePercent == 100) return pixels;
        const int nearest = MulDiv(pixels, 100, timelinePercent);
        return Pixels(nearest) > pixels ? nearest - 1 : nearest;
    }
    int DesignX(int clientX) const { return 6 + DesignPixels(clientX - Pixels(6)); }
    int DesignY(int clientY) const { return kTimelineGridTop + DesignPixels(clientY - GridTop()); }
    static int FramePitch() {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        return timeline_navigation::framePitch;
#else
        return 13;
#endif
    }
    int FrameOrigin() const {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        return 100 + NameColumnShift();
#else
        return 100;
#endif
    }
    int FrameColumn(int designX) const { return (designX - FrameOrigin()) / FramePitch(); }
    int FrameColumns(int sidebarWidth, int pitch = FramePitch()) const {
        return std::clamp((DesignPixels(sidebarWidth) - (84 + NameColumnShift())) / pitch, 0, 200);
    }

    TimelineHitRegions TimelineHits(int sidebarWidth) const {
        // Invert DesignX/Y at each shared edge. Scaling a width separately
        // would move the far edge by a pixel at some fractional zooms.
        const auto x = [&](int design) { return Pixels(6) + Pixels(design - 6); };
        const auto y = [&](int design) { return GridTop() + Pixels(design - kTimelineGridTop); };
        const int columns = FrameColumns(sidebarWidth);
        const int nameRight = nameColumnRight;
        const int gridStart = nameRight + 4;
        const int right = columns ? std::min(DesignX(sidebarWidth - Pixels(18)), gridStart + columns * FramePitch()) : 0;
        const int top = y(161);
        const int bottom = std::max(top, std::min(timelineBottom, y(160 + 200 * 14)));
        // Design x = 20 and y = 160 are separators. The first grid cell
        // includes nameRight..nameRight+3 because frame division truncates towards zero.
        return {{x(5), top, x(20), bottom},
                {x(21), top, x(nameRight), bottom},
                {x(nameRight), top, x(std::max(nameRight, right)), bottom},
                {x(nameRight + 5), GridTop(), x(std::max(nameRight + 5, right)), y(160)}};
    }
};

inline bool IsSidebarHidden(const MMDApp* app) noexcept {
    return !build_profile::original && app && (app->hiddenWorkspaceRegions & 1u) != 0;
}
inline bool IsBottomHidden(const MMDApp* app) noexcept {
    return !build_profile::original && app && (app->hiddenWorkspaceRegions & 2u) != 0;
}
inline int ViewportLeftInset(MMDApp* app) noexcept {
    return (!app || IsSidebarHidden(app)) ? 0 : app->SidebarWidth() + 9;
}
inline int EffectiveSidebarForViewport(MMDApp* app) noexcept {
    return (!app || IsSidebarHidden(app)) ? -9 : app->SidebarWidth();
}
inline bool HasShellViewportOverride(const MMDApp* app) noexcept {
    return !build_profile::original && app && app->shellActive && app->shellViewportOverride;
}
inline bool ApplyShellViewportOverride(const MMDApp* app, const RECT& client,
        int renderWidth, int renderHeight, FrameViewportGeometry& result) noexcept {
    result = {};
    if (!HasShellViewportOverride(app) || !app->shellViewportVisible) return false;
    if (client.left || client.top || client.right <= 0 || client.bottom <= 0 ||
        renderWidth <= 0 || renderHeight <= 0) return false;
    const LONG left = std::clamp(app->shellViewportRect.left, client.left, client.right);
    const LONG top = std::clamp(app->shellViewportRect.top, client.top, client.bottom);
    const LONG right = std::clamp(app->shellViewportRect.right, client.left, client.right);
    const LONG bottom = std::clamp(app->shellViewportRect.bottom, client.top, client.bottom);
    if (left >= right || top >= bottom) return false;
    result.available = {left, top, right, bottom};
    result.presentationBounds = result.available;
    if (app->shellViewportExact) {
        result.scene = result.available;
        return true;
    }
    using Wide = std::int64_t;
    const Wide aw = Wide(right) - left, ah = Wide(bottom) - top;
    const Wide fw = ah * Wide(renderWidth) / renderHeight;
    Wide sl = left, sr = right, st = top, sb = bottom;
    if (aw >= fw) {
        const Wide c = aw / 2 + left;
        sl = c - fw / 2; sr = c + fw / 2;
    } else {
        const Wide fh = aw * Wide(renderHeight) / renderWidth;
        const Wide c = ah / 2 + top;
        st = c - fh / 2; sb = c + fh / 2;
    }
    result.scene = {LONG(sl), LONG(st), LONG(sr), LONG(sb)};
    return FrameRectWithin(result.scene, result.available);
}

inline MainPanelVerticalLayout MainPanelLayout(MMDApp* app, int clientBottom) {
    // Leave room for the wrapped footer and four visible rows on a short
    // window. Width-only dragging does not change this vertical budget.
    constexpr int sidebarMinimumHeight = 250 + panel::kTimelineWrapShift + 4 * 14;
    const bool hideBottom = IsBottomHidden(app);
    const int bottomHeight = hideBottom ? 0 : ui_scale::Pixels(kBottomPanelHeight);
    const int percent = std::clamp((clientBottom - bottomHeight) * 100 / sidebarMinimumHeight,
                                  100, ui_scale::Percent());
    MainPanelVerticalLayout layout{};
    layout.timelinePercent = percent;
    const int wrap = panel::TimelinePanelShift(layout.DesignPixels(app->SidebarWidth()));
    const int budget = std::max(0, clientBottom - bottomHeight - layout.Pixels(sidebarMinimumHeight));
    const auto& extra = app->bottomPanelSizing.extra;
    const int timeline = build_profile::original ? 0 : std::clamp(extra[kTimelineHeightGrip], 0, budget);
    const int dragHeight = (build_profile::original || hideBottom) ? 0 : std::clamp(extra[kBottomHeightGrip], 0, budget - timeline);
    layout.timelineOffset = timeline;
    layout.bottomExtra = hideBottom ? -kBottomPanelHeight : (dragHeight + bottomHeight - kBottomPanelHeight);
    layout.heightBudget = budget;
    layout.bottomTop = clientBottom - bottomHeight - dragHeight;
    layout.timelineBottom = layout.FooterY(248 + wrap);
    layout.nameColumnRight = (build_profile::original || !app)
        ? kDefaultTimelineNameColumnRight
        : std::clamp(app->timelineNameWidthDesign, kMinTimelineNameColumnRight, kMaxTimelineNameColumnRight);
    return layout;
}

inline int TimelineHalfPage(MMDApp* app) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    RECT client{};
    GetClientRect(app->MainWindow(), &client);
    return MainPanelLayout(app, client.bottom).FrameColumns(app->SidebarWidth()) / 2;
#else
    return (app->SidebarWidth() - 84) / 26;
#endif
}

inline BottomPanelTemplate BottomTemplate(MMDApp* app, int clientBottom) {
    return {clientBottom, MainPanelLayout(app, clientBottom).bottomExtra -
        (ui_scale::Pixels(kBottomPanelHeight) - kBottomPanelHeight)};
}

inline RECT TimelineRulerDamage(MMDApp* app) {
    RECT client{};
    GetClientRect(app->MainWindow(), &client);
    const auto layout = MainPanelLayout(app, client.bottom);
    const int top = layout.RulerTop();
    return {layout.Pixels(6), top, app->SidebarWidth() - layout.Pixels(3), top + layout.Pixels(51)};
}

// LPARAM zero is also a valid wheel event at the screen origin. Treat it
// as positionless only when there is no visible client area at that point.
inline bool WheelOriginInClient(HWND owner, POINT& point) {
    RECT client{};
    point = {};
    return IsWindowVisible(owner) && ScreenToClient(owner, &point) &&
           GetClientRect(owner, &client) && PtInRect(&client, point);
}

inline int WheelClientX(HWND owner, LPARAM position, int lastClientX) {
    if (!owner) return lastClientX;
    POINT point{static_cast<short>(LOWORD(position)), static_cast<short>(HIWORD(position))};
    if (!position) return WheelOriginInClient(owner, point) ? point.x : lastClientX;
    return ScreenToClient(owner, &point) ? point.x : lastClientX;
}

}  // namespace mikumikustudio
