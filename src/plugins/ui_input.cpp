#include "mikumikustudio/ui_control_readout.hpp"
#include "ui_input.hpp"
#include "pose_spans.hpp"
#include "ui_registry.hpp"
#include "ui_curve_parameters.hpp"
#include "ui_selection_commands.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include <windowsx.h>
#include <cmath>
#include <cstring>
#include <map>
#include <type_traits>
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "ui_gesture_recognizer.hpp"
#include "ui_gesture_windows.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <chrono>
#include <atomic>
#include <bitset>
#endif

namespace mikumikustudio::plugins {
namespace {
constexpr size_t maxRegionsPerClient = 64, maxRegions = 256;
struct Region {
    UiClient* owner = nullptr;
    MmsUiInputRegionV1 desc{};
    MmsUiGeometrySnapshotV1 geometry{};
    mutable PanelInputTarget panel;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    MmsHandle binding = 0;
    MmsUiGestureBindingV1 gesture{};
#endif
};

struct Callback {
    const Region& region;
    MmsUiPointerEventV1 event;
    uint32_t disposition = MMS_UI_INPUT_PASS;
    static MmsResult Invoke(void* data) {
        auto& call = *static_cast<Callback*>(data);
        const auto& desc = call.region.desc;
        return desc.onPointer(desc.user, &call.event, &call.disposition);
    }
};

void Point(MmsUiPointerEventV1& event, const Region& region, UINT message, WPARAM buttons, POINT position) noexcept {
    const auto& g = region.geometry;
    event.clientPx = {double(position.x), double(position.y)};
    const double scale = g.targetDpi / 96.0;
    event.localDip = {(event.clientPx.x - g.originPx.x) / scale,
                      (event.clientPx.y - g.originPx.y) / scale};
    event.modifiers = ((buttons & MK_SHIFT) ? MMS_UI_POINTER_SHIFT : 0) |
                      ((buttons & MK_CONTROL) ? MMS_UI_POINTER_CONTROL : 0) |
                      (message == WM_LBUTTONDBLCLK ? MMS_UI_POINTER_DOUBLE : 0);
}

uint32_t CancelReason(UINT message, WPARAM wp, LPARAM lp) noexcept {
    switch (message) {
    case WM_CANCELMODE: case WM_ENTERMENULOOP: return MMS_UI_CANCEL_HOST;
    case WM_CAPTURECHANGED: return MMS_UI_CANCEL_CAPTURE;
    case WM_KILLFOCUS: return MMS_UI_CANCEL_FOCUS;
    case WM_ACTIVATE: return LOWORD(wp) == WA_INACTIVE ? MMS_UI_CANCEL_FOCUS : 0;
    case WM_ACTIVATEAPP: return wp ? 0 : MMS_UI_CANCEL_FOCUS;
    case WM_ENABLE: case WM_SHOWWINDOW: return wp ? 0 : MMS_UI_CANCEL_HIDDEN;
    case WM_SIZE: return wp == SIZE_MINIMIZED ? MMS_UI_CANCEL_HIDDEN : 0;
    case WM_WINDOWPOSCHANGED:
        return lp && (reinterpret_cast<const WINDOWPOS*>(lp)->flags & SWP_HIDEWINDOW) ? MMS_UI_CANCEL_HIDDEN : 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: return wp == VK_ESCAPE ? MMS_UI_CANCEL_ESCAPE : 0;
    case WM_CLOSE: case WM_DESTROY: case WM_NCDESTROY: return MMS_UI_CANCEL_STOPPING;
    default: return 0;
    }
}
}

struct UiInputRouter::Impl {
    UiRegistry& registry;
    const DWORD thread = GetCurrentThreadId();
    std::map<MmsHandle, Region> regions;
    // Only one primary pointer can be captured on the owner thread. No
    // callback address or user data is retained outside the registration.
    MmsUiPointerEventV1 last{};
    MmsUiTimelineViewV1 timeline{};
    MmsUiCurveViewV1 curve{};
    UiCurveDraftFactory factory;
    UiParameterDraftFactory parameterFactory;
    std::function<MmsResult()> parameterAccess;
    MmsUiCurveParametersV1 panelSource{};
    CurveParameterCommands parameters;
    TimelineSelectionCommands selection;
    TimelineKeyReader keyReader;
    UiTimelineDraftFactory timelineFactory;
    UiDisplayDraftFactory displayFactory;
    struct Draft {
        UiClient* owner = nullptr;
        MmsHandle region = 0;
        unsigned handle = 0;
        MmsUiGeometryPointV1 effective{}, request{};
        bool move = false, panelMove = false, parameter = false;
        MmsUiTimelineCellV1 anchor{};
        int32_t appliedFrame = 0, requestedFrame = 0;
        bool updated = false, submit = false, cancelled = false;
        std::unique_ptr<UiCurveDraft> backend;
        std::unique_ptr<UiDisplayDraft> display;
        std::unique_ptr<TimelineSelectionChange> selection;
        std::unique_ptr<UiTimelineDraft> movement;
        std::shared_ptr<TimelineRangeSnapshot> marquee;
        MmsTimelineRangeV1 range{},panelBounds{};
        uint64_t marqueeEpoch=0;
        uint32_t operation=0,marqueeModel=UINT32_MAX;
        bool panelMarquee=false;

        bool Timeline() const noexcept { return move || bool(marquee); }
        bool Current() const noexcept {
            return (!move || (owner->timelineEditAllowed && (!selection || owner->selectionEditAllowed))) &&
                   (!parameter || (owner->curveParametersAllowed && owner->curveEditAllowed)) &&
                   (!backend || backend->Current()) && (!movement || movement->Current()) &&
                   (!display || (owner->displayEditAllowed && display->Current())) &&
                   (!marquee || (owner->selectionEditAllowed && marquee->Current()));
        }
        void Paint() const noexcept {
            if (move) movement->Paint();
            else if (backend) backend->Paint();
        }
        MmsResult Commit() {
            if (display) return display->Commit();
            return move ? movement->Commit() : backend->Commit();
        }
    } draft;
    bool completing = false, planning = false;
    HWND window = nullptr;
    bool busy = false, releasing = false, consumeUp = false, republish = false;
    bool wantCapture = false, wantFocus = false;
    UiClient* notifying = nullptr;
    uint32_t pendingCancel = 0;
    explicit Impl(UiRegistry& owner) : registry(owner) {}

#include "ui_panel_input.inc"
#include "ui_workspace_canvas.inc"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "ui_gesture_input.inc"
#include "ui_hud_input.inc"
#endif

