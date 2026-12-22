#pragma once
#include "common.hpp"
#include <mms/ui_input.h>
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "ui_gesture_source.hpp"
#include <mms/ui_hud.h>
#endif
#include <mms/ui_workspace.h>
#include <mms/ui_shell.h>
#include <mms/ui_timeline.h>
#include <mms/ui_curve.h>
#include "ui_curve_draft.hpp"
#include "ui_timeline_draft.hpp"
#include "ui_display_draft.hpp"
#include "ui_selection.hpp"

namespace mikumikustudio::plugins {
class UiRegistry;
struct UiClient;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
struct HudSurface {
    HWND window{};
    uint32_t dpi{}, width{}, height{};
    uint64_t revision{};
    const uint8_t* pixels{};
    uint32_t stride{};
    int x{}, y{};
    bool touchpad{};
};
struct EditorGestures {
    std::function<bool(HudSurface&)> viewport;
    std::function<bool(int,int,MmsUiHudHitV1&)> pick;
    std::function<bool(bool timeline,int,int)> hit;
    std::function<bool(bool timeline, const MmsUiGestureEventV1&, uint32_t dpi)> action;
    std::function<bool()> available;
    bool (*curveBounds)(HWND, uint32_t, RECT&, uint32_t&) noexcept{};
    bool (*curveAction)(HWND, const MmsUiGestureEventV1&, uint32_t) noexcept{};
    bool touchpad{};
};
using HudOverlayResolver = std::function<bool(UiClient&, MmsHandle, HudSurface&)>;
#endif

struct WorkspaceFloatingHost {
    std::function<MmsResult(MmsHandle, const std::string& elementId, const std::string& title,
                            int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags)> open;
    std::function<MmsResult(MmsHandle)> close;
    std::function<MmsResult(MmsHandle, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t flags)> setBounds;
    std::function<MmsResult(MmsHandle, MmsUiFloatingWindowStateV1&)> query;
};

struct WorkspaceShellHost {
    std::function<MmsResult(bool active, uint32_t shellFlags, bool hasViewport,
                            const MmsUiShellViewportV1& viewport)> apply;
    std::function<uintptr_t()> mainWindow;
};

struct WorkspaceShellPanelHost {
    std::function<MmsResult(const std::string& elementId, uintptr_t parentWindow,
                            const MmsUiRectV1& bounds, uint32_t dpi, bool visible)> mount;
    std::function<MmsResult(const std::string& elementId)> unmount;
    std::function<MmsResult(const std::string& elementId)> focus;
    std::function<void()> unmountAll;
    std::function<bool(const std::string& elementId)> isHosted;
};

struct WorkspaceShellSurfaceHost {
    std::function<MmsResult(uint32_t& capsMask, uint64_t& deviceGeneration)> queryCaps;
    std::function<MmsResult(MmsHandle lease, MmsUiShellViewportSurfaceV1& out)> acquire;
    std::function<void(MmsHandle lease)> release;
};

class UiInputRouter {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit UiInputRouter(UiRegistry&);
    ~UiInputRouter();
    MmsUiInputApiV1 Api(UiClient&);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    MmsUiGestureApiV1 GestureApi(UiClient&);
    MmsUiHudApiV1 HudApi(UiClient&);
    void SetEditorGestures(EditorGestures);
    void SetHudOverlayResolver(HudOverlayResolver);
    bool OverlayMessage(HWND, MmsHandle, UINT, WPARAM, LPARAM) noexcept;
    bool CurveMessage(HWND, UINT, WPARAM, LPARAM) noexcept;
    void ResetOverlay(MmsHandle, bool destroyed) noexcept;
    void SetGestureSource(mms_gesture::WindowsSource) noexcept;
    static bool IsGestureMessage(UINT) noexcept;
    static bool EnableTouchpad(HWND) noexcept;
#endif
    MmsUiWorkspaceApiV1 WorkspaceApi(UiClient&);
    MmsUiShellApiV1 ShellApi(UiClient&);
    MmsUiCanvasGeometryApiV1 CanvasGeometryApi(UiClient&);
    void SetWorkspaceEnabled(bool enabled) noexcept;
    void SetWorkspaceRegionHandler(std::function<MmsResult(uint32_t)> handler) noexcept;
    void SetWorkspaceFloatingHost(WorkspaceFloatingHost host) noexcept;
    void SetWorkspaceShellHost(WorkspaceShellHost host) noexcept;
    void SetWorkspaceShellPanelHost(WorkspaceShellPanelHost host) noexcept;
    void SetWorkspaceShellSurfaceHost(WorkspaceShellSurfaceHost host) noexcept;
    void NotifyFloatingWindowClosed(MmsHandle handle) noexcept;
    bool HasWorkspaceCanvas() const noexcept;
    bool PaintWorkspaceCanvas(HDC, const RECT& dirty, const RECT& canvas, size_t slot = 0) noexcept;
    MmsUiCurveEditApiV1 CurveEditApi(UiClient&);
    void SetCurveDraftFactory(UiCurveDraftFactory);
    void SetParameterDraftFactory(UiParameterDraftFactory, std::function<MmsResult()> access);
    void SetCurveParameters(CurveParameterReader, CurveParameterPreview, CurveParameterCommit);
    void SetCurveSettings(CurveSettingsReader, CurveSettingsCommit);
    void SetCurveCommandGate(std::function<bool()>);
    MmsResult FinishEditorCommand(UiClient&, MmsResult) noexcept;
    MmsUiTimelineEditApiV1 TimelineEditApi(UiClient&);
    MmsUiDisplayEditApiV1 DisplayEditApi(UiClient&);
    void SetDisplayDraftFactory(UiDisplayDraftFactory);
    bool DisplayEditing() const noexcept;
    MmsSelectionApiV1 SelectionApi(UiClient&);
    void SetSelectionProvider(std::unique_ptr<TimelineSelectionProvider>);
    bool CanObserveSelection() const noexcept;
    MmsResult ObserveSelection(MmsTimelineSelectionV1&, TimelineSelectionBaseline&, bool& changed);
    MmsResult ObserveModelSelection(MmsModelSelectionV1&, ModelSelectionBaseline&, bool& changed);
    MmsResult ObserveRowSelection(MmsRowSelectionV1&, RowSelectionBaseline&, bool& changed);
    void SetTimelineDraftFactory(TimelineKeyReader, UiTimelineDraftFactory);
    bool TimelineEditing() const noexcept;
    bool PlanningTimeline() const noexcept;
    bool Completing() const noexcept;
    bool CurveEditing() const noexcept;
    using PanelDispatcher = std::function<bool(HWND host, HWND panel, UINT, WPARAM, LPARAM)>;
    void SetPanelDispatcher(PanelDispatcher);
    bool PanelMessage(HWND, MmsHandle element, uint64_t instance, UINT, WPARAM, LPARAM) noexcept;
    bool LeavePanel(HWND mount) noexcept;
    void DetachPanel(HWND panel, uint64_t instance) noexcept;
    bool Dispatch(HWND, UINT, WPARAM, LPARAM, bool allowStart, HWND panel = nullptr) noexcept;
    void Validate() noexcept;
    void Cancel(uint32_t reason) noexcept;
    void Retire(UiClient&) noexcept;
    bool Busy() const noexcept;
    bool Active() const noexcept;
    bool HasRegions() const noexcept;
    bool PreviewCurrent() const noexcept;
    bool ShellNcHitTest(int32_t screenX, int32_t screenY, int32_t& outHit) noexcept;
    bool ShellViewportInputConsumed(uint32_t message, int32_t clientX, int32_t clientY, uint32_t modifiers) noexcept;
    MmsResult BindTimeline(UiClient&, const MmsUiTimelineViewV1&, MmsHandle) noexcept;
    MmsResult ApplyTimelineScroll(UiClient&, const MmsUiTimelineViewV1*, const MmsUiTimelineScrollV1*) noexcept;
    MmsResult ApplyTimelineSeek(UiClient&, const MmsUiTimelineViewV1*, int32_t, uint32_t) noexcept;
    MmsResult ApplyTimelineEditMode(UiClient&, const MmsUiTimelineViewV1*, int32_t) noexcept;
    MmsResult ApplyTimelineSelectModel(UiClient&, const MmsUiTimelineViewV1*, const MmsObjectRef*) noexcept;
    MmsResult BindCurve(UiClient&, const MmsUiCurveViewV1&, MmsHandle) noexcept;
    MmsResult PreviewTarget(const UiClient&, MmsHandle, const MmsUiTargetRefV1&, uint64_t revision) const noexcept;
};
}
