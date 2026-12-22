#include "legacy_ui_coord_forward.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mikumikustudio::plugins {
namespace {

template <typename T>
MmsHeader MakeHeader() noexcept {
    return MmsHeader{sizeof(T), 1u, 0u};
}

MmsString MakeString(const char* text) noexcept {
    return MmsString{text, text ? static_cast<uint32_t>(std::strlen(text)) : 0u};
}

LegacyCoordStatus MapMmsResult(MmsResult r) noexcept {
    switch (r) {
    case MMS_OK: return LegacyCoordStatus::Ok;
    case MMS_E_NOT_FOUND: return LegacyCoordStatus::TargetNotFound;
    case MMS_E_NOT_READY: return LegacyCoordStatus::TargetNotReady;
    case MMS_E_STALE: return LegacyCoordStatus::StaleRevision;
    case MMS_E_CONFLICT: return LegacyCoordStatus::AmbiguousTarget;
    case MMS_E_ARGUMENT: return LegacyCoordStatus::InvalidArgument;
    case MMS_E_UNSUPPORTED: return LegacyCoordStatus::PermissionDenied;
    default: return LegacyCoordStatus::TargetHiddenOrUnpublished;
    }
}

struct ScopedGeometrySnapshot {
    const MmsUiGeometryApiV1* api = nullptr;
    MmsUiGeometrySnapshotV1 snap{};
    bool valid = false;

    ~ScopedGeometrySnapshot() {
        if (valid && api && api->releaseSnapshot && snap.handle)
            api->releaseSnapshot(api->context, snap.handle);
    }

    LegacyCoordStatus Acquire(const MmsUiGeometryApiV1* geom, const char* elementId,
                              uint64_t expectedGeoRev) noexcept {
        if (!geom || !geom->resolve || !geom->acquire || !elementId || !elementId[0])
            return LegacyCoordStatus::TargetHiddenOrUnpublished;
        api = geom;
        MmsUiTargetRefV1 target{};
        target.h = MakeHeader<MmsUiTargetRefV1>();
        MmsResult r = geom->resolve(geom->context, MakeString(elementId), &target);
        if (r != MMS_OK)
            return r == MMS_E_NOT_FOUND ? LegacyCoordStatus::TargetHiddenOrUnpublished : MapMmsResult(r);
        snap = {};
        snap.h = MakeHeader<MmsUiGeometrySnapshotV1>();
        r = geom->acquire(geom->context, &target, expectedGeoRev, &snap);
        if (r != MMS_OK) {
            if (r == MMS_E_NOT_READY || r == MMS_E_NOT_FOUND)
                return LegacyCoordStatus::TargetHiddenOrUnpublished;
            return MapMmsResult(r);
        }
        valid = true;
        return LegacyCoordStatus::Ok;
    }

    bool MapLocalToClientAndScreen(MmsUiGeometryPointV1 localDip,
                                   MmsUiGeometryPointV1& outClientPx,
                                   MmsUiGeometryPointV1& outScreenPx) const noexcept {
        if (!valid || !api || !api->mapPoints) return false;
        if (api->mapPoints(api->context, snap.handle,
                           MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_CLIENT_PX,
                           &localDip, 1u, &outClientPx) != MMS_OK)
            return false;
        if (api->mapPoints(api->context, snap.handle,
                           MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_SCREEN_PX,
                           &localDip, 1u, &outScreenPx) != MMS_OK)
            return false;
        return true;
    }

    bool MapClientToLocal(MmsUiGeometryPointV1 clientPx,
                          MmsUiGeometryPointV1& outLocalDip) const noexcept {
        if (!valid || !api || !api->mapPoints) return false;
        return api->mapPoints(api->context, snap.handle,
                              MMS_UI_GEOMETRY_CLIENT_PX, MMS_UI_GEOMETRY_LOCAL_DIP,
                              &clientPx, 1u, &outLocalDip) == MMS_OK;
    }

    bool ContainsLocalDip(MmsUiGeometryPointV1 p) const noexcept {
        return valid && p.x >= 0.0 && p.x < snap.widthDip &&
               p.y >= 0.0 && p.y < snap.heightDip;
    }
};

const char* ElementIdForRegion(const LegacyCoordTargetBundle& b, LegacyCoordRegion r) noexcept {
    switch (r) {
    case LegacyCoordRegion::TimelineRuler: return b.rulerElementId;
    case LegacyCoordRegion::TimelineTracks: return b.tracksElementId;
    case LegacyCoordRegion::TimelineGrid: return b.gridElementId;
    case LegacyCoordRegion::CurvePlot: return b.curveElementId;
    default: return nullptr;
    }
}

bool SameTarget(const MmsUiTargetRefV1& a, const MmsUiTargetRefV1& b) noexcept {
    return a.element == b.element && a.instanceGeneration == b.instanceGeneration &&
           a.projectEpoch == b.projectEpoch;
}

int ClassicTimelineColumns(const ClassicMmdLayoutRef& ref) noexcept {
    return std::clamp((ref.sidebarWidth - 84) / 13, 0, 200);
}

int ClassicTimelineRight(const ClassicMmdLayoutRef& ref) noexcept {
    const int cols = ClassicTimelineColumns(ref);
    if (cols <= 0) return 0;
    return std::min(ref.sidebarWidth - 18, 100 + cols * 13);
}

int ClassicTimelineBottom(const ClassicMmdLayoutRef& ref) noexcept {
    const int bottomTop = std::max(0, ref.clientHeight - ref.bottomHeight);
    return std::max(161, std::min(bottomTop, 160 + 200 * 14));
}

} // namespace

