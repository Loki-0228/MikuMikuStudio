#include "legacy_ui_coord_forward.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mikumikustudio::plugins;

namespace {

unsigned gChecks = 0;
void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) throw std::runtime_error(msg);
}

bool Near(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

struct MockElement {
    MmsUiTargetRefV1 target{};
    MmsUiGeometryPointV1 originPx{0.0, 0.0};
    double widthDip = 0.0;
    double heightDip = 0.0;
    uint32_t dpi = 96;
    bool visible = true;
};

struct MockHost {
    uint64_t geometryRevision = 10;
    uint64_t scrollRevision = 20;
    uint64_t rowsRevision = 30;
    uint64_t curveRevision = 40;
    MmsUiGeometryPointV1 clientOriginScreenPx{0.0, 0.0};
    int32_t firstFrame = 0;
    int32_t listScroll = 0;
    uint32_t columnCount = 10;
    uint32_t rowCount = 20;
    int32_t collapsedGroupRow = -1;
    bool allowSeek = true;
    bool allowScroll = true;

    int seekCalls = 0;
    int32_t lastSeekFrame = -1;
    uint32_t lastSeekFlags = 0;
    int scrollCalls = 0;
    uint32_t lastScrollMask = 0;
    int32_t lastScrollFrame = 0;
    int32_t lastScrollRow = 0;

    // Curve mock state
    uint32_t curveFlags = MMS_UI_CURVE_EDITABLE | MMS_UI_CURVE_CONTROLS;
    MmsUiGeometryPointV1 ctrl1{20.0, 20.0};
    MmsUiGeometryPointV1 ctrl2{107.0, 107.0};

    // Optional L2 replacement canvas state
    bool replacementCurveActive = false;
    bool replacementCurvePublishParts = true;
    bool replacementCurveOverlapConflict = false;
    MmsUiCanvasPartV1 replacementParts[2]{};
    bool replacementTimelineActive = false;

    std::map<std::string, MockElement> elements;
    std::map<MmsHandle, std::string> snapshots;
    MmsHandle nextHandle = 1;
    int activeSnapshots = 0;

    MockHost() {
        ResetDefault100();
    }

    void ResetDefault100() {
        geometryRevision = 10;
        scrollRevision = 20;
        rowsRevision = 30;
        curveRevision = 40;
        clientOriginScreenPx = {100.0, 50.0};
        firstFrame = 0;
        listScroll = 0;
        columnCount = 10;
        rowCount = 20;
        collapsedGroupRow = -1;
        allowSeek = true;
        allowScroll = true;
        curveFlags = MMS_UI_CURVE_EDITABLE | MMS_UI_CURVE_CONTROLS;
        ctrl1 = {20.0, 20.0};
        ctrl2 = {107.0, 107.0};
        replacementCurveActive = false;
        replacementCurvePublishParts = true;
        replacementCurveOverlapConflict = false;
        replacementTimelineActive = false;
        elements.clear();
        elements["mms.catalog.main.hotspot.timeline.ruler"] = {
            {{sizeof(MmsUiTargetRefV1), 1, 0}, 1, 1, 1},
            {101.0, 145.0}, 130.0, 15.0, 96, true};
        elements["mms.catalog.main.hotspot.timeline.tracks"] = {
            {{sizeof(MmsUiTargetRefV1), 1, 0}, 2, 1, 1},
            {21.0, 161.0}, 75.0, 280.0, 96, true};
        elements["mms.catalog.main.hotspot.timeline.grid"] = {
            {{sizeof(MmsUiTargetRefV1), 1, 0}, 3, 1, 1},
            {96.0, 161.0}, 134.0, 280.0, 96, true};
        elements["mms.catalog.main.hotspot.curve.plot"] = {
            {{sizeof(MmsUiTargetRefV1), 1, 0}, 4, 1, 1},
            {8.0, 585.0}, 128.0, 128.0, 96, true};
    }

    const MockElement* FindByTarget(const MmsUiTargetRefV1& t) const {
        for (const auto& kv : elements) {
            if (kv.second.target.element == t.element &&
                kv.second.target.instanceGeneration == t.instanceGeneration &&
                kv.second.target.projectEpoch == t.projectEpoch)
                return &kv.second;
        }
        return nullptr;
    }

    MmsUiGeometryApiV1 GeometryApi() {
        MmsUiGeometryApiV1 api{};
        api.h = {sizeof(MmsUiGeometryApiV1), 1, 0};
        api.context = this;
        api.resolve = [](void* ctx, MmsString id, MmsUiTargetRefV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            const std::string key(id.data, id.bytes);
            auto it = h->elements.find(key);
            if (it == h->elements.end()) return MMS_E_NOT_FOUND;
            *out = it->second.target;
            return MMS_OK;
        };
        api.acquire = [](void* ctx, const MmsUiTargetRefV1* target, uint64_t expectedRev,
                         MmsUiGeometrySnapshotV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            for (const auto& kv : h->elements) {
                if (kv.second.target.element == target->element) {
                    if (kv.second.target.instanceGeneration != target->instanceGeneration ||
                        kv.second.target.projectEpoch != target->projectEpoch) return MMS_E_STALE;
                    if (!kv.second.visible) return MMS_E_NOT_READY;
                    if (expectedRev != 0 && expectedRev != h->geometryRevision) return MMS_E_STALE;
                    const MmsHandle handle = h->nextHandle++;
                    h->snapshots[handle] = kv.first;
                    ++h->activeSnapshots;
                    out->handle = handle;
                    out->target = kv.second.target;
                    out->geometryRevision = h->geometryRevision;
                    out->originPx = kv.second.originPx;
                    out->widthDip = kv.second.widthDip;
                    out->heightDip = kv.second.heightDip;
                    out->targetDpi = kv.second.dpi;
                    out->clientDpi = kv.second.dpi;
                    return MMS_OK;
                }
            }
            return MMS_E_NOT_FOUND;
        };
        api.mapPoints = [](void* ctx, MmsHandle snap, uint32_t from, uint32_t to,
                           const MmsUiGeometryPointV1* pts, uint32_t count,
                           MmsUiGeometryPointV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            auto it = h->snapshots.find(snap);
            if (it == h->snapshots.end()) return MMS_E_STALE;
            const auto& el = h->elements.at(it->second);
            const double scale = double(el.dpi) / 96.0;
            for (uint32_t i = 0; i < count; ++i) {
                MmsUiGeometryPointV1 clientPx{};
                if (from == MMS_UI_GEOMETRY_LOCAL_DIP) {
                    clientPx = {el.originPx.x + pts[i].x * scale, el.originPx.y + pts[i].y * scale};
                } else if (from == MMS_UI_GEOMETRY_CLIENT_PX) {
                    clientPx = pts[i];
                } else if (from == MMS_UI_GEOMETRY_SCREEN_PX) {
                    clientPx = {pts[i].x - h->clientOriginScreenPx.x, pts[i].y - h->clientOriginScreenPx.y};
                } else {
                    return MMS_E_UNSUPPORTED;
                }
                if (to == MMS_UI_GEOMETRY_LOCAL_DIP) {
                    out[i] = {(clientPx.x - el.originPx.x) / scale, (clientPx.y - el.originPx.y) / scale};
                } else if (to == MMS_UI_GEOMETRY_CLIENT_PX) {
                    out[i] = clientPx;
                } else if (to == MMS_UI_GEOMETRY_SCREEN_PX) {
                    out[i] = {h->clientOriginScreenPx.x + clientPx.x, h->clientOriginScreenPx.y + clientPx.y};
                } else {
                    return MMS_E_UNSUPPORTED;
                }
            }
            return MMS_OK;
        };
        api.releaseSnapshot = [](void* ctx, MmsHandle snap) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            auto it = h->snapshots.find(snap);
            if (it != h->snapshots.end()) {
                h->snapshots.erase(it);
                --h->activeSnapshots;
            }
            return MMS_OK;
        };
        return api;
    }

    MmsUiTimelineApiV1 TimelineApi() {
        MmsUiTimelineApiV1 api{};
        api.h = {sizeof(MmsUiTimelineApiV1), 1, 0};
        api.context = this;
        api.readView = [](void* ctx, const MmsUiTargetRefV1* target, uint64_t geoRev,
                          MmsUiTimelineViewV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (geoRev != h->geometryRevision) return MMS_E_STALE;
            const auto* el = h->FindByTarget(*target);
            if (!el || !el->visible) return MMS_E_NOT_READY;
            out->target = *target;
            out->geometryRevision = h->geometryRevision;
            out->scrollRevision = h->scrollRevision;
            out->rowsRevision = h->rowsRevision;
            out->part = static_cast<uint32_t>(target->element == 1 ? MMS_UI_TIMELINE_RULER
                         : target->element == 2 ? MMS_UI_TIMELINE_TRACKS : MMS_UI_TIMELINE_GRID);
            out->firstFrame = h->firstFrame;
            out->columnCount = out->part == MMS_UI_TIMELINE_TRACKS ? 0u : h->columnCount;
            out->rowCount = out->part == MMS_UI_TIMELINE_RULER ? 0u : h->rowCount;
            out->modelSlot = 0;
            out->listScroll = h->listScroll;
            return MMS_OK;
        };
        api.locate = [](void* ctx, const MmsUiTimelineViewV1* view, int32_t frame, uint32_t row,
                        MmsUiTimelineCellV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (view->geometryRevision != h->geometryRevision ||
                view->scrollRevision != h->scrollRevision ||
                view->rowsRevision != h->rowsRevision) return MMS_E_STALE;
            if (view->part == MMS_UI_TIMELINE_RULER) {
                const int col = frame - h->firstFrame;
                if (col < 0 || static_cast<uint32_t>(col) >= h->columnCount) return MMS_E_NOT_FOUND;
                out->frame = frame;
                out->column = static_cast<uint32_t>(col);
                out->row = UINT32_MAX;
                out->kind = MMS_UI_TIMELINE_EMPTY;
                out->ownerSlot = UINT32_MAX;
                out->index = UINT32_MAX;
                out->flags = 0;
                out->left = col * 13.0;
                out->right = (col + 1) * 13.0;
                out->top = 0.0;
                out->bottom = 15.0;
                return MMS_OK;
            }
            if (view->part == MMS_UI_TIMELINE_TRACKS) {
                if (row >= h->rowCount) return MMS_E_NOT_FOUND;
                out->frame = 0;
                out->column = UINT32_MAX;
                out->row = row;
                const bool collapsed = (static_cast<int32_t>(row) == h->collapsedGroupRow);
                out->kind = collapsed ? MMS_UI_TIMELINE_GROUP : MMS_TIMELINE_BONE;
                out->ownerSlot = 0;
                out->index = row + static_cast<uint32_t>(h->listScroll);
                out->flags = collapsed ? MMS_UI_TIMELINE_COLLAPSED : 0u;
                out->left = 0.0;
                out->right = 75.0;
                out->top = row * 14.0;
                out->bottom = (row + 1) * 14.0;
                return MMS_OK;
            }
            // GRID
            const int col = frame - h->firstFrame;
            if (col < 0 || static_cast<uint32_t>(col) >= h->columnCount || row >= h->rowCount)
                return MMS_E_NOT_FOUND;
            out->frame = frame;
            out->column = static_cast<uint32_t>(col);
            out->row = row;
            const bool collapsed = (static_cast<int32_t>(row) == h->collapsedGroupRow);
            out->kind = collapsed ? MMS_UI_TIMELINE_GROUP : MMS_TIMELINE_BONE;
            out->ownerSlot = 0;
            out->index = row + static_cast<uint32_t>(h->listScroll);
            out->flags = collapsed ? MMS_UI_TIMELINE_COLLAPSED : 0u;
            out->left = col == 0 ? 0.0 : 4.0 + col * 13.0;
            out->right = 4.0 + (col + 1) * 13.0;
            out->top = row * 14.0;
            out->bottom = (row + 1) * 14.0;
            return MMS_OK;
        };
        api.hitTest = [](void* ctx, const MmsUiTimelineViewV1* view,
                         const MmsUiGeometryPointV1* localDip, MmsUiTimelineCellV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (view->geometryRevision != h->geometryRevision) return MMS_E_STALE;
            if (view->part == MMS_UI_TIMELINE_RULER) {
                const int col = static_cast<int>(localDip->x / 13.0);
                if (col < 0 || static_cast<uint32_t>(col) >= h->columnCount) return MMS_E_NOT_FOUND;
                return h->TimelineApi().locate(ctx, view, h->firstFrame + col, UINT32_MAX, out);
            }
            if (view->part == MMS_UI_TIMELINE_TRACKS) {
                const int row = static_cast<int>(localDip->y / 14.0);
                if (row < 0 || static_cast<uint32_t>(row) >= h->rowCount) return MMS_E_NOT_FOUND;
                return h->TimelineApi().locate(ctx, view, 0, static_cast<uint32_t>(row), out);
            }
            const int col = localDip->x < 4.0 ? 0 : static_cast<int>((localDip->x - 4.0) / 13.0);
            const int row = static_cast<int>(localDip->y / 14.0);
            if (col < 0 || static_cast<uint32_t>(col) >= h->columnCount ||
                row < 0 || static_cast<uint32_t>(row) >= h->rowCount) return MMS_E_NOT_FOUND;
            return h->TimelineApi().locate(ctx, view, h->firstFrame + col, static_cast<uint32_t>(row), out);
        };
        api.seekFrame = [](void* ctx, const MmsUiTimelineViewV1* view, int32_t frame, uint32_t flags) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (!h->allowSeek) return MMS_E_UNSUPPORTED;
            if (view->geometryRevision != h->geometryRevision ||
                view->scrollRevision != h->scrollRevision) return MMS_E_STALE;
            ++h->seekCalls;
            h->lastSeekFrame = frame;
            h->lastSeekFlags = flags;
            return MMS_OK;
        };
        api.applyScroll = [](void* ctx, const MmsUiTimelineViewV1* view,
                             const MmsUiTimelineScrollV1* req) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (!h->allowScroll) return MMS_E_UNSUPPORTED;
            if (view->geometryRevision != h->geometryRevision ||
                view->scrollRevision != h->scrollRevision) return MMS_E_STALE;
            ++h->scrollCalls;
            h->lastScrollMask = req->mask;
            h->lastScrollFrame = req->firstFrame;
            h->lastScrollRow = req->listScroll;
            if (req->mask & MMS_UI_TIMELINE_SCROLL_FRAME) h->firstFrame = req->firstFrame;
            if (req->mask & MMS_UI_TIMELINE_SCROLL_ROW) h->listScroll = req->listScroll;
            ++h->scrollRevision;
            return MMS_OK;
        };
        return api;
    }

    MmsUiCurveApiV1 CurveApi() {
        MmsUiCurveApiV1 api{};
        api.h = {sizeof(MmsUiCurveApiV1), 1, 0};
        api.context = this;
        api.readView = [](void* ctx, const MmsUiTargetRefV1* target, uint64_t geoRev,
                          MmsUiCurveViewV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (geoRev != h->geometryRevision) return MMS_E_STALE;
            const auto* el = h->FindByTarget(*target);
            if (!el || !el->visible) return MMS_E_NOT_READY;
            out->target = *target;
            out->geometryRevision = h->geometryRevision;
            out->curveRevision = h->curveRevision;
            out->mode = MMS_UI_CURVE_RATE;
            out->flags = h->curveFlags;
            out->kind = MMS_TIMELINE_BONE;
            out->ownerSlot = 0;
            out->boneIndex = 3;
            out->xMin = 0.0; out->xMax = 127.0;
            out->yMin = 0.0; out->yMax = 127.0;
            out->controls[0].value = h->ctrl1;
            out->controls[0].localDip = {h->ctrl1.x, 127.0 - h->ctrl1.y};
            out->controls[1].value = h->ctrl2;
            out->controls[1].localDip = {h->ctrl2.x, 127.0 - h->ctrl2.y};
            return MMS_OK;
        };
        api.locate = [](void* ctx, const MmsUiCurveViewV1* view,
                        const MmsUiGeometryPointV1* val, MmsUiGeometryPointV1* outDip) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (view->curveRevision != h->curveRevision) return MMS_E_STALE;
            const auto* el = h->FindByTarget(view->target);
            if (!el) return MMS_E_NOT_FOUND;
            outDip->x = (val->x / 127.0) * (el->widthDip - 1.0);
            outDip->y = ((127.0 - val->y) / 127.0) * (el->heightDip - 1.0);
            return MMS_OK;
        };
        api.hitTest = [](void* ctx, const MmsUiCurveViewV1* view,
                         const MmsUiGeometryPointV1* localDip, MmsUiCurveHitV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (view->curveRevision != h->curveRevision) return MMS_E_STALE;
            const auto* el = h->FindByTarget(view->target);
            if (!el) return MMS_E_NOT_FOUND;
            out->handle = MMS_UI_CURVE_NONE;
            out->value.x = (localDip->x / (el->widthDip - 1.0)) * 127.0;
            out->value.y = 127.0 - (localDip->y / (el->heightDip - 1.0)) * 127.0;
            return MMS_OK;
        };
        return api;
    }

    MmsUiCanvasGeometryApiV1 CanvasGeometryApi() {
        MmsUiCanvasGeometryApiV1 api{};
        api.h = {sizeof(MmsUiCanvasGeometryApiV1), 1, 0};
        api.context = this;
        api.readMap = [](void* ctx, const MmsUiTargetRefV1* target, uint64_t geoRev,
                         uint64_t contentRev, MmsUiCanvasMapV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (geoRev != h->geometryRevision) return MMS_E_STALE;
            if (target->element == 4 && h->replacementCurveActive) {
                if (contentRev != h->curveRevision) return MMS_E_STALE;
                out->target = *target;
                out->geometryRevision = geoRev;
                out->contentRevision = contentRev;
                out->presentationRevision = 7;
                out->partCount = h->replacementCurvePublishParts ? 2u : 0u;
                return MMS_OK;
            }
            if ((target->element == 1 || target->element == 2 || target->element == 3) &&
                h->replacementTimelineActive) {
                out->target = *target;
                out->geometryRevision = geoRev;
                out->contentRevision = contentRev;
                out->presentationRevision = 9;
                out->partCount = 1u;
                return MMS_OK;
            }
            return MMS_E_NOT_FOUND;
        };
        api.locate = [](void* ctx, const MmsUiCanvasMapV1* map, uint32_t id,
                        MmsUiCanvasPartV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (map->target.element != 4 || !h->replacementCurveActive || !h->replacementCurvePublishParts)
                return MMS_E_NOT_FOUND;
            if (id == MMS_UI_CURVE_FIRST) { *out = h->replacementParts[0]; return MMS_OK; }
            if (id == MMS_UI_CURVE_SECOND) { *out = h->replacementParts[1]; return MMS_OK; }
            return MMS_E_NOT_FOUND;
        };
        api.hitTest = [](void* ctx, const MmsUiCanvasMapV1* map, const MmsUiGeometryPointV1* localDip,
                         MmsUiCanvasPartV1* out) -> MmsResult {
            auto* h = static_cast<MockHost*>(ctx);
            if (map->target.element != 4 || !h->replacementCurveActive || !h->replacementCurvePublishParts)
                return MMS_E_NOT_FOUND;
            if (h->replacementCurveOverlapConflict) return MMS_E_CONFLICT;
            for (const auto& p : h->replacementParts) {
                if (localDip->x >= p.left && localDip->x < p.right &&
                    localDip->y >= p.top && localDip->y < p.bottom) {
                    *out = p;
                    return MMS_OK;
                }
            }
            return MMS_E_NOT_FOUND;
        };
        return api;
    }

    LegacyCoordTargetBundle Bundle(const MmsUiGeometryApiV1& g, const MmsUiTimelineApiV1& t,
                                   const MmsUiCurveApiV1& c, const MmsUiCanvasGeometryApiV1* cg,
                                   RECT vp = {251, 0, 1280, 560}, bool vpVisible = true) const {
        LegacyCoordTargetBundle b{};
        b.geometry = &g;
        b.timeline = &t;
        b.curve = &c;
        b.canvasGeometry = cg;
        b.viewportRect = vp;
        b.viewportVisible = vpVisible;
        b.clientOriginScreenPx = clientOriginScreenPx;
        return b;
    }
};

