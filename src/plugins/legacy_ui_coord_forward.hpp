#pragma once

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstdint>
#include <mms/ui_geometry.h>
#include <mms/ui_timeline.h>
#include <mms/ui_curve.h>
#include <mms/ui_pointer.h>
#include <mms/ui_workspace.h>

namespace mikumikustudio::plugins {

enum class LegacyCoordRegion : uint32_t {
    None = 0,
    TimelineRuler = 1,
    TimelineTracks = 2,
    TimelineGrid = 3,
    CurvePlot = 4,
    Viewport = 5,
};

enum class LegacyCoordStatus : uint32_t {
    Ok = 0,
    OutsideRegion = 1,
    TargetHiddenOrUnpublished = 2,
    TargetNotFound = 3,
    TargetNotReady = 4,
    AmbiguousTarget = 5,
    StaleRevision = 6,
    PermissionDenied = 7,
    TargetBlocked = 8,
    InvalidArgument = 9,
    Unsupported = 10,
};

enum class LegacyDragCancelReason : uint32_t {
    None = 0,
    Committed = 1,
    StaleRevision = 2,
    TargetHiddenOrDestroyed = 3,
    EscapeKey = 4,
    FocusLost = 5,
    PluginUnload = 6,
};

// Classic MMD 9.32 reference client layout (100% DPI, timelinePercent = 100,
// timelineOffset = 0, bottomExtra = 0). Used ONLY to classify legacy coordinates
// into semantic targets; never used as a fixed offset into the live MMS UI.
struct ClassicMmdLayoutRef {
    int32_t clientWidth = 1280;
    int32_t clientHeight = 720;
    int32_t sidebarWidth = 242;
    int32_t bottomHeight = 160;
    int32_t firstFrame = 0;
    int32_t listScroll = 0;
};

struct LegacySemanticPoint {
    LegacyCoordRegion region = LegacyCoordRegion::None;
    LegacyCoordStatus status = LegacyCoordStatus::OutsideRegion;
    int32_t frame = 0;
    uint32_t column = UINT32_MAX;
    uint32_t row = UINT32_MAX;
    double subFracX = 0.5;
    double subFracY = 0.5;
    double rateX = 0.0;
    double rateY = 0.0;
    double viewportU = 0.0;
    double viewportV = 0.0;
};

// Pure public-ABI handle bundle for resolving legacy coordinates against the
// live MMS UI (default layout, DPI-scaled, narrow, scrolled, hidden regions,
// L2 replacement canvases, or L3 shell embedded viewport).
struct LegacyCoordTargetBundle {
    const MmsUiGeometryApiV1* geometry = nullptr;
    const MmsUiTimelineApiV1* timeline = nullptr;
    const MmsUiCurveApiV1* curve = nullptr;
    const MmsUiCanvasGeometryApiV1* canvasGeometry = nullptr;

    const char* rulerElementId = "mms.catalog.main.hotspot.timeline.ruler";
    const char* gridElementId = "mms.catalog.main.hotspot.timeline.grid";
    const char* tracksElementId = "mms.catalog.main.hotspot.timeline.tracks";
    const char* curveElementId = "mms.catalog.main.hotspot.curve.plot";

    // Optional expected revisions (0 = accept latest from live snapshot).
    uint64_t expectedGeometryRevision = 0;
    uint64_t expectedScrollRevision = 0;
    uint64_t expectedRowsRevision = 0;
    uint64_t expectedCurveRevision = 0;

    // Live viewport content rectangle in main-window client pixels (already
    // reflects sidebar/bottom hide leases and L3 mms.ui.shell viewport override).
    RECT viewportRect{};
    bool viewportVisible = true;
    // Main-window client origin in virtual-screen physical pixels (may be negative).
    MmsUiGeometryPointV1 clientOriginScreenPx{0.0, 0.0};
    // Optional curve handle proximity threshold in rate units [0, 127].
    double curveHandleRadiusRate = 8.0;
};

struct LegacyResolvedForward {
    LegacyCoordStatus status = LegacyCoordStatus::OutsideRegion;
    LegacyCoordRegion region = LegacyCoordRegion::None;
    MmsUiTargetRefV1 target{};
    uint64_t geometryRevision = 0;
    uint64_t scrollRevision = 0;
    uint64_t rowsRevision = 0;
    uint64_t curveRevision = 0;
    uint64_t contentRevision = 0;