LegacySemanticPoint ParseClassicMmdClientPoint(
    const ClassicMmdLayoutRef& ref, double refX, double refY) noexcept {
    LegacySemanticPoint out{};
    if (!std::isfinite(refX) || !std::isfinite(refY) ||
        ref.clientWidth <= 0 || ref.clientHeight <= 0) {
        out.status = LegacyCoordStatus::InvalidArgument;
        return out;
    }

    const int right = ClassicTimelineRight(ref);
    const int timelineBottom = ClassicTimelineBottom(ref);
    const int bottomTop = std::max(0, ref.clientHeight - ref.bottomHeight);

    // 1. Timeline Ruler: x in [101, right), y in [145, 160)
    if (right > 101 && refX >= 101.0 && refX < double(right) &&
        refY >= 145.0 && refY < 160.0) {
        const int col = static_cast<int>((refX - 100.0) / 13.0);
        const double colLeft = col == 0 ? 101.0 : 100.0 + col * 13.0;
        const double colRight = 100.0 + (col + 1) * 13.0;
        out.region = LegacyCoordRegion::TimelineRuler;
        out.status = LegacyCoordStatus::Ok;
        out.column = static_cast<uint32_t>(col);
        out.frame = ref.firstFrame + col;
        out.subFracX = std::clamp((refX - colLeft) / std::max(1.0, colRight - colLeft), 0.0, 0.999999);
        out.subFracY = std::clamp((refY - 145.0) / 15.0, 0.0, 0.999999);
        return out;
    }

    // 2. Timeline Track Labels: x in [21, 96), y in [161, timelineBottom)
    if (refX >= 21.0 && refX < 96.0 && refY >= 161.0 && refY < double(timelineBottom)) {
        const int row = static_cast<int>((refY - 161.0) / 14.0);
        out.region = LegacyCoordRegion::TimelineTracks;
        out.status = LegacyCoordStatus::Ok;
        out.row = static_cast<uint32_t>(row);
        out.subFracX = std::clamp((refX - 21.0) / 75.0, 0.0, 0.999999);
        out.subFracY = std::clamp((refY - (161.0 + row * 14.0)) / 14.0, 0.0, 0.999999);
        return out;
    }

    // 3. Timeline Grid: x in [96, right), y in [161, timelineBottom)
    if (right > 96 && refX >= 96.0 && refX < double(right) &&
        refY >= 161.0 && refY < double(timelineBottom)) {
        const int col = refX < 100.0 ? 0 : static_cast<int>((refX - 100.0) / 13.0);
        const int row = static_cast<int>((refY - 161.0) / 14.0);
        const double colLeft = col == 0 ? 96.0 : 100.0 + col * 13.0;
        const double colRight = 100.0 + (col + 1) * 13.0;
        out.region = LegacyCoordRegion::TimelineGrid;
        out.status = LegacyCoordStatus::Ok;
        out.column = static_cast<uint32_t>(col);
        out.frame = ref.firstFrame + col;
        out.row = static_cast<uint32_t>(row);
        out.subFracX = std::clamp((refX - colLeft) / std::max(1.0, colRight - colLeft), 0.0, 0.999999);
        out.subFracY = std::clamp((refY - (161.0 + row * 14.0)) / 14.0, 0.0, 0.999999);
        return out;
    }

    // 4. Interpolation Curve Plot: x in [8, 136), y in [clientHeight - 135, clientHeight - 7)
    const double curveTop = double(ref.clientHeight - 135);
    const double curveBottom = double(ref.clientHeight - 7);
    if (curveTop >= 0.0 && refX >= 8.0 && refX < 136.0 &&
        refY >= curveTop && refY < curveBottom) {
        out.region = LegacyCoordRegion::CurvePlot;
        out.status = LegacyCoordStatus::Ok;
        out.rateX = std::clamp(refX - 8.0, 0.0, 127.0);
        out.rateY = std::clamp((curveBottom - 1.0) - refY, 0.0, 127.0);
        return out;
    }

    // 5. Viewport Content Rect: x in [sidebarWidth + 9, clientWidth), y in [0, bottomTop)
    const double vpLeft = double(ref.sidebarWidth + 9);
    if (ref.clientWidth > ref.sidebarWidth + 9 && bottomTop > 0 &&
        refX >= vpLeft && refX < double(ref.clientWidth) &&
        refY >= 0.0 && refY < double(bottomTop)) {
        out.region = LegacyCoordRegion::Viewport;
        out.status = LegacyCoordStatus::Ok;
        out.viewportU = (refX - vpLeft) / double(ref.clientWidth - (ref.sidebarWidth + 9));
        out.viewportV = refY / double(bottomTop);
        return out;
    }

    out.status = LegacyCoordStatus::OutsideRegion;
    return out;
}