void TestDefaultAndSeparators() {
    MockHost host;
    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    const auto bundle = host.Bundle(g, t, c, &cg);
    const ClassicMmdLayoutRef ref{};

    // Separators & out-of-bounds must return OutsideRegion (never guess nearest).
    LegacyResolvedForward fwd{};
    Check(ResolveLegacyCoordForward(bundle, ref, 20.0, 170.0, fwd) == LegacyCoordStatus::OutsideRegion,
          "vertical separator x=20 rejected");
    Check(ResolveLegacyCoordForward(bundle, ref, 120.0, 160.0, fwd) == LegacyCoordStatus::OutsideRegion,
          "horizontal separator y=160 rejected");
    Check(ResolveLegacyCoordForward(bundle, ref, -5.0, 200.0, fwd) == LegacyCoordStatus::OutsideRegion,
          "negative refX rejected");

    // 1. Timeline Ruler frame 3 -> forward & inverse round-trip.
    const double rulerRefX = 100.0 + 3 * 13.0 + 6.5;
    const double rulerRefY = 152.0;
    Check(ResolveLegacyCoordForward(bundle, ref, rulerRefX, rulerRefY, fwd) == LegacyCoordStatus::Ok,
          "ruler forward ok");
    Check(fwd.region == LegacyCoordRegion::TimelineRuler && fwd.frame == 3, "ruler resolved frame 3");
    LegacyResolvedInverse inv{};
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "ruler inverse ok");
    Check(inv.region == LegacyCoordRegion::TimelineRuler && inv.semantic.frame == 3,
          "ruler round-trip frame 3");
    Check(Near(inv.classicClientPx.x, rulerRefX, 0.5) && Near(inv.classicClientPx.y, rulerRefY, 0.5),
          "ruler round-trip pixel accuracy");

    // 2. Timeline Grid (frame 2, row 4).
    const double gridRefX = 100.0 + 2 * 13.0 + 5.0;
    const double gridRefY = 161.0 + 4 * 14.0 + 7.0;
    Check(ResolveLegacyCoordForward(bundle, ref, gridRefX, gridRefY, fwd) == LegacyCoordStatus::Ok,
          "grid forward ok");
    Check(fwd.region == LegacyCoordRegion::TimelineGrid && fwd.frame == 2 && fwd.row == 4,
          "grid resolved frame 2 row 4");
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "grid inverse ok");
    Check(inv.semantic.frame == 2 && inv.semantic.row == 4, "grid round-trip frame 2 row 4");

    // 3. Timeline Tracks (row 5).
    const double trackRefX = 50.0;
    const double trackRefY = 161.0 + 5 * 14.0 + 7.0;
    Check(ResolveLegacyCoordForward(bundle, ref, trackRefX, trackRefY, fwd) == LegacyCoordStatus::Ok,
          "tracks forward ok");
    Check(fwd.region == LegacyCoordRegion::TimelineTracks && fwd.row == 5, "tracks resolved row 5");
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "tracks inverse ok");
    Check(inv.semantic.row == 5, "tracks round-trip row 5");

    // 4. Curve Plot handle FIRST (20, 20).
    const double curveRefX = 8.0 + 20.0;
    const double curveRefY = double(ref.clientHeight - 8) - 20.0;
    Check(ResolveLegacyCoordForward(bundle, ref, curveRefX, curveRefY, fwd) == LegacyCoordStatus::Ok,
          "curve forward ok");
    Check(fwd.region == LegacyCoordRegion::CurvePlot && fwd.curveHandle == MMS_UI_CURVE_FIRST,
          "curve matched handle FIRST");
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "curve inverse ok");
    Check(Near(inv.semantic.rateX, 20.0, 0.5) && Near(inv.semantic.rateY, 20.0, 0.5),
          "curve round-trip rate (20,20)");

    // 5. Viewport content rect.
    const double vpRefX = 251.0 + 514.5;
    const double vpRefY = 280.0;
    Check(ResolveLegacyCoordForward(bundle, ref, vpRefX, vpRefY, fwd) == LegacyCoordStatus::Ok,
          "viewport forward ok");
    Check(fwd.region == LegacyCoordRegion::Viewport, "viewport region");
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "viewport inverse ok");
    Check(Near(inv.classicClientPx.x, vpRefX, 0.5) && Near(inv.classicClientPx.y, vpRefY, 0.5),
          "viewport round-trip");
    Check(host.activeSnapshots == 0, "all geometry snapshots released");
}

