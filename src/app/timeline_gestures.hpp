#pragma once

#include <mms/ui_gesture.h>
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "../plugins/timeline_selection_signal.hpp"
#include "../window/timeline_rows.hpp"
#include <cmath>

namespace mikumikustudio {
void PaintTimelineKeys(MMDApp*);
void SeekVisibleTimelineFrame(MMDApp&, int target);

namespace timeline_navigation {

enum class Area { None, Ruler, Tracks, Grid };

inline bool Available(MMDApp& app) noexcept {
    return !app.PlaybackActive() && !app.FrameStepPlayback() && !app.AutomaticFrameAdvanceEnabled() &&
           !app.RecordingWindow() && !app.sceneRecoveryPending && !app.SceneMutationInProgress() &&
           !app.FullscreenMode() && !IsSidebarHidden(&app) && !app.SelectionBoxDragging() &&
           !app.timelineNameResizeDragging && !app.audioTimelineDrag.active && !bake::UiLocked() &&
           (app.CameraMode() || (app.SelectedModelSlot() < kModelSlotCount && app.SelectedModel()));
}

inline Area Hit(const MainPanelVerticalLayout& layout, int sidebar, POINT pt) noexcept {
    const auto hits = layout.TimelineHits(sidebar);
    if (pt.y >= layout.timelineBottom || std::abs(pt.x - hits.grid.left) <= 3) return Area::None;
    if (PtInRect(&hits.ruler, pt)) return Area::Ruler;
    if (PtInRect(&hits.tracks, pt)) return Area::Tracks;
    if (PtInRect(&hits.grid, pt)) return Area::Grid;
    return Area::None;
}

struct View {
    int first, row, pitch;
};

struct Session {
    MMDApp* app{};
    HWND window{};
    uint64_t sequence{}, scene{}, revision{}, scrollRevision{};
    mdl::ModelRecord* model{};
    Area area{};
    int sidebar{}, height{}, percent{}, nameWidth{}, frame{}, maxRow{};
    View initial{}, base{}, current{};
    double originX{}, originY{};
    bool pair{};