LegacyCoordStatus ProjectSemanticToClassicClientPoint(
    const ClassicMmdLayoutRef& ref, const LegacySemanticPoint& semantic,
    MmsUiGeometryPointV1& outClassicPx) noexcept {
    if (ref.clientWidth <= 0 || ref.clientHeight <= 0)
        return LegacyCoordStatus::InvalidArgument;

    const int right = ClassicTimelineRight(ref);
    const int timelineBottom = ClassicTimelineBottom(ref);
    const int bottomTop = std::max(0, ref.clientHeight - ref.bottomHeight);
    const double fx = std::clamp(semantic.subFracX, 0.0, 0.999999);
    const double fy = std::clamp(semantic.subFracY, 0.0, 0.999999);

    switch (semantic.region) {
    case LegacyCoordRegion::TimelineRuler: {
        const int col = semantic.frame - ref.firstFrame;
        if (col < 0) return LegacyCoordStatus::OutsideRegion;
        const double colLeft = col == 0 ? 101.0 : 100.0 + col * 13.0;
        const double colRight = std::min(double(right), 100.0 + (col + 1) * 13.0);
        if (colLeft >= colRight) return LegacyCoordStatus::OutsideRegion;
        outClassicPx = {colLeft + fx * (colRight - colLeft), 145.0 + fy * 15.0};
        return LegacyCoordStatus::Ok;
    }
    case LegacyCoordRegion::TimelineTracks: {
        if (semantic.row == UINT32_MAX) return LegacyCoordStatus::OutsideRegion;
        const double top = 161.0 + double(semantic.row) * 14.0;
        const double bot = std::min(double(timelineBottom), top + 14.0);
        if (top >= bot) return LegacyCoordStatus::OutsideRegion;
        outClassicPx = {21.0 + fx * 75.0, top + fy * (bot - top)};
        return LegacyCoordStatus::Ok;
    }
    case LegacyCoordRegion::TimelineGrid: {
        const int col = semantic.frame - ref.firstFrame;
        if (col < 0 || semantic.row == UINT32_MAX) return LegacyCoordStatus::OutsideRegion;
        const double colLeft = col == 0 ? 96.0 : 100.0 + col * 13.0;
        const double colRight = std::min(double(right), 100.0 + (col + 1) * 13.0);
        const double top = 161.0 + double(semantic.row) * 14.0;
        const double bot = std::min(double(timelineBottom), top + 14.0);
        if (colLeft >= colRight || top >= bot) return LegacyCoordStatus::OutsideRegion;
        outClassicPx = {colLeft + fx * (colRight - colLeft), top + fy * (bot - top)};
        return LegacyCoordStatus::Ok;
    }
    case LegacyCoordRegion::CurvePlot: {
        const double curveBottom = double(ref.clientHeight - 7);
        const double rx = std::clamp(semantic.rateX, 0.0, 127.0);
        const double ry = std::clamp(semantic.rateY, 0.0, 127.0);
        outClassicPx = {8.0 + rx, (curveBottom - 1.0) - ry};
        return LegacyCoordStatus::Ok;
    }
    case LegacyCoordRegion::Viewport: {
        const double vpLeft = double(ref.sidebarWidth + 9);
        const double vpW = double(ref.clientWidth) - vpLeft;
        if (vpW <= 0.0 || bottomTop <= 0) return LegacyCoordStatus::OutsideRegion;
        const double u = std::clamp(semantic.viewportU, 0.0, 0.999999);
        const double v = std::clamp(semantic.viewportV, 0.0, 0.999999);
        outClassicPx = {vpLeft + u * vpW, v * double(bottomTop)};
        return LegacyCoordStatus::Ok;
    }
    default:
        return LegacyCoordStatus::OutsideRegion;
    }
}