void TestDpiNegativeScreenAndScroll() {
    MockHost host;
    host.firstFrame = 120;
    host.listScroll = 15;
    host.clientOriginScreenPx = {-1920.0, -1080.0}; // Secondary monitor with negative coords!
    for (auto& kv : host.elements) {
        kv.second.dpi = 192; // 200% DPI
        kv.second.originPx.x *= 2.0;
        kv.second.originPx.y *= 2.0;
    }
    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    const auto bundle = host.Bundle(g, t, c, &cg, {502, 0, 2560, 1120}, true);
    ClassicMmdLayoutRef ref{};
    ref.firstFrame = 120;
    ref.listScroll = 15;

    // Grid cell (frame 124, row 3) at 200% DPI + negative virtual-screen origin.
    LegacyResolvedForward fwd{};
    Check(ResolveLegacyCoordForward(bundle, ref, 100.0 + 4 * 13.0 + 6.5, 161.0 + 3 * 14.0 + 7.0, fwd) ==
              LegacyCoordStatus::Ok, "200% DPI scrolled grid forward ok");
    Check(fwd.frame == 124 && fwd.row == 3 && fwd.trackIndex == 18, "scrolled semantic frame/trackIndex");
    Check(fwd.screenPx.x < -1000.0 && fwd.screenPx.y < 0.0, "negative multi-monitor screenPx preserved");
    LegacyResolvedInverse inv{};
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "200% DPI scrolled grid inverse ok");
    Check(inv.semantic.frame == 124 && inv.semantic.row == 3, "200% DPI scrolled grid round-trip");
    Check(host.activeSnapshots == 0, "all snapshots released after DPI test");
}

