#pragma once
#include <Windows.h>
#include <mms/ui_catalog.h>
#include <mms/ui_geometry.h>
#include <mms/ui_pointer.h>
#include <mms/ui_timeline.h>
#include <mms/ui_curve.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mikumikustudio::interpolation_ui { struct Mapping; }
namespace mikumikustudio::plugins {
class UiRegistry;
struct UiClient;
// Internal route for a mounted plugin surface. Its instance is the view's
// lifetime, independent of the generation in the public target reference.
struct PanelInputTarget {
    std::string id;
    HWND root = nullptr, host = nullptr;
    std::uint64_t instance = 0;
};
// Interior dividers in increasing client pixels. The outer edges come
// from the region itself, including clipped first and last cells.
struct HostTimelinePart {
    std::uint32_t part = 0;
    std::int32_t rightPx = 0, bottomPx = 0;
    std::vector<std::int32_t> columns, rows;
};
// Synchronous read of published track identity and scroll. No UI re-entry.
using HostTimelineSource = std::function<MmsResult(MmsUiTimelineViewV1&, MmsUiTimelineCellV1*)>;
struct HostCurveClip {
    std::int32_t rightPx, bottomPx;
    bool operator==(const HostCurveClip& b) const noexcept {
        return rightPx == b.rightPx && bottomPx == b.bottomPx;
    }
};
using HostCurveSource = std::function<MmsResult(interpolation_ui::Mapping&)>;
using HostCurveRateSource = std::function<MmsResult(MmsUiCurveRateStateV1&)>;
using HostPointerSource = std::function<MmsResult(MmsUiPointerStateV1&)>;
using HostViewportLockSink = std::function<void(bool locked)>;
// Trusted adapter-owned metadata. IDs of new observations use mms.catalog.*.
// reuseElement aliases an existing non-observation element; it never creates
// another handle or changes that element's registration description.
struct HostUiCatalogEntry {
    std::string id, parentId, label, commandId, propertyId;
    MmsHandle reuseElement = 0;
    std::uint64_t instance = 0;
    MmsUiDirtyRectV1 bounds{};
    std::uint32_t kind = MMS_UI_GROUP, role = MMS_UI_CATALOG_ROLE_UNKNOWN;
    std::uint32_t scope = 0, knownFields = 0, state = 0, ordinal = 0;
    bool localSpaceOnly = false;
    bool pixelBounds = false;
    std::int32_t leftPx = 0, topPx = 0, rightPx = 0, bottomPx = 0;
    // Only explicitly offered main-client regions take part in input routing.
    bool pointerInput = false;
    bool paintLayer = false;
    std::shared_ptr<const HostTimelinePart> timeline;
    std::optional<HostCurveClip> curve;
};
struct HostUiCatalogPublication {
    std::vector<HostUiCatalogEntry> entries;
    std::uint32_t availableScopes = 0, coverageFlags = MMS_UI_CATALOG_INCOMPLETE_NATIVE;
    std::uint32_t coordinateDpi = 96;
};
class UiCatalog {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    MmsResult PresentationGeometry(const MmsUiTargetRefV1&, std::uint64_t, MmsUiGeometrySnapshotV1&, bool paint,
                                   HostCurveClip* = nullptr) const;
public:
    explicit UiCatalog(UiRegistry&);
    ~UiCatalog();
    MmsUiCatalogApiV1 Api(UiClient&);
    MmsUiGeometryApiV1 GeometryApi(UiClient&);
    void SetPointerSource(HostPointerSource);
    void SetViewportLockSink(HostViewportLockSink);
    MmsUiPointerApiV1 PointerApi(UiClient&);
    void SetTimelineSource(HostTimelineSource);
    MmsUiTimelineApiV1 TimelineApi(UiClient&);
    bool TimelineCurrent(UiClient&, const MmsUiTimelineViewV1&) const noexcept;
    void SetCurveSource(HostCurveSource);
    void SetCurveRateSource(HostCurveRateSource);
    MmsResult ReadCurveRateState(UiClient&, MmsUiCurveRateStateV1*) const;
    MmsUiCurveApiV1 CurveApi(UiClient&);
    bool CurveCurrent(UiClient&, const MmsUiCurveViewV1&) const noexcept;
    MmsResult ReadCurve(UiClient&, const MmsUiTargetRefV1*, std::uint64_t, MmsUiGeometrySnapshotV1&,
                        HostCurveClip&, bool& enabled, interpolation_ui::Mapping&) const;
    MmsResult InputGeometry(const MmsUiTargetRefV1&, std::uint64_t revision, MmsUiGeometrySnapshotV1&) const;
    MmsResult PanelInputGeometry(UiClient&, const MmsUiTargetRefV1&, std::uint64_t revision,
                                 MmsUiGeometrySnapshotV1&, PanelInputTarget& cached) const;
    MmsResult PaintGeometry(const MmsUiTargetRefV1&, std::uint64_t revision, MmsUiGeometrySnapshotV1&,
                            HostCurveClip* = nullptr) const;
    MmsResult ReservePresentationHandle(MmsHandle&) noexcept;
    void InvalidateEditorGeometry() noexcept;
    // No Win32 queries/providers/Changed/SyncTopology. Validate and prepare
    // whole registry+metadata candidates, then swap in one no-fail publication.
    MmsResult Publish(const HostUiCatalogPublication&) noexcept;
    // Called before native instance destruction. No allocation or callbacks.
    void RetireInstance(std::uint64_t) noexcept;
    void Suspend() noexcept;
    bool HasLeases(const UiClient&) const noexcept;
};
}