LegacyCoordStatus ResolveLegacyCoordForward(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY, LegacyResolvedForward& out) noexcept {
    out = {};
    const LegacySemanticPoint sem = ParseClassicMmdClientPoint(ref, refX, refY);
    if (sem.status != LegacyCoordStatus::Ok) {
        out.status = sem.status;
        return out.status;
    }
    out.region = sem.region;

    // Viewport resolves directly against actual live content rectangle (including
    // sidebar/bottom hide leases and L3 mms.ui.shell embedded viewport overrides).
    if (sem.region == LegacyCoordRegion::Viewport) {
        const LONG vpW = bundle.viewportRect.right - bundle.viewportRect.left;
        const LONG vpH = bundle.viewportRect.bottom - bundle.viewportRect.top;
        if (!bundle.viewportVisible || vpW <= 0 || vpH <= 0) {
            out.status = LegacyCoordStatus::TargetHiddenOrUnpublished;
            return out.status;
        }
        out.localDip = {sem.viewportU * double(vpW), sem.viewportV * double(vpH)};
        out.clientPx = {double(bundle.viewportRect.left) + out.localDip.x,
                        double(bundle.viewportRect.top) + out.localDip.y};
        out.screenPx = {bundle.clientOriginScreenPx.x + out.clientPx.x,
                        bundle.clientOriginScreenPx.y + out.clientPx.y};
        out.status = LegacyCoordStatus::Ok;
        return out.status;
    }

    // Acquire live geometry snapshot for the target component.
    ScopedGeometrySnapshot geom;
    const LegacyCoordStatus geoStatus = geom.Acquire(
        bundle.geometry, ElementIdForRegion(bundle, sem.region), bundle.expectedGeometryRevision);
    if (geoStatus != LegacyCoordStatus::Ok) {
        out.status = geoStatus;
        return out.status;
    }
    out.target = geom.snap.target;
    out.geometryRevision = geom.snap.geometryRevision;

    if (sem.region == LegacyCoordRegion::TimelineRuler ||
        sem.region == LegacyCoordRegion::TimelineTracks ||
        sem.region == LegacyCoordRegion::TimelineGrid) {
        if (!bundle.timeline || !bundle.timeline->readView || !bundle.timeline->locate) {
            out.status = LegacyCoordStatus::Unsupported;
            return out.status;
        }
        MmsUiTimelineViewV1 view{};
        view.h = MakeHeader<MmsUiTimelineViewV1>();
        MmsResult r = bundle.timeline->readView(
            bundle.timeline->context, &geom.snap.target, geom.snap.geometryRevision, &view);
        if (r != MMS_OK) {
            out.status = MapMmsResult(r);
            return out.status;
        }
        if ((bundle.expectedScrollRevision && view.scrollRevision != bundle.expectedScrollRevision) ||
            (bundle.expectedRowsRevision && view.rowsRevision != bundle.expectedRowsRevision)) {
            out.status = LegacyCoordStatus::StaleRevision;
            return out.status;
        }
        out.scrollRevision = view.scrollRevision;
        out.rowsRevision = view.rowsRevision;

        const int32_t queryFrame = sem.region == LegacyCoordRegion::TimelineTracks ? 0 : sem.frame;
        const uint32_t queryRow = sem.region == LegacyCoordRegion::TimelineRuler ? UINT32_MAX : sem.row;
        MmsUiTimelineCellV1 cell{};
        cell.h = MakeHeader<MmsUiTimelineCellV1>();
        r = bundle.timeline->locate(bundle.timeline->context, &view, queryFrame, queryRow, &cell);
        if (r != MMS_OK) {
            out.status = MapMmsResult(r);
            return out.status;
        }

        // Strict anti-miswrite guard: refuse collapsed group headers on Grid/Tracks
        // because a folded group does not identify a unique child business track.
        if ((sem.region == LegacyCoordRegion::TimelineGrid ||
             sem.region == LegacyCoordRegion::TimelineTracks) &&
            cell.kind == MMS_UI_TIMELINE_GROUP &&
            (cell.flags & MMS_UI_TIMELINE_COLLAPSED) != 0u) {
            out.status = LegacyCoordStatus::AmbiguousTarget;
            return out.status;
        }

        out.frame = cell.frame;
        out.row = cell.row;
        out.cellKind = cell.kind;
        out.ownerSlot = cell.ownerSlot;
        out.trackIndex = cell.index;
        out.localDip = {
            cell.left + sem.subFracX * (cell.right - cell.left),
            cell.top + sem.subFracY * (cell.bottom - cell.top),
        };

        // Check if an L2 replacement canvas has taken over this timeline slot.
        if (bundle.canvasGeometry && bundle.canvasGeometry->readMap) {
            MmsUiCanvasMapV1 cmap{};
            cmap.h = MakeHeader<MmsUiCanvasMapV1>();
            const uint64_t contentRev = view.scrollRevision ^ (view.rowsRevision << 1);
            if (bundle.canvasGeometry->readMap(
                    bundle.canvasGeometry->context, &geom.snap.target,
                    geom.snap.geometryRevision, contentRev, &cmap) == MMS_OK) {
                out.usedReplacementCanvas = true;
                out.contentRevision = cmap.contentRevision;
            }
        }

        if (!geom.MapLocalToClientAndScreen(out.localDip, out.clientPx, out.screenPx)) {
            out.status = LegacyCoordStatus::StaleRevision;
            return out.status;
        }
        out.status = LegacyCoordStatus::Ok;
        return out.status;
    }

    if (sem.region == LegacyCoordRegion::CurvePlot) {
        if (!bundle.curve || !bundle.curve->readView || !bundle.curve->locate) {
            out.status = LegacyCoordStatus::Unsupported;
            return out.status;
        }
        MmsUiCurveViewV1 view{};
        view.h = MakeHeader<MmsUiCurveViewV1>();
        MmsResult r = bundle.curve->readView(
            bundle.curve->context, &geom.snap.target, geom.snap.geometryRevision, &view);
        if (r != MMS_OK) {
            out.status = MapMmsResult(r);
            return out.status;
        }
        if (bundle.expectedCurveRevision && view.curveRevision != bundle.expectedCurveRevision) {
            out.status = LegacyCoordStatus::StaleRevision;
            return out.status;
        }
        out.curveRevision = view.curveRevision;
        out.contentRevision = view.curveRevision;
        out.cellKind = view.kind;
        out.ownerSlot = view.ownerSlot;
        out.trackIndex = view.boneIndex;

        // Check whether the legacy rate coordinate targets handle FIRST or SECOND.
        uint32_t matchedHandle = MMS_UI_CURVE_NONE;
        if ((view.flags & MMS_UI_CURVE_CONTROLS) != 0u && view.mode == MMS_UI_CURVE_RATE) {
            const double d1 = std::hypot(sem.rateX - view.controls[0].value.x,
                                         sem.rateY - view.controls[0].value.y);
            const double d2 = std::hypot(sem.rateX - view.controls[1].value.x,
                                         sem.rateY - view.controls[1].value.y);
            const double rad = bundle.curveHandleRadiusRate;
            if (d1 <= rad && d2 <= rad) {
                if (std::abs(d1 - d2) < 1e-6) {
                    out.status = LegacyCoordStatus::AmbiguousTarget;
                    return out.status;
                }
                matchedHandle = d1 < d2 ? MMS_UI_CURVE_FIRST : MMS_UI_CURVE_SECOND;
            } else if (d1 <= rad) {
                matchedHandle = MMS_UI_CURVE_FIRST;
            } else if (d2 <= rad) {
                matchedHandle = MMS_UI_CURVE_SECOND;
            }
        }
        out.curveHandle = matchedHandle;

        if ((matchedHandle == MMS_UI_CURVE_FIRST && (view.flags & MMS_UI_CURVE_FIRST_BLOCKED)) ||
            (matchedHandle == MMS_UI_CURVE_SECOND && (view.flags & MMS_UI_CURVE_SECOND_BLOCKED))) {
            out.status = LegacyCoordStatus::TargetBlocked;
            return out.status;
        }

        // If an L2 replacement canvas has taken over the curve plot and we are
        // targeting a control handle, resolve directly via mms.ui.canvas.geometry!
        bool resolvedViaCanvas = false;
        if (bundle.canvasGeometry && bundle.canvasGeometry->readMap && bundle.canvasGeometry->locate) {
            MmsUiCanvasMapV1 cmap{};
            cmap.h = MakeHeader<MmsUiCanvasMapV1>();
            if (bundle.canvasGeometry->readMap(
                    bundle.canvasGeometry->context, &geom.snap.target,
                    geom.snap.geometryRevision, view.curveRevision, &cmap) == MMS_OK) {
                out.usedReplacementCanvas = true;
                if (matchedHandle != MMS_UI_CURVE_NONE) {
                    MmsUiCanvasPartV1 part{};
                    const MmsResult pr = bundle.canvasGeometry->locate(
                        bundle.canvasGeometry->context, &cmap, matchedHandle, &part);
                    if (pr != MMS_OK) {
                        // Never infer native handle position if replacement canvas omits it.
                        out.status = pr == MMS_E_NOT_FOUND
                            ? LegacyCoordStatus::TargetHiddenOrUnpublished
                            : MapMmsResult(pr);
                        return out.status;
                    }
                    out.localDip = part.center;
                    resolvedViaCanvas = true;
                }
            }
        }

        if (!resolvedViaCanvas) {
            const MmsUiGeometryPointV1 curveVal{sem.rateX, sem.rateY};
            r = bundle.curve->locate(bundle.curve->context, &view, &curveVal, &out.localDip);
            if (r != MMS_OK) {
                out.status = MapMmsResult(r);
                return out.status;
            }
        }

        if (!geom.MapLocalToClientAndScreen(out.localDip, out.clientPx, out.screenPx)) {
            out.status = LegacyCoordStatus::StaleRevision;
            return out.status;
        }
        out.status = LegacyCoordStatus::Ok;
        return out.status;
    }

    out.status = LegacyCoordStatus::OutsideRegion;
    return out.status;
}