void TestL2ReplacementCanvasAndL3ShellViewport() {
    MockHost host;
    // Relocate curve panel to a docked right-side L2 replacement panel at (900, 120), 256x256 DIP!
    auto& curveEl = host.elements["mms.catalog.main.hotspot.curve.plot"];
    curveEl.originPx = {900.0, 120.0};
    curveEl.widthDip = 256.0;
    curveEl.heightDip = 256.0;
    curveEl.dpi = 144; // 150% DPI
    host.replacementCurveActive = true;
    host.replacementParts[0] = {MMS_UI_CURVE_FIRST, 0, {48.0, 208.0}, 40.0, 200.0, 56.0, 216.0};
    host.replacementParts[1] = {MMS_UI_CURVE_SECOND, 0, {210.0, 44.0}, 202.0, 36.0, 218.0, 52.0};
    host.replacementTimelineActive = true;

    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    // L3 Shell embedded viewport: offset to (320, 48, 920, 528)
    const RECT shellVp{320, 48, 920, 528};
    const auto bundle = host.Bundle(g, t, c, &cg, shellVp, true);
    const ClassicMmdLayoutRef ref{};

    // Curve handle FIRST in classic 9.32 space -> hits replacement part[0] at (48, 208) DIP!
    LegacyResolvedForward fwd{};
    Check(ResolveLegacyCoordForward(bundle, ref, 8.0 + 20.0, double(ref.clientHeight - 8) - 20.0, fwd) ==
              LegacyCoordStatus::Ok, "L2 replacement curve handle forward ok");
    Check(fwd.usedReplacementCanvas && fwd.curveHandle == MMS_UI_CURVE_FIRST,
          "resolved through L2 replacement canvas");
    Check(Near(fwd.localDip.x, 48.0) && Near(fwd.localDip.y, 208.0),
          "used published replacement part center");
    Check(Near(fwd.clientPx.x, 900.0 + 48.0 * 1.5) && Near(fwd.clientPx.y, 120.0 + 208.0 * 1.5),
          "mapped replacement local DIP to 150% clientPx");

    // Inverse from replacement canvas handle -> recovers classic (20, 20)!
    const MmsUiGeometryPointV1 savedHandleClientPx = fwd.clientPx;
    LegacyResolvedInverse inv{};
    Check(ResolveLegacyCoordInverse(bundle, ref, savedHandleClientPx, inv) == LegacyCoordStatus::Ok,
          "L2 replacement curve inverse ok");
    Check(inv.usedReplacementCanvas && Near(inv.semantic.rateX, 20.0) && Near(inv.semantic.rateY, 20.0),
          "L2 replacement inverse recovered rate (20, 20)");

    // Missing published part on replacement canvas -> TargetHiddenOrUnpublished (never infer native!).
    host.replacementCurvePublishParts = false;
    Check(ResolveLegacyCoordForward(bundle, ref, 8.0 + 20.0, double(ref.clientHeight - 8) - 20.0, fwd) ==
              LegacyCoordStatus::TargetHiddenOrUnpublished,
          "missing replacement part refuses native fallback");
    host.replacementCurvePublishParts = true;

    // Overlapping parts conflict on inverse hitTest -> AmbiguousTarget.
    host.replacementCurveOverlapConflict = true;
    Check(ResolveLegacyCoordInverse(bundle, ref, savedHandleClientPx, inv) == LegacyCoordStatus::AmbiguousTarget,
          "overlapping replacement parts report AmbiguousTarget");
    host.replacementCurveOverlapConflict = false;

    // L3 Shell embedded viewport: classic center (u=0.5, v=0.5) -> shellVp center (620, 288).
    const double classicVpCenterX = 251.0 + 0.5 * (1280.0 - 251.0);
    const double classicVpCenterY = 0.5 * 560.0;
    Check(ResolveLegacyCoordForward(bundle, ref, classicVpCenterX, classicVpCenterY, fwd) ==
              LegacyCoordStatus::Ok, "L3 shell viewport forward ok");
    Check(Near(fwd.clientPx.x, 620.0, 0.5) && Near(fwd.clientPx.y, 288.0, 0.5),
          "L3 shell viewport mapped to embedded rect center");
    Check(ResolveLegacyCoordInverse(bundle, ref, fwd.clientPx, inv) == LegacyCoordStatus::Ok,
          "L3 shell viewport inverse ok");
    Check(Near(inv.classicClientPx.x, classicVpCenterX, 0.5) &&
          Near(inv.classicClientPx.y, classicVpCenterY, 0.5),
          "L3 shell viewport round-trip");

    // Hidden L3 shell viewport -> TargetHiddenOrUnpublished.
    const auto hiddenVpBundle = host.Bundle(g, t, c, &cg, shellVp, false);
    Check(ResolveLegacyCoordForward(hiddenVpBundle, ref, classicVpCenterX, classicVpCenterY, fwd) ==
              LegacyCoordStatus::TargetHiddenOrUnpublished,
          "hidden L3 shell viewport rejected");
    Check(host.activeSnapshots == 0, "all snapshots released after L2/L3 test");
}