    MmsResult Check(UiClient& client) const noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (client.registry != &registry) return MMS_E_ARGUMENT;
        return client.stopping ? MMS_E_NOT_READY : MMS_OK;
    }
    const Region* PanelCallback(UiClient& c, bool allowCurveCanvas = false) const noexcept {
        if (notifying != &c || !registry.DirectCallback() || pendingCancel || completing ||
            parameters.Reading() || selection.Reading()) return nullptr;
        const auto it = regions.find(last.region);
        if (it == regions.end() || it->second.owner != &c) return nullptr;
        if (!it->second.panel.root && !(allowCurveCanvas && last.region == canvases[kCanvasCurve].region && CanvasCurrent(kCanvasCurve)))
            return nullptr;
        return &it->second;
    }
    MmsResult CheckParameterEdit() const {
        // Capture release can synchronously start another host operation.
        if (!parameters.gate || !parameters.gate() || !parameterAccess) return MMS_E_BUSY;
        return parameterAccess();
    }
    MmsResult ReadParameters(UiClient& c, MmsUiCurveParametersV1* out) {
        if (last.kind != MMS_UI_POINTER_DOWN || draft.owner || !PanelCallback(c, true))
            return parameters.Read(c, out);
        if (!Valid(out)) return MMS_E_ARGUMENT;
        // Bind the provider's copy, never the bytes the client returns. A
        // new read failure must not leave an earlier binding available.
        panelSource.mode = 0;
        MmsUiCurveParametersV1 source{Header<MmsUiCurveParametersV1>()};
        if (auto r = parameters.Read(c, &source, true)) return r;
        const auto* current = PanelCallback(c, true);
        if (!current || !Current(*current)) return MMS_E_STALE;
        *out = panelSource = source;
        return MMS_OK;
    }
    MmsResult PreviewParameter(UiClient& c, const MmsUiCurveParametersV1* source, unsigned handle,
                               const MmsUiGeometryPointV1* point, MmsUiGeometryPointV1* out) {
        if (!draft.parameter || !PanelCallback(c, true))
            return parameters.Evaluate(c, source, handle, point, out, false);
        if (!Valid(source) || !out || !point || handle != draft.handle) return MMS_E_ARGUMENT;
        if (draft.owner != &c || draft.submit || last.kind == MMS_UI_POINTER_CANCEL) return MMS_E_NOT_READY;
        if (std::memcmp(source, &panelSource, sizeof(panelSource))) return MMS_E_STALE;
        MmsUiGeometryPointV1 effective{};
        if (auto r = parameters.Evaluate(c, &panelSource, handle, point, &effective, false, true)) return r;
        if (!PanelCallback(c, true) || !draft.Current()) return MMS_E_STALE;
        *out = effective;
        return MMS_OK;
    }
    MmsResult BeginDraft(UiClient& client, MmsHandle region, unsigned handle, MmsHandle* out) {
        if (!region || !out || (handle != MMS_UI_CURVE_FIRST && handle != MMS_UI_CURVE_SECOND))
            return MMS_E_ARGUMENT;
        if (notifying != &client || !registry.DirectCallback() || last.kind != MMS_UI_POINTER_DOWN ||
            pendingCancel || !wantCapture || (!curve.mode && !panelSource.mode)) return MMS_E_NOT_READY;
        if (region != last.region) return MMS_E_ARGUMENT;
        if (draft.owner) return MMS_E_CONFLICT;
        const bool panel = panelSource.mode != 0;
        if (panel) {
            if (!client.curveParametersAllowed || !parameterFactory) return MMS_E_UNSUPPORTED;
            if (!PanelCallback(client, true) || !client.inputActive) return MMS_E_NOT_READY;
        } else {
            if (!factory) return MMS_E_UNSUPPORTED;
            MmsUiCurveHitV1 hit{Header<MmsUiCurveHitV1>()};
            const auto api = registry.Catalog().CurveApi(client);
            if (auto r = api.hitTest(api.context, &curve, &last.localDip, &hit)) return r;
            if (handle != hit.handle) return MMS_E_NOT_FOUND;
        }
        const auto flags = panel ? panelSource.flags : curve.flags;
        if (flags & (handle == MMS_UI_CURVE_FIRST ? MMS_UI_CURVE_FIRST_BLOCKED : MMS_UI_CURVE_SECOND_BLOCKED))
            return MMS_E_UNSUPPORTED;
        MmsHandle token = 0;
        if (auto r = registry.Catalog().ReservePresentationHandle(token)) return r;
        draft.owner = &client;
        draft.region = region;
        draft.handle = handle;
        draft.parameter = panel;
        draft.effective = panel ? panelSource.controls[handle - 1] : curve.controls[handle - 1].value;
        client.lastCurveDraft = token;
        client.lastCurveOutcome = MMS_E_CANCELLED;
        *out = token;
        return MMS_OK;
    }
    MmsResult KeyFlags(const MmsUiTimelineCellV1& cell, uint32_t& flags) const {
        if (cell.kind == MMS_UI_TIMELINE_EMPTY) return MMS_E_NOT_FOUND;
        if (cell.kind > MMS_TIMELINE_DISPLAY || (cell.flags & MMS_UI_TIMELINE_COLLAPSED) || !keyReader)
            return MMS_E_UNSUPPORTED;
        uint32_t value = 0;
        if (auto r = keyReader(cell, value)) return r;
        if (value & ~(MMS_TIMELINE_SELECTED | MMS_UI_TIMELINE_KEY_FIXED)) return MMS_E_FAILED;
        flags = value | (cell.frame == 0 ? MMS_UI_TIMELINE_KEY_FIXED : 0u);
        return MMS_OK;
    }
    MmsResult ReadKey(UiClient& client, const MmsUiTimelineViewV1* view, int32_t frame, uint32_t row,
                      uint32_t* flags) const {
        if (!flags || !Valid(view)) return MMS_E_ARGUMENT;
        if (view->part != MMS_UI_TIMELINE_GRID) return MMS_E_UNSUPPORTED;
        MmsUiTimelineCellV1 cell{Header<MmsUiTimelineCellV1>()};
        const auto api = registry.Catalog().TimelineApi(client);
        if (auto r = api.locate(api.context, view, frame, row, &cell)) return r;
        return KeyFlags(cell, *flags);
    }
    MmsResult BeginMove(UiClient& client, MmsHandle region, MmsHandle* out,
                        const MmsTimelineSelectionV1* expected = nullptr, uint32_t op = 0,
                        const MmsSelectionKeyV1* keys = nullptr, uint32_t count = 0,
                        const MmsSelectionKeyV1* panelKey = nullptr) {
        if (!out || !region) return MMS_E_ARGUMENT;
        if ((!panelKey && !keyReader) || !timelineFactory) return MMS_E_UNSUPPORTED;
        if (notifying != &client || !registry.DirectCallback() || last.kind != MMS_UI_POINTER_DOWN ||
            pendingCancel || !wantCapture || (!panelKey && !timeline.part)) return MMS_E_NOT_READY;
        if (region != last.region) return MMS_E_ARGUMENT;
        if (draft.owner || selection.Reading()) return MMS_E_CONFLICT;
        MmsUiTimelineCellV1 anchor{Header<MmsUiTimelineCellV1>()};
        if (panelKey) {
            const auto* panel = PanelCallback(client);
            if (!panel || timeline.part || curve.mode) return MMS_E_NOT_READY;
            if (!Current(*panel)) return MMS_E_STALE;
            if (!Valid(expected) || !TimelineSelectionCommands::ValidWriteKey(*panelKey, expected->modelSlot) ||
                op == MMS_SELECTION_CLEAR) return MMS_E_ARGUMENT;
            // A panel owns its hit test. Never turn its coordinates into
            // a native row or use them to authorize a different component.
            anchor.row = anchor.column = UINT32_MAX;
            anchor.kind = panelKey->kind;
            anchor.ownerSlot = panelKey->ownerSlot;
            anchor.index = panelKey->index;
            anchor.frame = panelKey->frame;
        } else {
            if (timeline.part != MMS_UI_TIMELINE_GRID) return MMS_E_UNSUPPORTED;
            const auto api = registry.Catalog().TimelineApi(client);
            if (auto r = api.hitTest(api.context, &timeline, &last.localDip, &anchor)) return r;
        }
        uint32_t flags = 0;
        std::unique_ptr<TimelineSelectionChange> choice;
        if (expected) {
            // An explicit edit can complete a partially marked compound key
            // or select every member of a collapsed marker at the press.
            if (anchor.kind == MMS_UI_TIMELINE_EMPTY) return MMS_E_NOT_FOUND;
            const bool folded = anchor.kind == MMS_UI_TIMELINE_GROUP && anchor.flags == MMS_UI_TIMELINE_COLLAPSED;
            if (!folded && (anchor.kind > MMS_TIMELINE_DISPLAY || (anchor.flags & MMS_UI_TIMELINE_COLLAPSED)))
                return MMS_E_UNSUPPORTED;
            if (!anchor.frame) return MMS_E_CONFLICT;
            if (auto r = selection.Prepare(client,expected,op,keys,count,&anchor,choice)) return r;
            if (pendingCancel || !wantCapture || !client.timelineEditAllowed) return MMS_E_STALE;
        } else {
            if (auto r = KeyFlags(anchor,flags)) return r;
            if (!(flags & MMS_TIMELINE_SELECTED) || (flags & MMS_UI_TIMELINE_KEY_FIXED)) return MMS_E_CONFLICT;
        }
        MmsHandle token = 0;
        if (auto r = registry.Catalog().ReservePresentationHandle(token)) return r;
        draft.owner = &client;
        draft.move = true;
        draft.panelMove = panelKey != nullptr;
        draft.selection = std::move(choice);
        draft.region = region;
        draft.anchor = anchor;
        draft.appliedFrame = anchor.frame;
        client.lastTimelineDraft = token;
        client.lastTimelineOutcome = MMS_E_CANCELLED;
        *out = token;
        return MMS_OK;
    }
    static bool Contains(const MmsTimelineRangeV1& bounds,int32_t frame,uint32_t row) noexcept {
        return frame>=bounds.firstFrame && frame<=bounds.lastFrame &&
               row>=bounds.firstRow && row<=bounds.lastRow;
    }
    MmsResult BeginMarquee(UiClient& client,MmsHandle region,const MmsTimelineSelectionV1* expected,
                           uint32_t op,MmsHandle* out,const MmsTimelineRangeV1* panelRange=nullptr,
                           const MmsTimelinePanelTrackV1* tracks=nullptr,uint32_t trackCount=0,
                           int32_t frame=0,uint32_t row=0) {
        if (!region || !out || !Valid(expected) ||
            (op!=MMS_SELECTION_REPLACE && op!=MMS_SELECTION_ADD && op!=MMS_SELECTION_REMOVE)) return MMS_E_ARGUMENT;
        if (!client.inputActive || notifying!=&client || !registry.DirectCallback() ||
            last.kind!=MMS_UI_POINTER_DOWN || pendingCancel || !wantCapture ||
            (!panelRange && !timeline.part)) return MMS_E_NOT_READY;
        if (last.region!=region) return MMS_E_ARGUMENT;
        if (draft.owner || selection.Reading()) return MMS_E_CONFLICT;
        MmsUiTimelineCellV1 anchor{Header<MmsUiTimelineCellV1>()};
        const auto source=*expected;
        MmsTimelineRangeV1 bounds{};
        std::unique_ptr<TimelineRangeSnapshot> snapshot;
        if (panelRange) {
            const auto* panel=PanelCallback(client);
            if (!panel || timeline.part || curve.mode) return MMS_E_NOT_READY;
            bounds=*panelRange;
            if (bounds.firstRow>bounds.lastRow || bounds.firstFrame>bounds.lastFrame) return MMS_E_ARGUMENT;
            if (!Contains(bounds,frame,row)) return MMS_E_NOT_FOUND;
            if (source.projectEpoch!=panel->desc.target.projectEpoch || !Current(*panel)) return MMS_E_STALE;
            if (auto r=selection.CapturePanel(client,source,tracks,trackCount,bounds,snapshot)) return r;
            panel=PanelCallback(client);
            if (!panel || !Current(*panel)) return MMS_E_STALE;
            anchor.frame=frame;
            anchor.row=row;
        } else {
            if (timeline.part!=MMS_UI_TIMELINE_GRID) return MMS_E_UNSUPPORTED;
            const auto api=registry.Catalog().TimelineApi(client);
            if (auto r=api.hitTest(api.context,&timeline,&last.localDip,&anchor)) return r;
            if (auto r=selection.Capture(client,&source,timeline,snapshot)) return r;
        }
        if (pendingCancel || !wantCapture || !client.selectionEditAllowed || draft.owner) return MMS_E_STALE;
        std::shared_ptr<TimelineRangeSnapshot> live(std::move(snapshot));
        MmsHandle token=0;
        if (auto r=registry.Catalog().ReservePresentationHandle(token)) return r;
        draft.owner=&client;
        draft.region=region;
        draft.anchor=anchor;
        draft.range={anchor.frame,anchor.frame,anchor.row,anchor.row};
        draft.panelMarquee=panelRange!=nullptr;
        draft.panelBounds=bounds;
        draft.marqueeEpoch=source.projectEpoch;
        draft.marqueeModel=source.modelSlot;
        draft.operation=op;
        draft.marquee=std::move(live);
        client.lastMarquee=token;
        client.lastMarqueeOutcome=MMS_E_CANCELLED;
        *out=token;
        return MMS_OK;
    }
    void SetMarqueeEnd(int32_t frame,uint32_t row) noexcept {
        draft.range={std::min(frame,draft.anchor.frame),std::max(frame,draft.anchor.frame),
                     std::min(row,draft.anchor.row),std::max(row,draft.anchor.row)};
    }
    MmsResult SampleMarquee() noexcept {
        return Boundary([&]() -> MmsResult {
            const auto api=registry.Catalog().TimelineApi(*draft.owner);
            MmsUiTimelineCellV1 cell{Header<MmsUiTimelineCellV1>()};
            auto r=api.hitTest(api.context,&timeline,&last.localDip,&cell);
            if (r==MMS_E_NOT_FOUND) {
                // Captured coordinates can leave the clipped grid. Query its
                // actual last cell in the same geometry, including fractional DPI.
                const auto end=int64_t(timeline.firstFrame)+timeline.columnCount-1;
                if (!timeline.columnCount || !timeline.rowCount || end>frame_limits::maximum) return MMS_E_STALE;
                if (auto s=api.locate(api.context,&timeline,int32_t(end),timeline.rowCount-1,&cell)) return s;
                if (!(cell.right>0) || !(cell.bottom>0)) return MMS_E_STALE;
                const MmsUiGeometryPointV1 clamped{
                    std::clamp(last.localDip.x,0.,std::nextafter(cell.right,0.)),
                    std::clamp(last.localDip.y,0.,std::nextafter(cell.bottom,0.))};
                r=api.hitTest(api.context,&timeline,&clamped,&cell);
            }
            if (r) return r;
            SetMarqueeEnd(cell.frame,cell.row);
            return MMS_OK;
        });
    }
    bool DraftCapture(const UiClient& client) const noexcept {
        // DOWN only stages capture. Later, ownership can be lost before
        // WM_CAPTURECHANGED has reached the host's input dispatcher.
        if (last.region != draft.region) return false;
        if (last.kind == MMS_UI_POINTER_DOWN && notifying == &client && wantCapture)
            return !GetCapture();
        return window && GetCapture() == window;
    }
    MmsResult MarqueeAccess(UiClient& client,MmsHandle token) const noexcept {
        if (!token) return MMS_E_ARGUMENT;
        if (draft.owner!=&client || !draft.marquee || client.lastMarquee!=token) return MMS_E_STALE;
        if (pendingCancel || completing || !client.inputActive) return MMS_E_NOT_READY;
        return DraftCapture(client) && draft.Current() ? MMS_OK : MMS_E_STALE;
    }
    MmsResult UpdatePanelMarquee(UiClient& client,MmsHandle token,int32_t frame,uint32_t row) {
        if (auto r=MarqueeAccess(client,token)) return r;
        if (!draft.panelMarquee || !PanelCallback(client) || last.region!=draft.region ||
            (last.kind!=MMS_UI_POINTER_MOVE && last.kind!=MMS_UI_POINTER_UP)) return MMS_E_NOT_READY;
        if (draft.submit) return MMS_E_CONFLICT;
        if (!Contains(draft.panelBounds,frame,row)) return MMS_E_NOT_FOUND;
        SetMarqueeEnd(frame,row);
        draft.updated=true;
        return MMS_OK;
    }
    MmsResult ReadMarquee(UiClient& client,MmsHandle token,MmsTimelineRangeV1* range,
                          MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count) {
        if (!range) return MMS_E_ARGUMENT;
        if (auto r=MarqueeAccess(client,token)) return r;
        if (busy && notifying!=&client) return MMS_E_BUSY;
        // Between callbacks a provider can synchronously retire the capture.
        // Keep the query storage alive, but revoke its outputs on cancellation.
        const auto snapshot=draft.marquee;
        const auto box=draft.range;
        return selection.Range(client,*snapshot,draft.marqueeEpoch,draft.marqueeModel,box,keys,capacity,count,range,[&] {
            const auto it=regions.find(draft.region);
            return draft.marquee==snapshot && it!=regions.end() && it->second.owner==&client &&
                   GeometryCurrent(it->second) && !pendingCancel && draft.marquee==snapshot && DraftCapture(client) &&
                   client.lastMarquee==token && client.selectionEditAllowed &&
                   !std::memcmp(&draft.range,&box,sizeof(box));
        });
    }
    MmsResult EndMarquee(UiClient& client,MmsHandle token,bool submit) {
        if (auto r=MarqueeAccess(client,token)) return r;
        if (notifying!=&client || !registry.DirectCallback() || last.region!=draft.region ||
            (last.kind!=MMS_UI_POINTER_UP && (submit || last.kind!=MMS_UI_POINTER_MOVE))) return MMS_E_NOT_READY;
        if (draft.submit) return MMS_E_CONFLICT;
        if (submit && draft.panelMarquee && !draft.updated) return MMS_E_NOT_READY;
        if (submit) draft.submit=true;
        else pendingCancel=MMS_UI_CANCEL_RELEASE;
        return MMS_OK;
    }
    MmsResult MarqueeResult(UiClient& client,MmsHandle token,MmsResult* out) const noexcept {
        if (!token || !out) return MMS_E_ARGUMENT;
        if (client.lastMarquee!=token) return MMS_E_STALE;
        if (draft.owner==&client && draft.marquee) return MMS_E_BUSY;
        *out=client.lastMarqueeOutcome;
        return MMS_OK;
    }
#include "ui_display_input.inc"
    MmsResult LiveDraft(UiClient& client, MmsHandle token, bool modifying, bool move = false) const noexcept {
        if (!token) return MMS_E_ARGUMENT;
        if (draft.owner != &client || draft.marquee || draft.display || draft.move != move ||
            token != (move ? client.lastTimelineDraft : client.lastCurveDraft)) return MMS_E_STALE;
        if (draft.cancelled || pendingCancel || completing) return MMS_E_NOT_READY;
        if (!DraftCapture(client)) return MMS_E_STALE;
        if (draft.selection && !client.selectionEditAllowed) return MMS_E_UNSUPPORTED;
        if (draft.parameter && !client.curveParametersAllowed) return MMS_E_UNSUPPORTED;
        if (modifying) {
            if (notifying != &client || !registry.DirectCallback() || last.region != draft.region ||
                (last.kind != MMS_UI_POINTER_MOVE && last.kind != MMS_UI_POINTER_UP)) return MMS_E_NOT_READY;
            if (draft.submit) return MMS_E_CONFLICT;
        }
        return MMS_OK;
    }
    MmsResult UpdateDraft(UiClient& client, MmsHandle token, const MmsUiGeometryPointV1* value) {
        if (auto r = LiveDraft(client, token, true)) return r;
        if (!value || !std::isfinite(value->x) || !std::isfinite(value->y) ||
            value->x < (draft.parameter ? panelSource.xMin : curve.xMin) ||
            value->x > (draft.parameter ? panelSource.xMax : curve.xMax) ||
            ((draft.parameter ? panelSource.mode : curve.mode) == MMS_UI_CURVE_RATE &&
             (value->y < 0 || value->y > 127 || std::trunc(value->x) != value->x ||
              std::trunc(value->y) != value->y))) return MMS_E_ARGUMENT;
        draft.request = *value;
        draft.updated = true;
        return MMS_OK;
    }
    MmsResult UpdateMove(UiClient& client, MmsHandle token, int32_t frame) {
        if (auto r = LiveDraft(client, token, true, true)) return r;
        const auto delta = int64_t(frame) - draft.anchor.frame;
        if (frame < frame_limits::minimum || frame > frame_limits::maximum ||
            delta < frame_limits::minimum || delta > frame_limits::maximum) return MMS_E_ARGUMENT;
        draft.requestedFrame = frame;
        draft.updated = true;
        return MMS_OK;
    }
    MmsResult SubmitDraft(UiClient& client, MmsHandle token, bool move = false) {
        if (auto r = LiveDraft(client, token, true, move)) return r;
        if (last.kind != MMS_UI_POINTER_UP || !draft.updated) return MMS_E_NOT_READY;
        draft.submit = true;
        return MMS_OK;
    }
    MmsResult CancelDraft(UiClient& client, MmsHandle token, bool move = false) {
        if (auto r = LiveDraft(client, token, true, move)) return r;
        draft.cancelled = true;
        pendingCancel = MMS_UI_CANCEL_RELEASE;
        return MMS_OK;
    }
    template<class T>
    MmsResult ReadDraft(UiClient& client, MmsHandle token, T* out) const {
        if (!out) return MMS_E_ARGUMENT;
        constexpr bool move = std::is_same_v<T, int32_t>;
        if (auto r = LiveDraft(client, token, false, move)) return r;
        const auto region = regions.find(draft.region);
        if (region == regions.end() || !Current(region->second) || !DraftCapture(client)) return MMS_E_STALE;
        if constexpr (move) {
            if (draft.movement && !draft.movement->SourceCurrent()) return MMS_E_STALE;
            *out = draft.appliedFrame;
        }
        else *out = draft.effective;
        return MMS_OK;
    }
    MmsResult ReadResult(UiClient& client, MmsHandle token, MmsResult* out, bool move = false) const noexcept {
        if (!out || !token) return MMS_E_ARGUMENT;
        if (token != (move ? client.lastTimelineDraft : client.lastCurveDraft)) return MMS_E_STALE;
        if (draft.owner == &client && !draft.marquee && !draft.display && draft.move == move) return MMS_E_BUSY;
        *out = move ? client.lastTimelineOutcome : client.lastCurveOutcome;
        return MMS_OK;
    }
    MmsResult ReadCommittedFrame(UiClient& client, MmsHandle token, int32_t* out) const noexcept {
        if (!out) return MMS_E_ARGUMENT;
        MmsResult outcome{};
        if (const auto r = ReadResult(client, token, &outcome, true)) return r;
        if (outcome != MMS_OK) return outcome;
        *out = client.lastTimelineFrame;
        return MMS_OK;
    }
    void DiscardDraft(MmsResult outcome = MMS_E_CANCELLED) noexcept {
        if (!draft.owner) return;
        if (draft.marquee) draft.owner->lastMarqueeOutcome = outcome;
        else if (draft.display) draft.owner->lastDisplayOutcome = outcome;
        else if (draft.move) {
            draft.owner->lastTimelineOutcome = outcome;
            draft.owner->lastTimelineFrame = outcome == MMS_OK ? draft.appliedFrame : 0;
        } else draft.owner->lastCurveOutcome = outcome;
        // Tear down the signed drag before conditionally restoring its marks.
        auto choice = std::move(draft.selection);
        if (choice && outcome == MMS_OK) choice->Accept();
        draft = {};
    }
    // The native move planner needs the journal for source validation and
    // private preparation. No pointer callback runs with this scope active.
    struct Planning {
        Impl& self;
        explicit Planning(Impl& s) : self(s) { self.planning = true; }
        ~Planning() { self.planning = false; }
    };
    MmsResult OpenDraft() noexcept {
        return Boundary([&]() -> MmsResult {
            if (draft.move) {
                if (draft.selection) {
                    if (!draft.owner->selectionEditAllowed || !draft.owner->timelineEditAllowed)
                        return MMS_E_STALE;
                    if (auto r = draft.selection->Publish()) return r;
                }
                // Publish validates all participants, including compound
                // display keys. Only a native leaf has a grid row to query.
                if (!draft.panelMove && (!draft.selection || draft.anchor.kind != MMS_UI_TIMELINE_GROUP)) {
                    uint32_t flags = 0;
                    if (auto r = KeyFlags(draft.anchor, flags)) return r;
                    if (!(flags & MMS_TIMELINE_SELECTED) || (flags & MMS_UI_TIMELINE_KEY_FIXED)) return MMS_E_STALE;
                }
                {
                    Planning scope(*this);
                    if (auto r = timelineFactory(draft.anchor, draft.movement)) return r;
                }
                if (draft.selection) draft.selection->Refresh();
                return draft.movement && draft.movement->Current() ? MMS_OK : MMS_E_STALE;
            }
            if (draft.parameter) {
                if (const auto r = CheckParameterEdit()) return r;
                if (auto r = parameterFactory(panelSource, draft.handle, draft.backend)) return r;
            } else if (auto r = factory(curve, draft.handle, draft.backend)) return r;
            return draft.backend && draft.backend->Current() ? MMS_OK : MMS_E_STALE;
        });
    }
    MmsResult ApplyDraft() noexcept {
        draft.updated = false;
        return Boundary([&]() -> MmsResult {
            if (draft.display) return draft.display->Accept(completing);
            if (draft.move) {
                if (!draft.movement || !draft.movement->Current()) return MMS_E_STALE;
                Planning scope(*this);
                int32_t effective = 0;
                if (auto r = draft.movement->Update(draft.requestedFrame, effective)) return r;
                if (effective < frame_limits::minimum || effective > frame_limits::maximum || !effective)
                    return MMS_E_FAILED;
                draft.appliedFrame = effective;
                return MMS_OK;
            }
            if (!draft.backend || !draft.backend->Current()) return MMS_E_STALE;
            MmsUiGeometryPointV1 value{};
            if (auto r = draft.backend->Update(draft.request, value)) return r;
            if (!std::isfinite(value.x) || !std::isfinite(value.y)) return MMS_E_FAILED;
            draft.effective = value;
            return MMS_OK;
        });
    }
    void CompleteDraft() noexcept {
        // This runs outside the read-only callback and outside input dispatch.
        // Keep shutdown and a second press out while the native journal publishes.
        completing = true;
        const auto result = Boundary([&]() -> MmsResult {
            const auto it = regions.find(draft.region);
            if (draft.marquee) {
                if (it==regions.end() || it->second.owner!=draft.owner || GetCapture() ||
                    !Current(it->second)) return MMS_E_STALE;
                return selection.PublishRange(*draft.owner,*draft.marquee,draft.marqueeEpoch,draft.range,draft.operation,
                                              [&]{return GeometryCurrent(it->second);});
            }
            if (it == regions.end() || it->second.owner != draft.owner ||
                (!draft.display && !(draft.move ? draft.owner->timelineEditAllowed : draft.owner->curveEditAllowed)) ||
                (draft.selection && !draft.owner->selectionEditAllowed) ||
                GetCapture() || !Current(it->second)) return MMS_E_STALE;
            if (auto r = ApplyDraft()) return r;
            if (GetCapture() || !Current(it->second)) return MMS_E_STALE;
            if (draft.parameter) {
                if (const auto r = CheckParameterEdit()) return r;
            }
            return draft.Commit();
        });
        curve = {};
        timeline = {};
        DiscardDraft(result);
        completing = false;
    }
    MmsResult Find(UiClient& client, MmsHandle handle, Region*& out) {
        if (!handle) return MMS_E_ARGUMENT;
        auto it = regions.find(handle);
        if (it == regions.end()) return MMS_E_NOT_FOUND;
        if (it->second.owner != &client) return MMS_E_ARGUMENT;
        out = &it->second;
        return MMS_OK;
    }
    MmsResult Register(UiClient& client, const MmsUiInputRegionV1* desc, MmsHandle* out, MmsHandle replace) {
        if (auto r = Check(client)) return r;
        if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
        if ((!replace && !out) || !Valid(desc) || !Valid(&desc->target) || !desc->target.element ||
            !desc->target.instanceGeneration || !desc->target.projectEpoch || !desc->geometryRevision ||
            !desc->onPointer || !std::isfinite(desc->x) || !std::isfinite(desc->y) ||
            !std::isfinite(desc->width) || !std::isfinite(desc->height) ||
            desc->x < 0 || desc->y < 0 || desc->width <= 0 || desc->height <= 0) return MMS_E_ARGUMENT;
        Region* current = nullptr;
        if (replace) {
            if (auto r = Find(client, replace, current)) return r;
            if (IsCanvasRegion(replace)) return MMS_E_CONFLICT;
            if (last.region == replace) return MMS_E_BUSY;
        } else if (regions.size() >= maxRegions || std::count_if(regions.begin(), regions.end(),
                       [&](const auto& entry) { return entry.second.owner == &client; }) >= maxRegionsPerClient)
            return MMS_E_MEMORY;
        Region candidate{&client, *desc};
        auto r = registry.Catalog().InputGeometry(desc->target, desc->geometryRevision, candidate.geometry);
        if (r == MMS_E_UNSUPPORTED)
            r = registry.Catalog().PanelInputGeometry(client, desc->target, desc->geometryRevision,
                                                      candidate.geometry, candidate.panel);
        if (r) return r;
        if (desc->x + desc->width > candidate.geometry.widthDip ||
            desc->y + desc->height > candidate.geometry.heightDip) return MMS_E_ARGUMENT;
        if (candidate.panel.root && !panelDispatch) return MMS_E_NOT_READY;
        if (current) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
            DropBinding(*current, MMS_UI_CANCEL_STALE);
#endif
            *current = std::move(candidate);
        }
        else {
            MmsHandle handle = 0;
            if (auto r = registry.Catalog().ReservePresentationHandle(handle)) return r;
            if (!regions.emplace(handle, std::move(candidate)).second) return MMS_E_FAILED;
            *out = handle;
        }
        return MMS_OK;
    }
    MmsResult Unregister(UiClient& client, MmsHandle handle) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (busy || completing || registry.InCallback()) return MMS_E_BUSY;
        Region* region = nullptr;
        if (auto r = Find(client, handle, region)) return r;
        if (IsCanvasRegion(handle)) return MMS_E_CONFLICT;
        if (last.region == handle) Cancel(MMS_UI_CANCEL_RELEASE);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        DropBinding(*region, MMS_UI_CANCEL_RELEASE);