LegacyCoordStatus ForwardLegacyTimelineRulerSeek(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY, uint32_t seekFlags,
    LegacyResolvedForward* outResolved) noexcept {
    LegacyResolvedForward resolved{};
    const LegacyCoordStatus st = ResolveLegacyCoordForward(bundle, ref, refX, refY, resolved);
    if (outResolved) *outResolved = resolved;
    if (st != LegacyCoordStatus::Ok) return st;
    if (resolved.region != LegacyCoordRegion::TimelineRuler)
        return LegacyCoordStatus::OutsideRegion;
    if (!bundle.timeline || !bundle.timeline->readView || !bundle.timeline->seekFrame)
        return LegacyCoordStatus::Unsupported;

    ScopedGeometrySnapshot geom;
    const LegacyCoordStatus geoSt = geom.Acquire(
        bundle.geometry, bundle.rulerElementId, resolved.geometryRevision);
    if (geoSt != LegacyCoordStatus::Ok) return geoSt;

    MmsUiTimelineViewV1 view{};
    view.h = MakeHeader<MmsUiTimelineViewV1>();
    MmsResult r = bundle.timeline->readView(
        bundle.timeline->context, &geom.snap.target, geom.snap.geometryRevision, &view);
    if (r != MMS_OK) return MapMmsResult(r);
    if (view.scrollRevision != resolved.scrollRevision ||
        view.rowsRevision != resolved.rowsRevision)
        return LegacyCoordStatus::StaleRevision;

    r = bundle.timeline->seekFrame(bundle.timeline->context, &view, resolved.frame, seekFlags);
    return MapMmsResult(r);
}