void TestDiagnosticsAndTypedWrites() {
    MockHost host;
    host.collapsedGroupRow = 2;
    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    auto bundle = host.Bundle(g, t, c, &cg);
    const ClassicMmdLayoutRef ref{};

    // Collapsed group header on Grid & Tracks -> AmbiguousTarget!
    LegacyResolvedForward fwd{};
    Check(ResolveLegacyCoordForward(bundle, ref, 115.0, 161.0 + 2 * 14.0 + 5.0, fwd) ==
              LegacyCoordStatus::AmbiguousTarget, "collapsed group grid rejected");
    Check(ResolveLegacyCoordForward(bundle, ref, 50.0, 161.0 + 2 * 14.0 + 5.0, fwd) ==
              LegacyCoordStatus::AmbiguousTarget, "collapsed group track rejected");

    // Hidden sidebar (ruler/grid/tracks invisible) -> TargetHiddenOrUnpublished.
    host.elements["mms.catalog.main.hotspot.timeline.ruler"].visible = false;
    Check(ResolveLegacyCoordForward(bundle, ref, 120.0, 150.0, fwd) ==
              LegacyCoordStatus::TargetHiddenOrUnpublished, "hidden ruler rejected");
    host.elements["mms.catalog.main.hotspot.timeline.ruler"].visible = true;

    // Stale geometryRevision / scrollRevision / curveRevision -> StaleRevision.
    bundle.expectedGeometryRevision = 999;
    Check(ResolveLegacyCoordForward(bundle, ref, 120.0, 150.0, fwd) ==
              LegacyCoordStatus::StaleRevision, "stale geometryRevision rejected");
    bundle.expectedGeometryRevision = 0;
    bundle.expectedScrollRevision = 999;
    Check(ResolveLegacyCoordForward(bundle, ref, 120.0, 150.0, fwd) ==
              LegacyCoordStatus::StaleRevision, "stale scrollRevision rejected");
    bundle.expectedScrollRevision = 0;

    // Blocked curve handle -> TargetBlocked.
    host.curveFlags |= MMS_UI_CURVE_FIRST_BLOCKED;
    Check(ResolveLegacyCoordForward(bundle, ref, 8.0 + 20.0, double(ref.clientHeight - 8) - 20.0, fwd) ==
              LegacyCoordStatus::TargetBlocked, "blocked curve handle FIRST rejected");
    host.curveFlags &= ~MMS_UI_CURVE_FIRST_BLOCKED;

    // Controlled typed write forwarding: ruler seek & timeline scroll.
    Check(ForwardLegacyTimelineRulerSeek(bundle, ref, 100.0 + 4 * 13.0 + 5.0, 152.0,
                                         MMS_UI_TIMELINE_SEEK_REVEAL, &fwd) == LegacyCoordStatus::Ok,
          "typed ruler seek ok");
    Check(host.seekCalls == 1 && host.lastSeekFrame == 4 &&
          host.lastSeekFlags == MMS_UI_TIMELINE_SEEK_REVEAL, "seekFrame delivered frame 4");

    host.allowSeek = false;
    Check(ForwardLegacyTimelineRulerSeek(bundle, ref, 100.0 + 5 * 13.0 + 5.0, 152.0, 0) ==
              LegacyCoordStatus::PermissionDenied, "denied seek returns PermissionDenied");
    Check(host.seekCalls == 1, "denied seek did not mutate host");
    host.allowSeek = true;

    Check(ForwardLegacyTimelineScroll(bundle, LegacyCoordRegion::TimelineGrid,
                                      MMS_UI_TIMELINE_SCROLL_FRAME | MMS_UI_TIMELINE_SCROLL_ROW,
                                      30, 6) == LegacyCoordStatus::Ok, "typed scroll ok");
    Check(host.scrollCalls == 1 && host.firstFrame == 30 && host.listScroll == 6,
          "applyScroll updated firstFrame and listScroll");

    host.allowScroll = false;
    Check(ForwardLegacyTimelineScroll(bundle, LegacyCoordRegion::TimelineGrid,
                                      MMS_UI_TIMELINE_SCROLL_FRAME, 50, 0) ==
              LegacyCoordStatus::PermissionDenied, "denied scroll returns PermissionDenied");
    Check(host.scrollCalls == 1, "denied scroll did not mutate host");
    Check(host.activeSnapshots == 0, "all snapshots released after diagnostics test");
}