#endif
        regions.erase(handle);
        return MMS_OK;
    }
    MmsResult Request(UiClient& client, MmsHandle handle, bool focus) {
        if (auto r = Check(client)) return r;
        Region* region = nullptr;
        if (auto r = Find(client, handle, region)) return r;
        if (!busy || notifying != &client || !registry.DirectCallback() ||
            last.kind != MMS_UI_POINTER_DOWN || last.region != handle ||
            pendingCancel) return MMS_E_NOT_READY;
        if (focus) wantFocus = true;
        else wantCapture = true;
        return MMS_OK;
    }
    MmsResult Release(UiClient& client, MmsHandle handle) {
        if (auto r = Check(client)) return r;
        if (!busy && registry.InCallback()) return MMS_E_BUSY;
        Region* region = nullptr;
        if (auto r = Find(client, handle, region)) return r;
        if (last.region != handle) return MMS_E_NOT_READY;
        if (busy && (notifying != &client || !registry.DirectCallback() ||
                     last.kind != MMS_UI_POINTER_MOVE)) return MMS_E_BUSY;
        Cancel(MMS_UI_CANCEL_RELEASE);
        return MMS_OK;
    }

    bool GeometryCurrent(const Region& region) const {
        for (size_t s = 0; s < kCanvasSlots; ++s) {
            const auto& cv = canvases[s];
            if (cv.region && region.owner == cv.owner &&
                region.desc.target.element == cv.source.target.element &&
                (last.region == cv.region || draft.region == cv.region)) return CanvasCurrent(s);
        }
        if (!region.panel.id.empty()) {
            MmsUiGeometrySnapshotV1 view{};
            return PanelEnabled(region.panel) &&
                   registry.Catalog().PanelInputGeometry(*region.owner, region.desc.target,
                       region.desc.geometryRevision, view, region.panel) == MMS_OK;
        }
        if (timeline.part) return registry.Catalog().TimelineCurrent(*region.owner, timeline);
        if (curve.mode) return registry.Catalog().CurveCurrent(*region.owner, curve);
        MmsUiGeometrySnapshotV1 view{};
        return registry.Catalog().InputGeometry(region.desc.target, region.desc.geometryRevision, view) == MMS_OK;
    }
    bool Current(const Region& region) const {
        return region.owner->inputActive && !region.owner->stopping && draft.Current() && GeometryCurrent(region);
    }
    MmsResult Notify(const Region& region, uint32_t& disposition) noexcept {
        Callback call{region, last};
        // Several overlapping regions can see the same press after PASS.
        if (last.kind == MMS_UI_POINTER_DOWN) panelSource.mode = 0;
        notifying = region.owner;
        const auto r = registry.WithReadOnlyCallback(Callback::Invoke, &call);
        notifying = nullptr;
        disposition = call.disposition;
        if (const auto slot = FindCanvasRegion(last.region); slot < kCanvasSlots && (r || disposition > MMS_UI_INPUT_HANDLED))
            registry.Paint().ClearCanvas(slot);
        return r ? r : disposition > MMS_UI_INPUT_HANDLED ? MMS_E_ARGUMENT : MMS_OK;
    }
    void DropCapture() noexcept {
        const auto held = window;
        window = nullptr;
        if (held && GetCapture() == held) {
            // ReleaseCapture synchronously sends WM_CAPTURECHANGED. It belongs
            // to this gesture, even when finishing after a callback failure.
            releasing = true;
            ReleaseCapture();
            releasing = false;
        }
    }
    void Finish(uint32_t reason) noexcept {
        // ReleaseCapture can synchronously enter a fresh draw or CANCELMODE.
        // Retain the staged command until the callback chain has unwound.
        if (draft.display) draft.display->WithdrawPreview();
        registry.Paint().EndPreview();
        DropCapture();
        const auto region = regions.find(last.region);
        if (!reason && pendingCancel) reason = pendingCancel;
        if (draft.owner && (reason || last.kind != MMS_UI_POINTER_UP || !draft.submit))
            DiscardDraft();
        if (reason && region != regions.end() && region->second.owner->inputActive &&
            !region->second.owner->stopping) {
            last.kind = MMS_UI_POINTER_CANCEL;
            last.cancelReason = reason;
            uint32_t ignored = 0;
            Notify(region->second, ignored);
        }
        last = {};
        if (!draft.owner) { timeline = {}; curve = {}; }
        wantFocus = wantCapture = false;
        pendingCancel = 0;
    }
    void Cancel(uint32_t reason) noexcept {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (GetCurrentThreadId() == thread && gesture.binding) CancelGesture(reason);
        if (GetCurrentThreadId() == thread && hudMouse.event.binding) CancelHudMouse(reason);
#endif
        if (GetCurrentThreadId() != thread || !last.region) return;
        if (busy) {
            if (!pendingCancel) pendingCancel = reason;
            if (draft.display) draft.display->WithdrawPreview();
            return;
        }
        if (registry.InCallback()) {
            // Do not nest plugin code inside an unrelated property/state read.
            // Release the OS resource now and notify at the next safe point.
            if (!pendingCancel) pendingCancel = reason;
            if (draft.display) draft.display->WithdrawPreview();
            registry.Paint().EndPreview();
            busy = true;
            DropCapture();
            busy = false;
            registry.RequestPresentation();
            return;
        }
        busy = true;
        Finish(pendingCancel ? pendingCancel : reason);
        EndDispatch();
    }
    void EndDispatch() noexcept {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        sample = {};
#endif
        busy = false;
        if (republish) {
            republish = false;
            registry.RequestPresentation();
        }
    }
    void Validate() noexcept {
        if (GetCurrentThreadId() != thread) return;
        ValidateCanvases();
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        ValidateGesture();
        if (hudMouse.event.binding && (hudMouse.pending || !MouseCurrent())) CancelHudMouse(MMS_UI_CANCEL_STALE);
#endif
        if (!last.region) return;
        if (pendingCancel) { Cancel(pendingCancel); return; }
        const auto it = regions.find(last.region);
        if (it == regions.end() || !Current(it->second)) Cancel(MMS_UI_CANCEL_STALE);
        else if (window && GetCapture() != window) Cancel(MMS_UI_CANCEL_CAPTURE);
    }
    bool Down(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, HWND panel) {
        if (GetCapture() || !IsWindowEnabled(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
        RECT client{};
        POINT px{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (panel && !PanelPoint(panel, hwnd, px)) return false;
        const HWND mount = panel ? GetParent(panel) : nullptr;
        if (!GetClientRect(hwnd, &client) || !PtInRect(&client, px)) return false;
        const MmsHandle exclusive = !panel ? CanvasHit(lp) : 0;
        for (const auto& [id, region] : regions) {
            if (exclusive ? (id != exclusive) : IsCanvasRegion(id)) continue;
            if (region.panel.root != panel || (panel && region.panel.host != hwnd)) continue;
            const auto& d = region.desc;
            MmsUiPointerEventV1 press{Header<MmsUiPointerEventV1>(), id, d.target, d.geometryRevision};
            press.kind = MMS_UI_POINTER_DOWN;
            Point(press, region, message, wp, px);
            const auto& local = press.localDip;
            if (local.x < d.x || local.x >= d.x + d.width || local.y < d.y || local.y >= d.y + d.height ||
                !Current(region)) continue;
            last = press;
            wantCapture = wantFocus = false;
            uint32_t disposition = 0;
            const auto result = Notify(region, disposition);
            if (result || pendingCancel || !Current(region)) {
                Finish(pendingCancel ? pendingCancel : result ? MMS_UI_CANCEL_ERROR : MMS_UI_CANCEL_STALE);
                consumeUp = true;
                consumedMount = mount;
                return true;
            }
            if (disposition == MMS_UI_INPUT_PASS) {
                registry.Paint().EndPreview();
                DiscardDraft();
                last = {};
                timeline = {};
                curve = {};
                if (exclusive) {
                    consumeUp = true;
                    consumedMount = nullptr;
                    return true;
                }
                if (GetCapture()) return true;
                continue;
            }
            consumeUp = true;
            consumedMount = mount;
            if (draft.owner && !draft.Timeline() && !draft.display) {
                if (const auto r = OpenDraft()) {
                    DiscardDraft(r);
                    Finish(MMS_UI_CANCEL_ERROR);
                    return true;
                }
                if (pendingCancel || !Current(region)) {
                    Finish(pendingCancel ? pendingCancel : MMS_UI_CANCEL_STALE);
                    return true;
                }
            }
            const auto focus = [&] {
                if (wantFocus && GetActiveWindow() == hwnd && GetFocus() != hwnd) {
                    settingHostFocus = true;
                    SetFocus(hwnd);
                    settingHostFocus = false;
                }
            };
            if (!draft.move) focus();
            if (wantCapture && !pendingCancel && !GetCapture()) {
                SetCapture(hwnd);
                if (GetCapture() == hwnd) window = hwnd;
            }
            if (!pendingCancel && wantCapture && !window) pendingCancel = MMS_UI_CANCEL_CAPTURE;
            if (!pendingCancel && !Current(region)) pendingCancel = MMS_UI_CANCEL_STALE;
            if (!pendingCancel && draft.move) {
                if (const auto r = OpenDraft()) {
                    DiscardDraft(r);
                    pendingCancel = MMS_UI_CANCEL_ERROR;
                } else if (!pendingCancel) {
                    // Focus loss may synchronously change the previous control's
                    // selection. Freeze all participants before notifying it.
                    focus();
                    if (!pendingCancel && (!Current(region) || GetCapture() != window ||
                                           !draft.movement->SourceCurrent()))
                        pendingCancel = MMS_UI_CANCEL_STALE;
                }
            }
            if (pendingCancel || !wantCapture) Finish(pendingCancel);
            else registry.Paint().AcceptPreview();
            return true;
        }
        return false;
    }
    bool Dispatch(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, bool allowed, HWND panel) {
        if (GetCurrentThreadId() != thread) return false;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (IsGestureMessage(message))
            return GestureMessage(hwnd, panel ? panel : hwnd, message, wp, allowed);
        if (gesture.binding) {
            if (const auto reason = GestureInterruption(message, wp, lp)) {
                CancelGesture(reason);
                if (reason == MMS_UI_CANCEL_ESCAPE) return true;
            }
        }
        if (!panel && HudMouseMessage(hwnd, 0, message, wp, lp, allowed)) return true;
#endif
        // Only our own release to NULL is expected. A second transfer
        // during the synchronous notification retires the pending edit.
        if (releasing && message == WM_CAPTURECHANGED && !lp) {
            releasing = false;
            return true;
        }
        if (last.region) {
            // Menu and accelerator commands can change timeline marks without
            // a journal entry. Retire the gesture before dispatching the command.
            if (message == WM_COMMAND && (draft.display || (draft.Timeline() && !lp))) {
                Cancel(MMS_UI_CANCEL_HOST);
                return false;
            }
            // The native layout owner defers publication during a callback.
            // Block the old geometry until that deferred pass succeeds.
            if (busy && (message == WM_SIZE || message == WM_DPICHANGED)) {
                registry.Catalog().InvalidateEditorGeometry();
                republish = true;
                Cancel(message == WM_SIZE && wp == SIZE_MINIMIZED ? MMS_UI_CANCEL_HIDDEN : MMS_UI_CANCEL_STALE);
                return false;
            }
            if ((message >= WM_RBUTTONDOWN && message <= WM_MBUTTONDBLCLK) ||
                message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) return true;
            if (const auto reason = CancelReason(message, wp, lp)) {
                if (message == WM_CAPTURECHANGED && window && GetCapture() == window) return true;
                Cancel(reason);
                return reason == MMS_UI_CANCEL_ESCAPE || message == WM_CAPTURECHANGED || message == WM_CANCELMODE;
            }
        }
        const bool down = message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK;
        const bool up = message == WM_LBUTTONUP;
        if (!down && !up && message != WM_MOUSEMOVE) return false;
        if (completing) return true;
        if (busy) {
            if (up && last.region) Cancel(MMS_UI_CANCEL_HOST);
            return last.region != 0;
        }
        if (!last.region && consumeUp) {
            if (down || up) consumedMount = nullptr;
            // A host divider can take a new press before the region pass.
            // Never steal the release of its newly acquired capture.
            if (GetCapture() == hwnd) { consumeUp = false; return false; }
            if (down || up) consumeUp = false;
            if (!down) return up || (wp & MK_LBUTTON);
        }
        if (!last.region && (!down || !allowed || regions.empty() || registry.InCallback())) return false;
        if (last.region && (pendingCancel || registry.InCallback())) {
            Cancel(MMS_UI_CANCEL_HOST);
            if (up) consumeUp = false;
            return true;
        }
        if (last.region && down) {
            if (draft.owner) Cancel(MMS_UI_CANCEL_HOST);
            return true;
        }
        busy = true;
        struct Reset { Impl& router; ~Reset() { router.EndDispatch(); } } reset{*this};
        if (down) return Down(hwnd, message, wp, lp, panel);
        if (up) { consumeUp = false; consumedMount = nullptr; }
        const auto it = regions.find(last.region);
        if (!allowed || (draft.owner && !up && !(wp & MK_LBUTTON))) Finish(MMS_UI_CANCEL_HOST);
        else if (!window || window != hwnd || GetCapture() != hwnd) Finish(MMS_UI_CANCEL_CAPTURE);
        else if (it == regions.end() || !Current(it->second)) Finish(MMS_UI_CANCEL_STALE);
        else {
            last.kind = up ? MMS_UI_POINTER_UP : MMS_UI_POINTER_MOVE;
            Point(last, it->second, message, wp, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (draft.marquee && !draft.panelMarquee) {
                if (const auto status=SampleMarquee()) {
                    DiscardDraft(status);
                    Finish(status==MMS_E_STALE ? MMS_UI_CANCEL_STALE : MMS_UI_CANCEL_ERROR);
                    return true;
                }
            }
            draft.updated = false;
            uint32_t disposition = 0;
            const auto r = Notify(it->second, disposition);
            if (r || pendingCancel) Finish(pendingCancel ? pendingCancel : MMS_UI_CANCEL_ERROR);
            else if (draft.owner && disposition != MMS_UI_INPUT_HANDLED) Finish(MMS_UI_CANCEL_RELEASE);
            else if (GetCapture() != window) Finish(MMS_UI_CANCEL_CAPTURE);
            else if (!Current(it->second)) Finish(MMS_UI_CANCEL_STALE);
            else if (up) Finish(0);
            else {
                if (draft.updated && !draft.marquee) {
                    if (const auto result = ApplyDraft()) {
                        DiscardDraft(result);
                        Finish(MMS_UI_CANCEL_ERROR);
                        return true;
                    }
                    if (pendingCancel || GetCapture() != window || !Current(it->second)) {
                        Finish(pendingCancel ? pendingCancel : GetCapture() != window ?
                            MMS_UI_CANCEL_CAPTURE : MMS_UI_CANCEL_STALE);
                        return true;
                    }
                    draft.Paint();
                }
                registry.Paint().AcceptPreview();
            }
        }
        return true;
    }
};

UiInputRouter::UiInputRouter(UiRegistry& registry) : impl_(std::make_unique<Impl>(registry)) {}
UiInputRouter::~UiInputRouter() = default;
bool UiInputRouter::Busy() const noexcept {
    return impl_->busy || impl_->parameters.Reading() || impl_->selection.Reading();
}
bool UiInputRouter::Completing() const noexcept { return impl_->completing; }
bool UiInputRouter::CurveEditing() const noexcept {
    return impl_->parameters.Pending() || (impl_->last.region && impl_->draft.owner &&
                                          !impl_->draft.Timeline() && !impl_->draft.display);
}
bool UiInputRouter::DisplayEditing() const noexcept {
    return impl_->last.region && impl_->draft.display;
}
void UiInputRouter::SetDisplayDraftFactory(UiDisplayDraftFactory factory) {
    impl_->displayFactory = std::move(factory);
}
bool UiInputRouter::TimelineEditing() const noexcept {
    return impl_->selection.Pending() || (impl_->last.region && impl_->draft.Timeline());
}
bool UiInputRouter::PlanningTimeline() const noexcept {
    return impl_->planning && !impl_->notifying && !impl_->registry.InCallback();
}
void UiInputRouter::SetTimelineDraftFactory(TimelineKeyReader reader, UiTimelineDraftFactory factory) {
    impl_->keyReader = std::move(reader);
    impl_->timelineFactory = std::move(factory);
}
void UiInputRouter::SetSelectionProvider(std::unique_ptr<TimelineSelectionProvider> provider) {
    impl_->selection.provider = std::move(provider);
}
bool UiInputRouter::CanObserveSelection() const noexcept { return bool(impl_->selection.provider); }
MmsResult UiInputRouter::ObserveSelection(MmsTimelineSelectionV1& view, TimelineSelectionBaseline& last,
                                           bool& changed) {
    if (Busy() || Completing() || TimelineEditing() || CurveEditing() || DisplayEditing()) return MMS_E_BUSY;
    if (!CanObserveSelection()) return MMS_E_UNSUPPORTED;
    impl_->completing = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{impl_->completing};
    view = {Header<MmsTimelineSelectionV1>(),impl_->registry.Refresh().ProjectEpoch()};
    return impl_->selection.provider->Observe(view,last,changed);
}
MmsResult UiInputRouter::ObserveModelSelection(MmsModelSelectionV1& view, ModelSelectionBaseline& last,
                                              bool& changed) {
    if (Busy() || Completing() || TimelineEditing() || CurveEditing() || DisplayEditing()) return MMS_E_BUSY;
    if (!CanObserveSelection()) return MMS_E_UNSUPPORTED;
    impl_->completing = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{impl_->completing};
    view = {Header<MmsModelSelectionV1>(), {}, impl_->registry.Refresh().ProjectEpoch()};
    return impl_->selection.provider->ObserveMembers(view,last,changed);
}
MmsResult UiInputRouter::ObserveRowSelection(MmsRowSelectionV1& view, RowSelectionBaseline& last, bool& changed) {
    if (Busy() || Completing() || TimelineEditing() || CurveEditing() || DisplayEditing()) return MMS_E_BUSY;
    if (!CanObserveSelection()) return MMS_E_UNSUPPORTED;
    impl_->completing = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{impl_->completing};
    view = {Header<MmsRowSelectionV1>(),impl_->registry.Refresh().ProjectEpoch()};
    return impl_->selection.provider->ObserveRows(view,last,changed);
}
void UiInputRouter::SetCurveDraftFactory(UiCurveDraftFactory factory) { impl_->factory = std::move(factory); }
void UiInputRouter::SetParameterDraftFactory(UiParameterDraftFactory factory, std::function<MmsResult()> access) {
    impl_->parameterFactory = std::move(factory);
    impl_->parameterAccess = std::move(access);
}
void UiInputRouter::SetCurveParameters(CurveParameterReader read, CurveParameterPreview preview, CurveParameterCommit commit) {
    impl_->parameters.read = std::move(read);
    impl_->parameters.preview = std::move(preview);
    impl_->parameters.commit = std::move(commit);
}
void UiInputRouter::SetCurveSettings(CurveSettingsReader read, CurveSettingsCommit commit) {
    impl_->parameters.readSettings = std::move(read);
    impl_->parameters.commitSettings = std::move(commit);
}
void UiInputRouter::SetCurveCommandGate(std::function<bool()> gate) { impl_->parameters.gate = std::move(gate); }
MmsResult UiInputRouter::FinishEditorCommand(UiClient& c, MmsResult result) noexcept {
    if (impl_->selection.Pending())
        return impl_->selection.Finish(c, result, impl_->completing, impl_->parameters.gate);
    return impl_->parameters.Finish(c, result, impl_->completing);
}
bool UiInputRouter::Active() const noexcept {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (impl_->gesture.binding || impl_->hudMouse.event.binding) return true;
#endif
    return impl_->last.region != 0;
}
bool UiInputRouter::HasRegions() const noexcept {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (!impl_->streams.empty() || !impl_->hudBindings.empty() || impl_->hudTail.window) return true;
#endif
    return !impl_->regions.empty() || impl_->consumeUp;
}
bool UiInputRouter::PreviewCurrent() const noexcept {
    if (GetCurrentThreadId() != impl_->thread || impl_->pendingCancel) return false;
    if (const auto slot = impl_->FindCanvasRegion(impl_->last.region); slot < UiPaintLayers::kCanvasSlots && !impl_->CanvasCurrent(slot)) return false;
    if (!impl_->timeline.part && !impl_->curve.mode && !impl_->draft.display &&
        !impl_->draft.parameter && !impl_->draft.panelMove) return true;
    const auto region = impl_->regions.find(impl_->last.region);
    return region != impl_->regions.end() && impl_->Current(region->second);
}
MmsResult UiInputRouter::BindTimeline(UiClient& owner, const MmsUiTimelineViewV1& view, MmsHandle region) noexcept {
    if (auto r = PreviewTarget(owner, region, view.target, view.geometryRevision)) return r;
    if (impl_->last.kind != MMS_UI_POINTER_DOWN) return MMS_E_NOT_READY;
    if (impl_->timeline.part || impl_->curve.mode) return MMS_E_CONFLICT;
    impl_->timeline = view;
    return MMS_OK;
}
MmsResult UiInputRouter::ApplyTimelineScroll(UiClient& c, const MmsUiTimelineViewV1* expected,
                                             const MmsUiTimelineScrollV1* request) noexcept {
    auto& router = *impl_;
    if (auto r = router.Check(c)) return r;
    if (!c.timelineScrollAllowed) return MMS_E_UNSUPPORTED;
    return Boundary([&] {
        return router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageScroll(c, expected, request, router.parameters.gate);
    });
}
MmsResult UiInputRouter::ApplyTimelineSeek(UiClient& c, const MmsUiTimelineViewV1* expected,
                                           int32_t targetFrame, uint32_t flags) noexcept {
    auto& router = *impl_;
    if (auto r = router.Check(c)) return r;
    if (!c.timelineSeekAllowed) return MMS_E_UNSUPPORTED;
    return Boundary([&] {
        return router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageSeek(c, expected, targetFrame, flags, router.parameters.gate);
    });
}
MmsResult UiInputRouter::ApplyTimelineEditMode(UiClient& c, const MmsUiTimelineViewV1* expected,
                                               int32_t editMode) noexcept {
    auto& router = *impl_;
    if (auto r = router.Check(c)) return r;
    if (!c.timelineModeAllowed) return MMS_E_UNSUPPORTED;
    return Boundary([&] {
        return router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageEditMode(c, expected, editMode, router.parameters.gate);
    });
}
MmsResult UiInputRouter::ApplyTimelineSelectModel(UiClient& c, const MmsUiTimelineViewV1* expected,
                                                  const MmsObjectRef* model) noexcept {
    auto& router = *impl_;
    if (auto r = router.Check(c)) return r;
    if (!c.timelineModeAllowed) return MMS_E_UNSUPPORTED;
    return Boundary([&] {
        return router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageSelectModel(c, expected, model, router.parameters.gate);
    });
}
MmsResult UiInputRouter::BindCurve(UiClient& owner, const MmsUiCurveViewV1& view, MmsHandle region) noexcept {
    if (auto r = PreviewTarget(owner, region, view.target, view.geometryRevision)) return r;
    if (impl_->last.kind != MMS_UI_POINTER_DOWN) return MMS_E_NOT_READY;
    if (impl_->timeline.part || impl_->curve.mode) return MMS_E_CONFLICT;
    impl_->curve = view;
    return MMS_OK;
}
MmsResult UiInputRouter::PreviewTarget(const UiClient& owner, MmsHandle region, const MmsUiTargetRefV1& target,
                                       uint64_t revision) const noexcept {
    if (GetCurrentThreadId() != impl_->thread) return MMS_E_THREAD;
    const auto& event = impl_->last;
    if (impl_->notifying != &owner || !impl_->registry.DirectCallback() || impl_->pendingCancel ||
        (event.kind != MMS_UI_POINTER_DOWN && event.kind != MMS_UI_POINTER_MOVE)) return MMS_E_NOT_READY;
    if (event.region != region || event.target.element != target.element) return MMS_E_ARGUMENT;
    if (event.target.instanceGeneration != target.instanceGeneration || event.target.projectEpoch != target.projectEpoch ||
        event.geometryRevision != revision) return MMS_E_STALE;
    return MMS_OK;
}
void UiInputRouter::SetPanelDispatcher(PanelDispatcher dispatch) { impl_->panelDispatch = std::move(dispatch); }
bool UiInputRouter::LeavePanel(HWND mount) noexcept {
    if (GetCurrentThreadId() != impl_->thread || !mount || impl_->completing) return false;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (impl_->gesture.binding && GetParent(impl_->gesture.root) == mount) {
        impl_->CancelGesture(MMS_UI_CANCEL_HIDDEN);
        return !impl_->gesture.binding;
    }
#endif
    const auto region = impl_->regions.find(impl_->last.region);
    if (region == impl_->regions.end() || !region->second.panel.root ||
        GetParent(region->second.panel.root) != mount) return true;
    // During a callback even capture release can precede draft rollback.
    // The successor must not enter its provider until cancellation is done.
    impl_->Cancel(MMS_UI_CANCEL_HIDDEN);
    return !impl_->last.region;
}
bool UiInputRouter::PanelMessage(HWND panel, MmsHandle element, uint64_t instance, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    return impl_->PanelMessage(panel, element, instance, msg, wp, lp);
}
void UiInputRouter::DetachPanel(HWND panel, uint64_t instance) noexcept { impl_->DetachPanel(panel, instance); }
bool UiInputRouter::Dispatch(HWND window, UINT msg, WPARAM wp, LPARAM lp, bool allowStart, HWND panel) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return false;
    const bool handled = impl_->Dispatch(window, msg, wp, lp, allowStart, panel);
    if (!impl_->busy && !impl_->completing && !impl_->last.region && impl_->draft.owner && impl_->draft.submit)
        impl_->CompleteDraft();
    if (!handled && !panel && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && impl_->CanvasHit(lp)) {
        if (!GetCapture()) { impl_->consumeUp = true; impl_->consumedMount = nullptr; }
        return true;
    }
    return handled;
}
void UiInputRouter::Validate() noexcept { impl_->Validate(); }
void UiInputRouter::Cancel(uint32_t reason) noexcept { impl_->Cancel(reason); }
void UiInputRouter::Retire(UiClient& client) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    impl_->RetireHud(&client, 0, true);
#endif
    impl_->RetireShells(client);
    impl_->RetireCanvases(client);
    impl_->RetireRegions(client);
    impl_->RetireFloating(client);
    impl_->RetireDockNodes(client);
    impl_->parameters.Retire(client);
    impl_->selection.Retire(client);
    for (auto it = impl_->regions.begin(); it != impl_->regions.end();) {
        if (it->second.owner != &client) { ++it; continue; }
        if (impl_->last.region == it->first) impl_->Cancel(MMS_UI_CANCEL_STOPPING);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        impl_->DropBinding(it->second, MMS_UI_CANCEL_STOPPING);
#endif
        it = impl_->regions.erase(it);
    }
}

#define UI_DRAFT_CALL(permission, expr) \
    if (!context) return MMS_E_ARGUMENT; \
    auto& c = *static_cast<UiClient*>(context); \
    if (!c.registry) return MMS_E_NOT_READY; \
    auto& router = *c.registry->Input().impl_; \
    if (auto r = router.Check(c)) return r; \
    if (!c.permission) return MMS_E_UNSUPPORTED; \
    return Boundary([&] { return (expr); })

MmsSelectionApiV1 UiInputRouter::SelectionApi(UiClient& client) {
    MmsSelectionApiV1 api{Header<MmsSelectionApiV1>(), &client};
    api.readTimeline = [](void* context, MmsTimelineSelectionV1* out, MmsSelectionKeyV1* keys, uint32_t capacity) {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router = *c.registry->Input().impl_;
        if (auto r = router.Check(c)) return r;
        if (router.parameters.Reading() || (router.busy && router.notifying != &c)) return MMS_E_BUSY;
        return Boundary([&] { return router.selection.Read(c,out,keys,capacity); });
    };
    api.applyTimeline = [](void* context, const MmsTimelineSelectionV1* source, uint32_t op,
                          const MmsSelectionKeyV1* keys, uint32_t count) {
        UI_DRAFT_CALL(selectionEditAllowed, router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.Stage(c,source,op,keys,count,router.parameters.gate));
    };
    api.beginTimelineMove = [](void* context, MmsHandle region, const MmsTimelineSelectionV1* source,
                               uint32_t op, const MmsSelectionKeyV1* keys, uint32_t count, MmsHandle* token) {
        UI_DRAFT_CALL(selectionEditAllowed, !c.timelineEditAllowed ? MMS_E_UNSUPPORTED :
            !source ? MMS_E_ARGUMENT : !c.inputActive ? MMS_E_NOT_READY :
            router.BeginMove(c,region,token,source,op,keys,count));
    };
    api.beginPanelMove = [](void* context, MmsHandle region, const MmsTimelineSelectionV1* source,
                            const MmsSelectionKeyV1* anchor, uint32_t op, const MmsSelectionKeyV1* keys,
                            uint32_t count, MmsHandle* token) {
        UI_DRAFT_CALL(selectionEditAllowed, !c.timelineEditAllowed ? MMS_E_UNSUPPORTED :
            !source || !anchor ? MMS_E_ARGUMENT : !c.inputActive ? MMS_E_NOT_READY :
            router.BeginMove(c,region,token,source,op,keys,count,anchor));
    };
    api.readTimelineRange = [](void* context,const MmsTimelineSelectionV1* expected,const MmsUiTimelineViewV1* grid,
                               const MmsTimelineRangeV1* range,MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count) {
        if (!context) return MMS_E_ARGUMENT;
        auto& c=*static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router=*c.registry->Input().impl_;
        if (auto r=router.Check(c)) return r;
        if (router.parameters.Reading() || (router.busy && router.notifying!=&c)) return MMS_E_BUSY;
        return Boundary([&]{return router.selection.ReadRange(c,expected,grid,range,keys,capacity,count);});
    };
    api.readPanelRange = [](void* context,const MmsTimelineSelectionV1* expected,
                            const MmsTimelinePanelTrackV1* tracks,uint32_t trackCount,const MmsTimelineRangeV1* bounds,
                            MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count) {
        if (!context) return MMS_E_ARGUMENT;
        auto& c=*static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router=*c.registry->Input().impl_;
        if (auto r=router.Check(c)) return r;
        if (router.parameters.Reading() || (router.busy && router.notifying!=&c)) return MMS_E_BUSY;
        return Boundary([&]{return router.selection.ReadPanelRange(c,expected,tracks,trackCount,bounds,keys,capacity,count);});
    };
    api.beginPanelMarquee = [](void* context,MmsHandle region,const MmsTimelineSelectionV1* expected,
                               const MmsTimelinePanelTrackV1* tracks,uint32_t trackCount,const MmsTimelineRangeV1* bounds,
                               int32_t frame,uint32_t row,uint32_t op,MmsHandle* out) {
        UI_DRAFT_CALL(selectionEditAllowed,!bounds ? MMS_E_ARGUMENT :
            router.BeginMarquee(c,region,expected,op,out,bounds,tracks,trackCount,frame,row));
    };
    api.updatePanelMarquee = [](void* context,MmsHandle token,int32_t frame,uint32_t row) {
        UI_DRAFT_CALL(selectionEditAllowed,router.UpdatePanelMarquee(c,token,frame,row));
    };
    api.beginMarquee = [](void* context,MmsHandle region,const MmsTimelineSelectionV1* expected,
                          uint32_t op,MmsHandle* out) {
        UI_DRAFT_CALL(selectionEditAllowed,router.BeginMarquee(c,region,expected,op,out));
    };
    api.readMarquee = [](void* context,MmsHandle token,MmsTimelineRangeV1* range,
                         MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count) {
        UI_DRAFT_CALL(selectionEditAllowed,router.ReadMarquee(c,token,range,keys,capacity,count));
    };
    api.commitMarquee = [](void* context,MmsHandle token) {
        UI_DRAFT_CALL(selectionEditAllowed,router.EndMarquee(c,token,true));
    };
    api.cancelMarquee = [](void* context,MmsHandle token) {
        UI_DRAFT_CALL(selectionEditAllowed,router.EndMarquee(c,token,false));
    };
    api.readMarqueeResult = [](void* context,MmsHandle token,MmsResult* out) {
        UI_DRAFT_CALL(selectionEditAllowed,router.MarqueeResult(c,token,out));
    };
    api.readModelMembers = [](void* context, MmsModelSelectionV1* out, MmsModelMemberV1* members, uint32_t capacity) {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router = *c.registry->Input().impl_;
        if (auto r = router.Check(c)) return r;
        if (router.parameters.Reading() || (router.busy && router.notifying != &c)) return MMS_E_BUSY;
        return Boundary([&] { return router.selection.ReadMembers(c,out,members,capacity); });
    };
    api.applyModelMembers = [](void* context, const MmsModelSelectionV1* source, uint32_t op,
                               const MmsModelMemberV1* members, uint32_t count) {
        UI_DRAFT_CALL(membersEditAllowed, router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageMembers(c,source,op,members,count,router.parameters.gate));
    };
    api.readRows = [](void* context, MmsRowSelectionV1* out, MmsObjectRef* selected, uint32_t capacity) {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router = *c.registry->Input().impl_;
        if (auto r = router.Check(c)) return r;
        if (router.parameters.Reading() || (router.busy && router.notifying != &c)) return MMS_E_BUSY;
        return Boundary([&] { return router.selection.ReadRows(c,out,selected,capacity); });
    };
    api.applyRows = [](void* context, const MmsRowSelectionV1* source, uint32_t op,
                       const MmsTimelineRowV1* rows, uint32_t count) {
        UI_DRAFT_CALL(membersEditAllowed, router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageRows(c,source,op,rows,count,router.parameters.gate));
    };
    api.applyModelGroups = [](void* context, const MmsModelSelectionV1* expected,
                              const MmsModelGroupStateV1* groups, uint32_t count) {
        UI_DRAFT_CALL(membersEditAllowed, router.parameters.Pending() ? MMS_E_CONFLICT :
            router.selection.StageGroups(c,expected,groups,count,router.parameters.gate));
    };
    const auto readMarks = [](void* context, auto* out, uint8_t* marks, uint32_t capacity) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<UiClient*>(context);
        if (!c.registry) return MMS_E_NOT_READY;
        auto& router = *c.registry->Input().impl_;
        if (auto r = router.Check(c)) return r;
        if (router.parameters.Reading()) return MMS_E_BUSY;
        return Boundary([&] { return router.selection.ReadMarks(c,out,marks,capacity); });
    };
    api.readModelMarks = readMarks;
    api.readBoneEdits = readMarks;
    return api;
}