LegacyCoordStatus ForwardLegacyTimelineScroll(
    const LegacyCoordTargetBundle& bundle, LegacyCoordRegion region,
    uint32_t scrollMask, int32_t firstFrame, int32_t listScroll) noexcept {
    if (region != LegacyCoordRegion::TimelineRuler &&
        region != LegacyCoordRegion::TimelineTracks &&
        region != LegacyCoordRegion::TimelineGrid)
        return LegacyCoordStatus::InvalidArgument;
    if (!bundle.timeline || !bundle.timeline->readView || !bundle.timeline->applyScroll)
        return LegacyCoordStatus::Unsupported;

    ScopedGeometrySnapshot geom;
    const LegacyCoordStatus geoSt = geom.Acquire(
        bundle.geometry, ElementIdForRegion(bundle, region), bundle.expectedGeometryRevision);
    if (geoSt != LegacyCoordStatus::Ok) return geoSt;

    MmsUiTimelineViewV1 view{};
    view.h = MakeHeader<MmsUiTimelineViewV1>();
    MmsResult r = bundle.timeline->readView(
        bundle.timeline->context, &geom.snap.target, geom.snap.geometryRevision, &view);
    if (r != MMS_OK) return MapMmsResult(r);
    if ((bundle.expectedScrollRevision && view.scrollRevision != bundle.expectedScrollRevision) ||
        (bundle.expectedRowsRevision && view.rowsRevision != bundle.expectedRowsRevision))
        return LegacyCoordStatus::StaleRevision;

    MmsUiTimelineScrollV1 req{};
    req.h = MakeHeader<MmsUiTimelineScrollV1>();
    req.mask = scrollMask;
    req.firstFrame = firstFrame;
    req.listScroll = listScroll;
    r = bundle.timeline->applyScroll(bundle.timeline->context, &view, &req);
    return MapMmsResult(r);
}