void TestDragCaptureLifecycleAndPerf() {
    MockHost host;
    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    const auto bundle = host.Bundle(g, t, c, &cg);
    const ClassicMmdLayoutRef ref{};

    LegacyCoordDragSession drag;
    Check(drag.Begin(bundle, ref, 100.0 + 1 * 13.0 + 5.0, 161.0 + 1 * 14.0 + 5.0) ==
              LegacyCoordStatus::Ok, "drag begin on grid ok");
    Check(drag.Active() && drag.CapturedRegion() == LegacyCoordRegion::TimelineGrid,
          "drag captured grid");

    // Move inside grid -> updates cell.
    LegacyResolvedForward cur{};
    Check(drag.Move(bundle, ref, 100.0 + 3 * 13.0 + 5.0, 161.0 + 2 * 14.0 + 5.0, cur) ==
              LegacyCoordStatus::Ok, "drag move inside grid ok");
    Check(cur.frame == 3 && cur.row == 2, "drag move resolved new grid cell");

    // Move outside into viewport -> preserves captured grid target (no component switch!).
    Check(drag.Move(bundle, ref, 600.0, 200.0, cur) == LegacyCoordStatus::Ok,
          "drag move outside preserves capture");
    Check(cur.region == LegacyCoordRegion::TimelineGrid && drag.Active(),
          "drag stayed pinned to grid");
    Check(drag.Commit() == LegacyDragCancelReason::Committed && !drag.Active(),
          "drag commit releases capture");

    // Stale geometryRevision during drag -> auto-cancels with StaleRevision.
    Check(drag.Begin(bundle, ref, 100.0 + 1 * 13.0 + 5.0, 161.0 + 1 * 14.0 + 5.0) ==
              LegacyCoordStatus::Ok, "second drag begin ok");
    ++host.geometryRevision;
    Check(drag.Move(bundle, ref, 100.0 + 2 * 13.0 + 5.0, 161.0 + 1 * 14.0 + 5.0, cur) ==
              LegacyCoordStatus::StaleRevision, "stale revision during drag rejected");
    Check(!drag.Active() && drag.LastCancelReason() == LegacyDragCancelReason::StaleRevision,
          "stale drag auto-cancelled");

    // Explicit Cancel reasons (Esc / FocusLost / PluginUnload).
    Check(drag.Begin(bundle, ref, 120.0, 152.0) == LegacyCoordStatus::Ok, "ruler drag begin ok");
    Check(drag.Cancel(LegacyDragCancelReason::EscapeKey) == LegacyDragCancelReason::EscapeKey &&
          !drag.Active(), "Esc cancels drag");
    Check(drag.Begin(bundle, ref, 120.0, 152.0) == LegacyCoordStatus::Ok, "ruler drag begin 2 ok");
    Check(drag.Cancel(LegacyDragCancelReason::PluginUnload) == LegacyDragCancelReason::PluginUnload &&
          !drag.Active(), "PluginUnload cancels drag");

    // High-frequency performance measurement: 20,000 forward + inverse translations.
    const auto t0 = std::chrono::steady_clock::now();
    LegacyResolvedForward pf{};
    LegacyResolvedInverse pi{};
    constexpr int kIterations = 20000;
    for (int i = 0; i < kIterations; ++i) {
        const double x = 100.0 + (i % 8) * 13.0 + 6.0;
        const double y = 161.0 + (i % 10) * 14.0 + 7.0;
        if (ResolveLegacyCoordForward(bundle, ref, x, y, pf) != LegacyCoordStatus::Ok)
            throw std::runtime_error("perf forward failed");
        if (ResolveLegacyCoordInverse(bundle, ref, pf.clientPx, pi) != LegacyCoordStatus::Ok)
            throw std::runtime_error("perf inverse failed");
    }
    const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - t0).count();
    const double usPerPair = double(elapsedUs) / double(kIterations);
    Check(host.activeSnapshots == 0, "zero leaked snapshots after 20,000 iterations");
    std::cout << "PERF: " << kIterations << " forward+inverse pairs in "
              << elapsedUs << " us (" << usPerPair << " us/pair)\n";
}