MmsUiDisplayEditApiV1 UiInputRouter::DisplayEditApi(UiClient& client) {
    MmsUiDisplayEditApiV1 api{Header<MmsUiDisplayEditApiV1>(), &client};
    api.beginDraft = [](void* context, MmsHandle region, const MmsDisplayKeyModelEditV1* input, MmsHandle* out) {
        UI_DRAFT_CALL(displayEditAllowed, router.BeginDisplay(c, region, input, out));
    };
    api.updateDraft = [](void* context, MmsHandle token, const MmsDisplayKeyModelEditV1* input) {
        UI_DRAFT_CALL(displayEditAllowed, router.UpdateDisplay(c, token, input));
    };
    api.commitDraft = [](void* context, MmsHandle token) {
        UI_DRAFT_CALL(displayEditAllowed, router.FinishDisplay(c, token, true));
    };
    api.cancelDraft = [](void* context, MmsHandle token) {
        UI_DRAFT_CALL(displayEditAllowed, router.FinishDisplay(c, token, false));
    };
    api.readDraft = [](void* context, MmsHandle token, MmsDisplayKeyPreviewV1* out, uint8_t* ik,
                       uint32_t ikCapacity, MmsDisplayParentStateV1* parents, uint32_t parentCapacity) {
        UI_DRAFT_CALL(displayEditAllowed, router.ReadDisplay(c,token,out,ik,ikCapacity,parents,parentCapacity));
    };
    api.readResult = [](void* context, MmsHandle token, MmsResult* out) {
        UI_DRAFT_CALL(displayEditAllowed, router.DisplayResult(c, token, out));
    };
    return api;
}