    MmsUiGeometryPointV1 localDip{0.0, 0.0};
    MmsUiGeometryPointV1 clientPx{0.0, 0.0};
    MmsUiGeometryPointV1 screenPx{0.0, 0.0};

    int32_t frame = 0;
    uint32_t row = UINT32_MAX;
    uint32_t cellKind = MMS_UI_TIMELINE_EMPTY;
    uint32_t ownerSlot = UINT32_MAX;
    uint32_t trackIndex = UINT32_MAX;
    uint32_t curveHandle = MMS_UI_CURVE_NONE;
    bool usedReplacementCanvas = false;
};

struct LegacyResolvedInverse {
    LegacyCoordStatus status = LegacyCoordStatus::OutsideRegion;
    LegacyCoordRegion region = LegacyCoordRegion::None;
    MmsUiGeometryPointV1 classicClientPx{0.0, 0.0};
    LegacySemanticPoint semantic{};
    bool usedReplacementCanvas = false;
};

// Step 1: Parse a classic MMD 9.32 client pixel into a pure semantic target.
LegacySemanticPoint ParseClassicMmdClientPoint(
    const ClassicMmdLayoutRef& ref, double refX, double refY) noexcept;

// Inverse projection from a pure semantic target back to classic MMD 9.32
// reference client pixels (half-open cell / control / viewport UV mapping).
LegacyCoordStatus ProjectSemanticToClassicClientPoint(
    const ClassicMmdLayoutRef& ref, const LegacySemanticPoint& semantic,
    MmsUiGeometryPointV1& outClassicPx) noexcept;

// Step 2: Resolve a classic MMD 9.32 client point into the live MMS UI via
// public ABI services, refusing ambiguous/hidden/stale/blocked targets.
LegacyCoordStatus ResolveLegacyCoordForward(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY, LegacyResolvedForward& out) noexcept;

// Step 3: Controlled typed write forwarding for timeline ruler seek and scroll.
LegacyCoordStatus ForwardLegacyTimelineRulerSeek(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY, uint32_t seekFlags,
    LegacyResolvedForward* outResolved = nullptr) noexcept;

LegacyCoordStatus ForwardLegacyTimelineScroll(
    const LegacyCoordTargetBundle& bundle, LegacyCoordRegion region,
    uint32_t scrollMask, int32_t firstFrame, int32_t listScroll) noexcept;

// Step 4: Inverse-map a live MMS client pixel back to classic MMD 9.32
// reference client pixels by hit-testing live components via public ABI.
LegacyCoordStatus ResolveLegacyCoordInverse(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    MmsUiGeometryPointV1 currentClientPx, LegacyResolvedInverse& out) noexcept;

// Inverse-translate a live MmsUiPointerStateV1 (xPx/yPx and previousXPx/previousYPx)
// back to classic MMD 9.32 client pixels. Coordinates outside known mapped regions
// are preserved untouched. Returns true if at least one pair was translated.
bool TranslateLivePointerStateToClassic(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    MmsUiPointerStateV1& inout) noexcept;

// Step 5: Drag capture lifecycle guard for legacy pointer sequences.
class LegacyCoordDragSession {
public:
    bool Active() const noexcept { return active_; }
    LegacyCoordRegion CapturedRegion() const noexcept { return captured_.region; }
    const LegacyResolvedForward& CapturedTarget() const noexcept { return captured_; }
    LegacyDragCancelReason LastCancelReason() const noexcept { return lastCancel_; }

    LegacyCoordStatus Begin(const LegacyCoordTargetBundle& bundle,
                            const ClassicMmdLayoutRef& ref,
                            double refX, double refY) noexcept;

    LegacyCoordStatus Move(const LegacyCoordTargetBundle& bundle,
                           const ClassicMmdLayoutRef& ref,
                           double refX, double refY,
                           LegacyResolvedForward& outCurrent) noexcept;

    LegacyDragCancelReason Commit() noexcept;
    LegacyDragCancelReason Cancel(LegacyDragCancelReason reason) noexcept;

private:
    bool active_ = false;
    LegacyResolvedForward captured_{};
    LegacyDragCancelReason lastCancel_ = LegacyDragCancelReason::None;
};

} // namespace mikumikustudio::plugins