LegacyCoordStatus ResolveLegacyCoordInverse(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    MmsUiGeometryPointV1 currentClientPx, LegacyResolvedInverse& out) noexcept {
    out = {};
    if (!std::isfinite(currentClientPx.x) || !std::isfinite(currentClientPx.y)) {
        out.status = LegacyCoordStatus::InvalidArgument;
        return out.status;
    }

    // 1. Try Timeline regions (Ruler, Grid, Tracks) via live mms.ui.geometry + mms.ui.timeline.
    if (bundle.geometry && bundle.timeline && bundle.timeline->readView && bundle.timeline->hitTest) {
        const LegacyCoordRegion regions[3] = {
            LegacyCoordRegion::TimelineRuler,
            LegacyCoordRegion::TimelineGrid,
            LegacyCoordRegion::TimelineTracks,
        };
        for (const LegacyCoordRegion reg : regions) {
            ScopedGeometrySnapshot geom;
            if (geom.Acquire(bundle.geometry, ElementIdForRegion(bundle, reg),
                             bundle.expectedGeometryRevision) != LegacyCoordStatus::Ok)
                continue;
            MmsUiGeometryPointV1 localDip{};
            if (!geom.MapClientToLocal(currentClientPx, localDip) || !geom.ContainsLocalDip(localDip))
                continue;
            MmsUiTimelineViewV1 view{};
            view.h = MakeHeader<MmsUiTimelineViewV1>();
            if (bundle.timeline->readView(bundle.timeline->context, &geom.snap.target,
                                          geom.snap.geometryRevision, &view) != MMS_OK)
                continue;
            MmsUiTimelineCellV1 cell{};
            cell.h = MakeHeader<MmsUiTimelineCellV1>();
            const MmsResult hr = bundle.timeline->hitTest(
                bundle.timeline->context, &view, &localDip, &cell);
            if (hr != MMS_OK) continue;

            LegacySemanticPoint sem{};
            sem.region = reg;
            sem.status = LegacyCoordStatus::Ok;
            sem.frame = cell.frame;
            sem.column = cell.column;
            sem.row = cell.row;
            sem.subFracX = (cell.right > cell.left)
                ? std::clamp((localDip.x - cell.left) / (cell.right - cell.left), 0.0, 0.999999)
                : 0.5;
            sem.subFracY = (cell.bottom > cell.top)
                ? std::clamp((localDip.y - cell.top) / (cell.bottom - cell.top), 0.0, 0.999999)
                : 0.5;
            const LegacyCoordStatus proj = ProjectSemanticToClassicClientPoint(ref, sem, out.classicClientPx);
            if (proj != LegacyCoordStatus::Ok) {
                out.status = proj;
                return out.status;
            }
            out.region = reg;
            out.semantic = sem;
            out.status = LegacyCoordStatus::Ok;
            return out.status;
        }
    }

    // 2. Try Interpolation Curve Plot (with L2 replacement canvas handle hitTest priority).
    if (bundle.geometry && bundle.curve && bundle.curve->readView && bundle.curve->hitTest) {
        ScopedGeometrySnapshot geom;
        if (geom.Acquire(bundle.geometry, bundle.curveElementId,
                         bundle.expectedGeometryRevision) == LegacyCoordStatus::Ok) {
            MmsUiGeometryPointV1 localDip{};
            if (geom.MapClientToLocal(currentClientPx, localDip) && geom.ContainsLocalDip(localDip)) {
                MmsUiCurveViewV1 view{};
                view.h = MakeHeader<MmsUiCurveViewV1>();
                if (bundle.curve->readView(bundle.curve->context, &geom.snap.target,
                                           geom.snap.geometryRevision, &view) == MMS_OK) {
                    LegacySemanticPoint sem{};
                    sem.region = LegacyCoordRegion::CurvePlot;
                    sem.status = LegacyCoordStatus::Ok;
                    bool gotRate = false;

                    if (bundle.canvasGeometry && bundle.canvasGeometry->readMap &&
                        bundle.canvasGeometry->hitTest) {
                        MmsUiCanvasMapV1 cmap{};
                        cmap.h = MakeHeader<MmsUiCanvasMapV1>();
                        if (bundle.canvasGeometry->readMap(
                                bundle.canvasGeometry->context, &geom.snap.target,
                                geom.snap.geometryRevision, view.curveRevision, &cmap) == MMS_OK) {
                            out.usedReplacementCanvas = true;
                            MmsUiCanvasPartV1 part{};
                            const MmsResult phr = bundle.canvasGeometry->hitTest(
                                bundle.canvasGeometry->context, &cmap, &localDip, &part);
                            if (phr == MMS_E_CONFLICT) {
                                out.status = LegacyCoordStatus::AmbiguousTarget;
                                return out.status;
                            }
                            if (phr == MMS_OK && (view.flags & MMS_UI_CURVE_CONTROLS) != 0u) {
                                if (part.id == MMS_UI_CURVE_FIRST) {
                                    sem.rateX = view.controls[0].value.x;
                                    sem.rateY = view.controls[0].value.y;
                                    gotRate = true;
                                } else if (part.id == MMS_UI_CURVE_SECOND) {
                                    sem.rateX = view.controls[1].value.x;
                                    sem.rateY = view.controls[1].value.y;
                                    gotRate = true;
                                }
                            }
                        }
                    }

                    if (!gotRate) {
                        MmsUiCurveHitV1 hit{};
                        hit.h = MakeHeader<MmsUiCurveHitV1>();
                        if (bundle.curve->hitTest(bundle.curve->context, &view, &localDip, &hit) == MMS_OK) {
                            sem.rateX = hit.value.x;
                            sem.rateY = hit.value.y;
                            gotRate = true;
                        }
                    }

                    if (gotRate) {
                        const LegacyCoordStatus proj =
                            ProjectSemanticToClassicClientPoint(ref, sem, out.classicClientPx);
                        if (proj != LegacyCoordStatus::Ok) {
                            out.status = proj;
                            return out.status;
                        }
                        out.region = LegacyCoordRegion::CurvePlot;
                        out.semantic = sem;
                        out.status = LegacyCoordStatus::Ok;
                        return out.status;
                    }
                }
            }
        }
    }

    // 3. Try actual live Viewport content rectangle (reflects hide leases & L3 shell override).
    const LONG vpW = bundle.viewportRect.right - bundle.viewportRect.left;
    const LONG vpH = bundle.viewportRect.bottom - bundle.viewportRect.top;
    if (bundle.viewportVisible && vpW > 0 && vpH > 0 &&
        currentClientPx.x >= double(bundle.viewportRect.left) &&
        currentClientPx.x < double(bundle.viewportRect.right) &&
        currentClientPx.y >= double(bundle.viewportRect.top) &&
        currentClientPx.y < double(bundle.viewportRect.bottom)) {
        LegacySemanticPoint sem{};
        sem.region = LegacyCoordRegion::Viewport;
        sem.status = LegacyCoordStatus::Ok;
        sem.viewportU = (currentClientPx.x - double(bundle.viewportRect.left)) / double(vpW);
        sem.viewportV = (currentClientPx.y - double(bundle.viewportRect.top)) / double(vpH);
        const LegacyCoordStatus proj = ProjectSemanticToClassicClientPoint(ref, sem, out.classicClientPx);
        if (proj != LegacyCoordStatus::Ok) {
            out.status = proj;
            return out.status;
        }
        out.region = LegacyCoordRegion::Viewport;
        out.semantic = sem;
        out.status = LegacyCoordStatus::Ok;
        return out.status;
    }

    out.status = LegacyCoordStatus::OutsideRegion;
    return out.status;
}

bool TranslateLivePointerStateToClassic(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    MmsUiPointerStateV1& inout) noexcept {
    bool translated = false;
    LegacyResolvedInverse inv{};
    if (ResolveLegacyCoordInverse(bundle, ref, {double(inout.xPx), double(inout.yPx)}, inv) ==
        LegacyCoordStatus::Ok) {
        inout.xPx = static_cast<int32_t>(std::lround(inv.classicClientPx.x));
        inout.yPx = static_cast<int32_t>(std::lround(inv.classicClientPx.y));
        translated = true;
    }
    if (ResolveLegacyCoordInverse(bundle, ref, {double(inout.previousXPx), double(inout.previousYPx)}, inv) ==
        LegacyCoordStatus::Ok) {
        inout.previousXPx = static_cast<int32_t>(std::lround(inv.classicClientPx.x));
        inout.previousYPx = static_cast<int32_t>(std::lround(inv.classicClientPx.y));
        translated = true;
    }
    return translated;
}