MmsUiTimelineEditApiV1 UiInputRouter::TimelineEditApi(UiClient& client) {
    MmsUiTimelineEditApiV1 api{Header<MmsUiTimelineEditApiV1>(), &client};
    api.readKey = [](void* context, const MmsUiTimelineViewV1* view, int32_t frame, uint32_t row, uint32_t* flags) {
        UI_DRAFT_CALL(timelineEditAllowed, router.ReadKey(c, view, frame, row, flags));
    };
    api.beginDraft = [](void* context, MmsHandle region, MmsHandle* out) {
        UI_DRAFT_CALL(timelineEditAllowed, router.BeginMove(c, region, out));
    };
    api.updateDraft = [](void* context, MmsHandle token, int32_t target) {
        UI_DRAFT_CALL(timelineEditAllowed, router.UpdateMove(c, token, target));
    };
    api.commitDraft = [](void* context, MmsHandle token) {
        UI_DRAFT_CALL(timelineEditAllowed, router.SubmitDraft(c, token, true));
    };
    api.cancelDraft = [](void* context, MmsHandle token) {
        UI_DRAFT_CALL(timelineEditAllowed, router.CancelDraft(c, token, true));
    };
    api.readDraft = [](void* context, MmsHandle token, int32_t* out) {
        UI_DRAFT_CALL(timelineEditAllowed, router.ReadDraft(c, token, out));
    };
    api.readResult = [](void* context, MmsHandle token, MmsResult* out) {
        UI_DRAFT_CALL(timelineEditAllowed, router.ReadResult(c, token, out, true));
    };
    api.readCommittedFrame = [](void* context, MmsHandle token, int32_t* out) {
        UI_DRAFT_CALL(timelineEditAllowed, router.ReadCommittedFrame(c, token, out));
    };
    return api;
}