void TestTranslateLivePointerStateToClassic() {
    MockHost host;
    const auto g = host.GeometryApi();
    const auto t = host.TimelineApi();
    const auto c = host.CurveApi();
    const auto cg = host.CanvasGeometryApi();
    const ClassicMmdLayoutRef ref{};

    // L3 Shell embedded viewport: (80, 60, 560, 380); center (320, 220) -> classic vp center (766, 280).
    const RECT shellVp{80, 60, 560, 380};
    const auto shellBundle = host.Bundle(g, t, c, &cg, shellVp, true);
    MmsUiPointerStateV1 ptr{{sizeof(MmsUiPointerStateV1), 1, 0}, 320, 220, 80, 60};
    Check(TranslateLivePointerStateToClassic(shellBundle, ref, ptr),
          "TranslateLivePointerStateToClassic translated L3 shell viewport pair");
    Check(std::abs(ptr.xPx - 766) <= 1 && std::abs(ptr.yPx - 280) <= 1,
          "L3 shell center inverse-mapped to classic viewport center");
    Check(ptr.previousXPx == 251 && ptr.previousYPx == 0,
          "L3 shell top-left inverse-mapped to classic viewport origin (251, 0)");

    // Out-of-region coordinates preserved untouched.
    MmsUiPointerStateV1 outside{{sizeof(MmsUiPointerStateV1), 1, 0}, -15, -25, 20, 160};
    Check(!TranslateLivePointerStateToClassic(shellBundle, ref, outside),
          "outside-region pointer returns false");
    Check(outside.xPx == -15 && outside.yPx == -25 &&
          outside.previousXPx == 20 && outside.previousYPx == 160,
          "outside-region pointer preserved untouched");

    // 200% DPI scrolled timeline grid + 150% DPI L2 replacement curve handle pointer translation.
    host.firstFrame = 50;
    host.elements["mms.catalog.main.hotspot.timeline.grid"].dpi = 192;
    host.elements["mms.catalog.main.hotspot.timeline.grid"].originPx = {192.0, 322.0};
    auto& curveEl = host.elements["mms.catalog.main.hotspot.curve.plot"];
    curveEl.dpi = 144;
    curveEl.originPx = {900.0, 120.0};
    curveEl.widthDip = 256.0; curveEl.heightDip = 256.0;
    host.replacementCurveActive = true;
    host.replacementParts[0] = {MMS_UI_CURVE_FIRST, 0, {48.0, 208.0}, 40.0, 200.0, 56.0, 216.0};
    host.replacementParts[1] = {MMS_UI_CURVE_SECOND, 0, {210.0, 44.0}, 202.0, 36.0, 218.0, 52.0};
    ClassicMmdLayoutRef dpiRef{};
    dpiRef.firstFrame = 50;
    const auto dpiBundle = host.Bundle(g, t, c, &cg, shellVp, true);
    // Current pointer at L2 replacement curve handle FIRST (900 + 48*1.5 = 972, 120 + 208*1.5 = 432);
    // Previous pointer at 200% DPI grid cell (col 2, row 1) -> localDip (4 + 2*13 + 6.5 = 36.5, 14 + 7 = 21) -> clientPx (265, 364).
    MmsUiPointerStateV1 dpiPtr{{sizeof(MmsUiPointerStateV1), 1, 0}, 972, 432, 265, 364};
    Check(TranslateLivePointerStateToClassic(dpiBundle, dpiRef, dpiPtr),
          "TranslateLivePointerStateToClassic translated L2 curve + 200% DPI timeline grid");
    Check(std::abs(dpiPtr.xPx - 28) <= 1 && std::abs(dpiPtr.yPx - (720 - 8 - 20)) <= 1,
          "L2 replacement curve handle inverse-mapped to classic (28, 692)");
    Check(dpiPtr.previousXPx >= 126 && dpiPtr.previousXPx < 139 &&
          dpiPtr.previousYPx >= 175 && dpiPtr.previousYPx < 189,
          "200% DPI grid cell inverse-mapped to classic col 2 row 1");
    Check(host.activeSnapshots == 0, "zero leaked snapshots after pointer state translation");
}

} // namespace

int main() {
    try {
        TestDefaultAndSeparators();
        TestDpiNegativeScreenAndScroll();
        TestL2ReplacementCanvasAndL3ShellViewport();
        TestDiagnosticsAndTypedWrites();
        TestDragCaptureLifecycleAndPerf();
        TestTranslateLivePointerStateToClassic();
        std::cout << "PASS " << gChecks << " legacy_ui_coord_forward checks\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