LegacyCoordStatus LegacyCoordDragSession::Begin(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY) noexcept {
    if (active_) Cancel(LegacyDragCancelReason::StaleRevision);
    LegacyResolvedForward resolved{};
    const LegacyCoordStatus st = ResolveLegacyCoordForward(bundle, ref, refX, refY, resolved);
    if (st != LegacyCoordStatus::Ok) {
        active_ = false;
        return st;
    }
    captured_ = resolved;
    active_ = true;
    lastCancel_ = LegacyDragCancelReason::None;
    return LegacyCoordStatus::Ok;
}

LegacyCoordStatus LegacyCoordDragSession::Move(
    const LegacyCoordTargetBundle& bundle, const ClassicMmdLayoutRef& ref,
    double refX, double refY, LegacyResolvedForward& outCurrent) noexcept {
    outCurrent = {};
    if (!active_) return LegacyCoordStatus::TargetNotReady;

    // Validate captured target identity & revisions before advancing drag.
    if (captured_.region == LegacyCoordRegion::Viewport) {
        const LONG vpW = bundle.viewportRect.right - bundle.viewportRect.left;
        const LONG vpH = bundle.viewportRect.bottom - bundle.viewportRect.top;
        if (!bundle.viewportVisible || vpW <= 0 || vpH <= 0) {
            Cancel(LegacyDragCancelReason::TargetHiddenOrDestroyed);
            return LegacyCoordStatus::TargetHiddenOrUnpublished;
        }
        const double vpLeft = double(ref.sidebarWidth + 9);
        const double refVpW = std::max(1.0, double(ref.clientWidth) - vpLeft);
        const double refVpH = std::max(1.0, double(ref.clientHeight - ref.bottomHeight));
        const double u = (refX - vpLeft) / refVpW;
        const double v = refY / refVpH;
        outCurrent = captured_;
        outCurrent.localDip = {u * double(vpW), v * double(vpH)};
        outCurrent.clientPx = {double(bundle.viewportRect.left) + outCurrent.localDip.x,
                               double(bundle.viewportRect.top) + outCurrent.localDip.y};
        outCurrent.screenPx = {bundle.clientOriginScreenPx.x + outCurrent.clientPx.x,
                               bundle.clientOriginScreenPx.y + outCurrent.clientPx.y};
        return LegacyCoordStatus::Ok;
    }

    // Re-validate component existence, target identity, and geometry revision.
    ScopedGeometrySnapshot geom;
    const LegacyCoordStatus geoSt = geom.Acquire(
        bundle.geometry, ElementIdForRegion(bundle, captured_.region), captured_.geometryRevision);
    if (geoSt != LegacyCoordStatus::Ok) {
        Cancel(geoSt == LegacyCoordStatus::StaleRevision
                   ? LegacyDragCancelReason::StaleRevision
                   : LegacyDragCancelReason::TargetHiddenOrDestroyed);
        return geoSt;
    }
    if (!SameTarget(geom.snap.target, captured_.target)) {
        Cancel(LegacyDragCancelReason::StaleRevision);
        return LegacyCoordStatus::StaleRevision;
    }

    LegacyCoordTargetBundle pinned = bundle;
    pinned.expectedGeometryRevision = captured_.geometryRevision;
    pinned.expectedScrollRevision = captured_.scrollRevision;
    pinned.expectedRowsRevision = captured_.rowsRevision;
    pinned.expectedCurveRevision = captured_.curveRevision;

    LegacyResolvedForward next{};
    const LegacyCoordStatus st = ResolveLegacyCoordForward(pinned, ref, refX, refY, next);
    if (st == LegacyCoordStatus::StaleRevision) {
        Cancel(LegacyDragCancelReason::StaleRevision);
        return st;
    }
    if (st == LegacyCoordStatus::TargetHiddenOrUnpublished) {
        Cancel(LegacyDragCancelReason::TargetHiddenOrDestroyed);
        return st;
    }
    if (st == LegacyCoordStatus::Ok && next.region == captured_.region) {
        outCurrent = next;
        return LegacyCoordStatus::Ok;
    }

    // Pointer moved outside the captured region during drag: preserve the
    // captured target identity without switching to another component.
    outCurrent = captured_;
    return LegacyCoordStatus::Ok;
}

LegacyDragCancelReason LegacyCoordDragSession::Commit() noexcept {
    if (!active_) return LegacyDragCancelReason::None;
    active_ = false;
    captured_ = {};
    lastCancel_ = LegacyDragCancelReason::Committed;
    return lastCancel_;
}

LegacyDragCancelReason LegacyCoordDragSession::Cancel(LegacyDragCancelReason reason) noexcept {
    active_ = false;
    captured_ = {};
    lastCancel_ = reason;
    return lastCancel_;
}

} // namespace mikumikustudio::plugins