MmsUiCurveEditApiV1 UiInputRouter::CurveEditApi(UiClient& client) {
    MmsUiCurveEditApiV1 api{Header<MmsUiCurveEditApiV1>(), &client};
#define CURVE_EDIT_CALL(expr) UI_DRAFT_CALL(curveEditAllowed, router.parameters.Reading() ? MMS_E_BUSY : (expr))
    api.beginDraft = [](void* context, MmsHandle region, uint32_t grip, MmsHandle* out) {
        CURVE_EDIT_CALL(router.BeginDraft(c, region, grip, out));
    };
    api.updateDraft = [](void* context, MmsHandle token, const MmsUiGeometryPointV1* value) {
        CURVE_EDIT_CALL(router.UpdateDraft(c, token, value));
    };
    api.commitDraft = [](void* context, MmsHandle token) { CURVE_EDIT_CALL(router.SubmitDraft(c, token)); };
    api.cancelDraft = [](void* context, MmsHandle token) { CURVE_EDIT_CALL(router.CancelDraft(c, token)); };
    api.readDraft = [](void* context, MmsHandle token, MmsUiGeometryPointV1* out) {
        CURVE_EDIT_CALL(router.ReadDraft(c, token, out));
    };
    api.readResult = [](void* context, MmsHandle token, MmsResult* out) {
        CURVE_EDIT_CALL(router.ReadResult(c, token, out));
    };
    api.readParameters = [](void* context, MmsUiCurveParametersV1* out) {
        CURVE_EDIT_CALL(router.ReadParameters(c, out));
    };
    api.previewParameter = [](void* context, const MmsUiCurveParametersV1* source, uint32_t grip,
                               const MmsUiGeometryPointV1* point, MmsUiGeometryPointV1* out) {
        CURVE_EDIT_CALL(router.PreviewParameter(c, source, grip, point, out));
    };
    api.applyParameter = [](void* context, const MmsUiCurveParametersV1* source, uint32_t grip,
                             const MmsUiGeometryPointV1* point) {
        CURVE_EDIT_CALL(router.selection.Pending() ? MMS_E_CONFLICT :
            router.parameters.Evaluate(c, source, grip, point, nullptr, true));
    };
#undef CURVE_EDIT_CALL
    api.readSettings = [](void* context, MmsUiCurveSettingsV1* out) {
        UI_DRAFT_CALL(curveSettingsAllowed, router.parameters.ReadSettings(c, out));
    };
    api.applySettings = [](void* context, const MmsUiCurveSettingsV1* source, const MmsUiCurveOptionsV1* options) {
        UI_DRAFT_CALL(curveSettingsAllowed, router.selection.Pending() ? MMS_E_CONFLICT :
            router.parameters.ApplySettings(c, source, options));
    };
#undef UI_DRAFT_CALL
    return api;
}