    int& Row() const noexcept {
        return model ? model->boneListPos : app->DisplayObjectListScrollPosition();
    }
    bool OwnsView() const noexcept {
        return app->MainWindow() == window && app->SceneGeneration() == scene &&
               (model ? !app->CameraMode() && app->SelectedModelSlot() < kModelSlotCount &&
                         mdl::Mdl(app->SelectedModel()) == model : !!app->CameraMode()) &&
               timeline_scroll::Revision(*app) == scrollRevision && Row() == current.row &&
               app->TimelineStartFrame() == current.first && framePitch == current.pitch;
    }
    void Publish(View next, bool preview = false, int target = 0, bool seek = false) {
        const bool cursor = preview ? scrubOwner != app || scrubFrame != target : scrubOwner != nullptr;
        scrubOwner = preview ? app : nullptr;
        scrubFrame = target;
        const bool rows = next.row != current.row;
        const bool columns = next.pitch != current.pitch || next.first != current.first;
        if (!rows && !columns && !cursor && !seek) return;
        current = next;
        Row() = next.row;
        framePitch = next.pitch;
        timeline_scroll::Set(*app, next.first);
        scrollRevision = timeline_scroll::Revision(*app);
        if (rows || columns || seek) plugins::InvalidateTimelineSnapshot(app);
        if (!app->Renderer() || !app->PanelDC() || !IsWindow(window)) {
            if (seek) app->CurrentFrame() = target;
            return;
        }
        bake::ScopedUiInputGate gate;
        if (seek) SeekVisibleTimelineFrame(*app, target);
        else if (rows) RefreshRowSelectionUi(app, false);
        else PaintTimelineKeys(app);
        if (columns && app->WaveEnabled() && app->Audio() && app->Audio()->timelineDC) {
            TimelineDrawTicks(next.first, sidebar);
            const RECT wave = TimelineRulerDamage(app);
            InvalidateRect(window, &wave, FALSE);
        }
    }
    void Cancel() {
        if (OwnsView() && !app->SceneMutationInProgress() && !app->sceneRecoveryPending)
            Publish(initial);
        if (scrubOwner == app) scrubOwner = nullptr;
        *this = {};
    }
    void Begin(MMDApp& owner, const MainPanelVerticalLayout& layout, int bottom,
               Area hit, uint64_t id, double x, double y) noexcept {
        app = &owner;
        window = app->MainWindow();
        sequence = id;
        scene = app->SceneGeneration();
        revision = app->SceneRevision();
        scrollRevision = timeline_scroll::Revision(*app);
        area = hit;
        sidebar = app->SidebarWidth();
        height = bottom;
        nameWidth = layout.nameColumnRight;
        percent = layout.timelinePercent;
        frame = app->CurrentFrame();
        originX = x;
        originY = y;
        if (app->CameraMode()) {
            timeline_rows::detail::AccessoryOrder order{};
            order.Capture(*app);
            maxRow = order.Clamp(255);
        } else {
            model = mdl::Mdl(app->SelectedModel());
            maxRow = (std::max)(2, int(model->boneListRows)) - 2;
        }
        initial = base = current = {app->TimelineStartFrame(), Row(), framePitch};
    }
    void Move(const MainPanelVerticalLayout& layout, const MmsUiGestureEventV1& e, double x, double y, uint32_t dpi) {
        if (e.contacts.count == 2 && !pair) {
            pair = true;
            base = current;
            originX = x;
            originY = y;
            Publish(current); // A second contact abandons any pending seek.
        }
        if (!e.gesture) return;
        if (pair && e.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
            x = originX + e.translationDip.x * dpi / 96.0;
            y = originY + e.translationDip.y * dpi / 96.0;
        }
        const double design = 100.0 / percent;
        const bool translate = !pair || (e.gesture & MMS_UI_GESTURE_PAN);
        const double dx = translate ? (x - originX) * design : 0;
        const double dy = translate ? (y - originY) * design : 0;
        if (!pair && area == Area::Ruler) {
            if (!(e.gesture & (MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_DRAG))) return;
            const RECT r = layout.TimelineHits(sidebar).ruler;
            const int px = std::clamp(int(x), int(r.left), int(r.right - 1));
            const auto column = layout.FrameColumn(layout.DesignX(px));
            const int target = int((std::min)(int64_t(frame_limits::maximum), int64_t(base.first) + column));
            const bool end = e.phase == MMS_UI_GESTURE_END;
            Publish(base, !end, target, end && target != frame);
            return;
        }
        if (!(e.gesture & (MMS_UI_GESTURE_DRAG | MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH))) return;
        View next = base;
        if (pair || area == Area::Grid) {
            // Anchor the same fractional frame beneath the contact centroid.
            if (pair && (e.gesture & MMS_UI_GESTURE_PINCH))
                next.pitch = int(std::round(std::clamp(base.pitch * e.scale, double(minPitch), double(maxPitch))));
            const double anchor = (std::max)(0., (originX - layout.Pixels(6)) * design + 6 - layout.FrameOrigin());
            const double delta = anchor / base.pitch - (anchor + dx) / next.pitch;
            const int page = (std::max)(1, layout.FrameColumns(sidebar, next.pitch));
            next.first = int(std::clamp(base.first + std::round(delta),
                                        double(frame_limits::minimum), double(frame_limits::maximum - page)));
        }
        if (pair || area == Area::Tracks)
            next.row = int(std::clamp(base.row - std::round(dy / 14), 0., double(maxRow)));
        Publish(next);
    }
};

inline thread_local Session active{};
} // namespace timeline_navigation

inline bool TimelineGestureHit(MMDApp* app, int x, int y) noexcept {
    RECT r{};
    return app && timeline_navigation::Available(*app) && GetClientRect(app->MainWindow(), &r) &&
           PtInRect(&r, POINT{x,y}) && timeline_navigation::Hit(MainPanelLayout(app, r.bottom),
               app->SidebarWidth(), POINT{x,y}) != timeline_navigation::Area::None;
}

inline bool TimelineGesture(MMDApp* app, const MmsUiGestureEventV1& e, uint32_t dpi = 96) noexcept try {
    using namespace timeline_navigation;
    auto& s = timeline_navigation::active;
    const bool begin = e.phase == MMS_UI_GESTURE_BEGIN;
    if (!app || !e.sequenceId || (begin ? s.app != nullptr : s.app != app || s.sequence != e.sequenceId)) return false;
    if (e.phase == MMS_UI_GESTURE_CANCEL) {
        s.Cancel();
        return true;
    }
    const auto reject = [&] { if (s.app) s.Cancel(); return false; };
    RECT r{};
    if (!Available(*app) || !GetClientRect(app->MainWindow(), &r) || !e.contacts.data ||
        !e.contacts.count || e.contacts.count > 2 || e.contacts.stride != sizeof(MmsUiContactV1) ||
        !std::isfinite(e.scale) || e.scale <= 0) return reject();
    const auto layout = MainPanelLayout(app, r.bottom);
    auto* contacts = static_cast<const MmsUiContactV1*>(e.contacts.data);
    double x = 0, y = 0;
    for (uint32_t i = 0; i < e.contacts.count; ++i) {
        const auto pt = contacts[i].clientPx;
        if (!(std::abs(pt.x) <= 1e7 && std::abs(pt.y) <= 1e7)) return reject();
        if ((begin || contacts[i].phase == MMS_UI_CONTACT_DOWN) &&
            !TimelineGestureHit(app, int(pt.x), int(pt.y))) return reject();
        x += pt.x / e.contacts.count;
        y += pt.y / e.contacts.count;
    }
    if (begin) {
        const auto first = contacts[0].clientPx;
        s.Begin(*app, layout, r.bottom, Hit(layout, app->SidebarWidth(), {LONG(first.x), LONG(first.y)}),
                e.sequenceId, x, y);
    } else if (!s.OwnsView() || app->SceneRevision() != s.revision || app->CurrentFrame() != s.frame || s.sidebar != app->SidebarWidth() ||
               s.height != r.bottom || s.percent != layout.timelinePercent || s.nameWidth != layout.nameColumnRight)
        return reject();
    s.Move(layout, e, x, y, dpi);
    if (e.phase == MMS_UI_GESTURE_END) {
        if (scrubOwner == app) s.Publish(s.current);
        s = {};
    }
    return true;
} catch (...) {
    timeline_navigation::scrubOwner = nullptr;
    timeline_navigation::active = {};
    return false;
}
} // namespace mikumikustudio