#define INPUT_CALL(expr) \
    if (!context) return MMS_E_ARGUMENT; \
    auto& c = *static_cast<UiClient*>(context); \
    if (!c.registry) return MMS_E_NOT_READY; \
    auto& router = *c.registry->Input().impl_; \
    return Boundary([&] { return (expr); })
void UiInputRouter::SetWorkspaceEnabled(bool enabled) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->workspaceEnabled = enabled;
    if (!enabled) {
        impl_->DeactivateActiveShell(MMS_UI_SHELL_DEACTIVATE_SAFE_UI);
        impl_->RemoveAllCanvases(MMS_UI_CANCEL_HOST);
        impl_->ReleaseAllRegions();
        impl_->ReleaseAllFloating();
    }
}
void UiInputRouter::SetWorkspaceRegionHandler(std::function<MmsResult(uint32_t)> handler) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->regionHandler = std::move(handler);
}
void UiInputRouter::SetWorkspaceFloatingHost(WorkspaceFloatingHost host) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->floatingHost = std::move(host);
}
void UiInputRouter::SetWorkspaceShellHost(WorkspaceShellHost host) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->shellHost = std::move(host);
}
void UiInputRouter::SetWorkspaceShellPanelHost(WorkspaceShellPanelHost host) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->shellPanelHost = std::move(host);
}
void UiInputRouter::SetWorkspaceShellSurfaceHost(WorkspaceShellSurfaceHost host) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->shellSurfaceHost = std::move(host);
}
void UiInputRouter::NotifyFloatingWindowClosed(MmsHandle handle) noexcept {
    if (GetCurrentThreadId() != impl_->thread) return;
    impl_->NotifyFloatingClosed(handle);
}
bool UiInputRouter::HasWorkspaceCanvas() const noexcept {
    return impl_->CanvasHasAny();
}
bool UiInputRouter::PaintWorkspaceCanvas(HDC dc, const RECT& dirty, const RECT& bounds, size_t slot) noexcept {
    return impl_->PaintCanvas(dc, dirty, bounds, slot);
}
MmsUiWorkspaceApiV1 UiInputRouter::WorkspaceApi(UiClient& client) {
    MmsUiWorkspaceApiV1 api{Header<MmsUiWorkspaceApiV1>(), &client};
    api.queryCanvas = [](void* context, const MmsUiTargetRefV1* target, uint64_t revision, MmsUiCanvasStateV1* out) {
        INPUT_CALL(router.QueryCanvas(c, target, revision, out));
    };
    api.mountCanvas = [](void* context, const MmsUiCanvasFrameV1* frame,
                         void* user, MmsUiPointerCallbackV1 callback, MmsHandle* out) {
        INPUT_CALL(router.MountCanvas(c, frame, user, callback, out));
    };
    api.presentCanvas = [](void* context, MmsHandle handle, const MmsUiCanvasFrameV1* frame) {
        INPUT_CALL(router.PresentCanvas(c, handle, frame, false));
    };
    api.previewCanvas = [](void* context, MmsHandle handle, const MmsUiCanvasFrameV1* frame) {
        INPUT_CALL(router.PresentCanvas(c, handle, frame, true));
    };
    api.releaseCanvas = [](void* context, MmsHandle handle) {
        INPUT_CALL(router.ReleaseCanvas(c, handle));
    };
    api.queryRegions = [](void* context, uint32_t* supported, uint32_t* hidden, uint32_t* owned) {
        INPUT_CALL(router.QueryRegions(c, supported, hidden, owned));
    };
    api.acquireRegion = [](void* context, uint32_t region, MmsHandle* out) {
        INPUT_CALL(router.AcquireRegion(c, region, out));
    };
    api.releaseRegion = [](void* context, MmsHandle lease) {
        INPUT_CALL(router.ReleaseRegion(c, lease));
    };
    api.openFloatingWindow = [](void* context, const MmsUiFloatingWindowDescV1* desc, MmsHandle* out) {
        INPUT_CALL(router.OpenFloatingWindow(c, desc, out));
    };
    api.closeFloatingWindow = [](void* context, MmsHandle window) {
        INPUT_CALL(router.CloseFloatingWindow(c, window));
    };
    api.setFloatingBounds = [](void* context, MmsHandle window, int32_t x, int32_t y,
                               uint32_t width, uint32_t height, uint32_t flags) {
        INPUT_CALL(router.SetFloatingBounds(c, window, x, y, width, height, flags));
    };
    api.queryFloatingWindow = [](void* context, MmsHandle window, MmsUiFloatingWindowStateV1* out) {
        INPUT_CALL(router.QueryFloatingWindow(c, window, out));
    };
    api.savePreset = [](void* context, MmsString name) {
        INPUT_CALL(router.SavePreset(c, name));
    };
    api.applyPreset = [](void* context, MmsString name) {
        INPUT_CALL(router.ApplyPreset(c, name));
    };
    api.deletePreset = [](void* context, MmsString name) {
        INPUT_CALL(router.DeletePreset(c, name));
    };
    api.listPresets = [](void* context, MmsUiWorkspacePresetInfoV1* out, uint32_t capacity, uint32_t* count) {
        INPUT_CALL(router.ListPresets(c, out, capacity, count));
    };
    api.exportPresetJson = [](void* context, MmsString name, char* out, uint32_t capacity, uint32_t* written) {
        INPUT_CALL(router.ExportPresetJson(c, name, out, capacity, written));
    };
    api.importPresetJson = [](void* context, MmsString name, MmsString json) {
        INPUT_CALL(router.ImportPresetJson(c, name, json));
    };
    api.queryDockTree = [](void* context, MmsUiDockTreeInfoV1* info, MmsUiDockNodeV1* nodes,
                           uint32_t capacity, uint32_t* count) {
        INPUT_CALL(router.QueryDockTree(c, info, nodes, capacity, count));
    };
    api.setDockTree = [](void* context, const MmsUiDockNodeV1* nodes, uint32_t count,
                         uint64_t expectedRevision) {
        INPUT_CALL(router.SetDockTree(c, nodes, count, expectedRevision));
    };
    api.dockPanel = [](void* context, MmsString elementId, uint32_t targetNodeId,
                       uint32_t zone, float splitRatio, uint32_t* outNodeId) {
        INPUT_CALL(router.DockPanel(c, elementId, targetNodeId, zone, splitRatio, outNodeId));
    };
    api.setSplitRatio = [](void* context, uint32_t splitNodeId, float ratio) {
        INPUT_CALL(router.SetSplitRatio(c, splitNodeId, ratio));
    };
    api.setActiveTab = [](void* context, uint32_t tabGroupNodeId, uint32_t activeIndex, uint32_t flags) {
        INPUT_CALL(router.SetActiveTab(c, tabGroupNodeId, activeIndex, flags));
    };
    return api;
}
MmsUiShellApiV1 UiInputRouter::ShellApi(UiClient& client) {
    MmsUiShellApiV1 api{Header<MmsUiShellApiV1>(), &client};
    api.registerShell = [](void* context, const MmsUiShellDescV1* desc, MmsHandle* out) {
        INPUT_CALL(router.RegisterShell(c, desc, out));
    };
    api.unregisterShell = [](void* context, MmsHandle shell) {
        INPUT_CALL(router.UnregisterShell(c, shell));
    };
    api.activateShell = [](void* context, MmsHandle shell) {
        INPUT_CALL(router.ActivateShell(c, shell));
    };
    api.deactivateShell = [](void* context, MmsHandle shell) {
        INPUT_CALL(router.DeactivateShell(c, shell));
    };
    api.setViewport = [](void* context, MmsHandle shell, const MmsUiShellViewportV1* vp) {
        INPUT_CALL(router.SetShellViewport(c, shell, vp));
    };
    api.queryState = [](void* context, MmsUiShellStateV1* out) {
        INPUT_CALL(router.QueryShellState(c, out));
    };
    api.listPanels = [](void* context, MmsHandle shell, MmsUiShellPanelInfoV1* out,
                        uint32_t capacity, uint32_t* count) {
        INPUT_CALL(router.ListShellPanels(c, shell, out, capacity, count));
    };
    api.mountPanel = [](void* context, MmsHandle shell, MmsString elementId, uintptr_t parentWindow,
                        const MmsUiRectV1* bounds, uint32_t dpi, uint32_t visible) {
        INPUT_CALL(router.MountShellPanel(c, shell, elementId, parentWindow, bounds, dpi, visible));
    };
    api.unmountPanel = [](void* context, MmsHandle shell, MmsString elementId) {
        INPUT_CALL(router.UnmountShellPanel(c, shell, elementId));
    };
    api.focusPanel = [](void* context, MmsHandle shell, MmsString elementId) {
        INPUT_CALL(router.FocusShellPanel(c, shell, elementId));
    };
    api.queryViewportSurfaceCaps = [](void* context, MmsHandle shell, uint32_t* capsMask, uint64_t* deviceGeneration) {
        INPUT_CALL(router.QueryShellViewportSurfaceCaps(c, shell, capsMask, deviceGeneration));
    };
    api.acquireViewportSurface = [](void* context, MmsHandle shell, MmsUiShellViewportSurfaceV1* out) {
        INPUT_CALL(router.AcquireShellViewportSurface(c, shell, out));
    };
    api.releaseViewportSurface = [](void* context, MmsHandle shell, MmsHandle lease) {
        INPUT_CALL(router.ReleaseShellViewportSurface(c, shell, lease));
    };
    return api;
}
bool UiInputRouter::ShellNcHitTest(int32_t screenX, int32_t screenY, int32_t& outHit) noexcept {
    return impl_ ? impl_->ShellNcHitTest(screenX, screenY, outHit) : false;
}
bool UiInputRouter::ShellViewportInputConsumed(uint32_t message, int32_t clientX, int32_t clientY, uint32_t modifiers) noexcept {
    return impl_ ? impl_->ShellViewportInputConsumed(message, clientX, clientY, modifiers) : false;
}
MmsUiCanvasGeometryApiV1 UiInputRouter::CanvasGeometryApi(UiClient& client) {
    MmsUiCanvasGeometryApiV1 api{Header<MmsUiCanvasGeometryApiV1>(), &client};
    api.readMap = [](void* context, const MmsUiTargetRefV1* target, uint64_t geometry,
                      uint64_t content, MmsUiCanvasMapV1* out) {
        INPUT_CALL(router.ReadCanvasMap(c, target, geometry, content, out));
    };
    api.locate = [](void* context, const MmsUiCanvasMapV1* map, uint32_t id, MmsUiCanvasPartV1* out) {
        INPUT_CALL(router.CanvasPart(c, map, id, nullptr, out));
    };
    api.hitTest = [](void* context, const MmsUiCanvasMapV1* map, const MmsUiGeometryPointV1* point, MmsUiCanvasPartV1* out) {
        INPUT_CALL(router.CanvasPart(c, map, MMS_UI_CURVE_NONE, point, out));
    };
    return api;
}
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
void UiInputRouter::SetEditorGestures(EditorGestures editor) { impl_->editor = std::move(editor); }
bool UiInputRouter::EnableTouchpad(HWND hwnd) noexcept { return mms_gesture::WindowsTouchpad::attach(hwnd); }
bool UiInputRouter::CurveMessage(HWND canvas, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    if (!canvas || GetCurrentThreadId() != impl_->thread) return false;
    if (IsGestureMessage(msg)) {
        const bool allowed = !impl_->editor.available || impl_->editor.available();
        return impl_->GestureMessage(canvas, canvas, msg, wp, allowed, 0, true);
    }
    const bool active = impl_->gesture.root == canvas && impl_->gesture.binding;
    const auto reason = Impl::GestureInterruption(msg, wp, lp);
    if (active && reason) impl_->CancelGesture(reason);
    if (msg == WM_NCDESTROY) {
        impl_->streams.erase(canvas);
        if (impl_->padRelease.root == canvas) impl_->padRelease = {};
    }
    return active && reason == MMS_UI_CANCEL_ESCAPE;
}
void UiInputRouter::SetHudOverlayResolver(HudOverlayResolver resolver) { impl_->resolveOverlay = std::move(resolver); }
void UiInputRouter::ResetOverlay(MmsHandle overlay, bool destroyed) noexcept {
    if (!overlay || GetCurrentThreadId() != impl_->thread) return;
    impl_->RetireHud(nullptr, overlay, destroyed);
    for (auto it = impl_->streams.begin(); it != impl_->streams.end();) {
        if (it->second.overlay == overlay) it = impl_->streams.erase(it);
        else ++it;
    }
}
bool UiInputRouter::OverlayMessage(HWND hwnd, MmsHandle overlay, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    if (!overlay || GetCurrentThreadId() != impl_->thread) return false;
    const bool allowed = !impl_->editor.available || impl_->editor.available();
    if (IsGestureMessage(msg)) return impl_->GestureMessage(hwnd, hwnd, msg, wp, allowed, overlay);
    if (impl_->gesture.binding && impl_->gesture.root == hwnd) {
        if (const auto reason = Impl::GestureInterruption(msg, wp, lp)) {
            impl_->CancelGesture(reason);
            if (reason == MMS_UI_CANCEL_ESCAPE) return true;
        }
    }
    if (msg == WM_NCDESTROY) {
        impl_->streams.erase(hwnd);
        if (impl_->hudTail.window == hwnd) impl_->hudTail = {};
    }
    return impl_->HudMouseMessage(hwnd, overlay, msg, wp, lp, allowed);
}
MmsUiHudApiV1 UiInputRouter::HudApi(UiClient& client) {
    MmsUiHudApiV1 api{Header<MmsUiHudApiV1>(), &client};
    api.queryCaps = [](void* context, MmsHandle overlay, MmsUiGestureCapsV1* out) {
        INPUT_CALL(router.HudCaps(c, overlay, out));
    };
    api.bind = [](void* context, const MmsUiHudBindingV1* d, MmsHandle* out) {
        INPUT_CALL(router.BindHud(c, d, out));
    };
    api.unbind = [](void* context, MmsHandle binding) {
        INPUT_CALL(router.ReleaseHud(c, binding, 0, true));
    };
    api.cancel = [](void* context, MmsHandle binding, uint64_t sequence) {
        INPUT_CALL(router.ReleaseHud(c, binding, sequence, false));
    };
    api.pick = [](void* context, int32_t x, int32_t y, MmsUiHudHitV1* out) {
        INPUT_CALL(router.HudPick(c, x, y, out));
    };
    return api;
}
void UiInputRouter::SetGestureSource(mms_gesture::WindowsSource source) noexcept {
    if (GetCurrentThreadId() == impl_->thread && impl_->streams.empty() && source.sources && (source.read || source.readTouchpad) &&
        source.classify && source.multitouch)
        impl_->gestureSource = source;
}
bool UiInputRouter::IsGestureMessage(UINT msg) noexcept {
    return msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP ||
           msg == WM_POINTERCAPTURECHANGED;
}
MmsUiGestureApiV1 UiInputRouter::GestureApi(UiClient& client) {
    MmsUiGestureApiV1 api{Header<MmsUiGestureApiV1>(), &client};
    api.queryCaps = [](void* context, MmsHandle region, MmsUiGestureCapsV1* out) {
        INPUT_CALL(router.GestureCaps(c, region, out));
    };
    api.bind = [](void* context, const MmsUiGestureBindingV1* desc, MmsHandle* out) {
        INPUT_CALL(router.BindGesture(c, desc, out));
    };
    api.unbind = [](void* context, MmsHandle binding) {
        INPUT_CALL(router.ReleaseGesture(c, binding, 0, true));
    };
    api.cancel = [](void* context, MmsHandle binding, uint64_t sequence) {
        INPUT_CALL(router.ReleaseGesture(c, binding, sequence, false));
    };
    return api;
}
#endif
MmsUiInputApiV1 UiInputRouter::Api(UiClient& client) {
    MmsUiInputApiV1 api{Header<MmsUiInputApiV1>(), &client};
    api.registerRegion = [](void* context, const MmsUiInputRegionV1* d, MmsHandle* out) {
        INPUT_CALL(router.Register(c, d, out, 0));
    };
    api.updateRegion = [](void* context, MmsHandle handle, const MmsUiInputRegionV1* d) {
        INPUT_CALL(router.Register(c, d, nullptr, handle));
    };
    api.unregisterRegion = [](void* context, MmsHandle handle) {
        INPUT_CALL(router.Unregister(c, handle));
    };
    api.capturePointer = [](void* context, MmsHandle handle) {
        INPUT_CALL(router.Request(c, handle, false));
    };
    api.releasePointer = [](void* context, MmsHandle handle) {
        INPUT_CALL(router.Release(c, handle));
    };
    api.requestFocus = [](void* context, MmsHandle handle) {
        INPUT_CALL(router.Request(c, handle, true));
    };
    api.invalidatePanelMapping = [](void* context, const MmsUiTargetRefV1* target, uint64_t revision) {
        INPUT_CALL(router.InvalidatePanelMapping(c, target, revision));
    };
#undef INPUT_CALL
    return api;
}
}
