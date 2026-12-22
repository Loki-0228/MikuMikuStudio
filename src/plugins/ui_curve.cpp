#include "ui_registry.hpp"
#include "../window/curve_coordinates.hpp"
#include <cmath>

namespace mikumikustudio::plugins {
namespace {
using namespace interpolation_ui;

struct Plot {
    Mapping source;
    MmsUiCurveViewV1 view{};
    double scale = 1.0;
    int spanX = 0, spanY = 0, clipX = 0, clipY = 0;

    MmsUiGeometryPointV1 Local(POINT design) const noexcept {
        return {MulDiv(design.x, spanX, 127) / scale, MulDiv(design.y, spanY, 127) / scale};
    }
    static bool InRange(double n, double lo, double hi) noexcept {
        return std::isfinite(n) && n >= lo && n <= hi;
    }
    MmsResult Read(UiClient& client, const MmsUiTargetRefV1* target, uint64_t revision) {
        MmsUiGeometrySnapshotV1 g{};
        HostCurveClip clip{};
        bool enabled = false;
        if (auto r = client.registry->Catalog().ReadCurve(client, target, revision, g, clip, enabled, source)) return r;
        const auto& p = source;
        if (!p.revision || !std::isfinite(p.xMax - p.xMin) || !std::isfinite(p.yMax - p.yMin) ||
            p.xMin >= p.xMax || p.yMin >= p.yMax || (p.step && p.linear) ||
            p.channel > (p.camera ? 6u : 5u) || (p.valueMode && p.axis >= (p.camera ? 8u : 9u)) ||
            (!p.valueMode && (p.step || p.linear || p.xMin != 0 || p.xMax != 127 || p.yMin != 0 || p.yMax != 127)))
            return MMS_E_NOT_READY;
        scale = g.targetDpi / 96.0;
        const double width = std::round(g.widthDip * scale), height = std::round(g.heightDip * scale);
        if (width < 2 || height < 2 || width > INT32_MAX || height > INT32_MAX) return MMS_E_NOT_READY;
        spanX = int(width) - 1;
        spanY = int(height) - 1;
        clipX = int(clip.rightPx - g.originPx.x);
        clipY = int(clip.bottomPx - g.originPx.y);
        view = {Header<MmsUiCurveViewV1>(), g.target, g.geometryRevision, p.revision};
        view.mode = p.valueMode ? MMS_UI_CURVE_VALUE : MMS_UI_CURVE_RATE;
        view.flags = (p.step ? MMS_UI_CURVE_STEP : MMS_UI_CURVE_CONTROLS) |
            (p.Blocked(1) ? MMS_UI_CURVE_FIRST_BLOCKED : 0u) |
            (p.Blocked(2) ? MMS_UI_CURVE_SECOND_BLOCKED : 0u) |
            (p.linear ? MMS_UI_CURVE_LINEAR : 0) | (p.preview ? MMS_UI_CURVE_PREVIEW : 0) |
            (enabled && !p.step && !p.preview ? MMS_UI_CURVE_EDITABLE : 0);
        view.kind = p.camera ? MMS_TIMELINE_CAMERA : MMS_TIMELINE_BONE;
        view.ownerSlot = p.ownerSlot;
        view.channel = p.channel;
        view.axis = p.axis;
        view.boneIndex = p.boneIndex;
        view.selectedCount = p.selectedCount;
        view.xMin = p.xMin; view.xMax = p.xMax;
        view.yMin = p.yMin; view.yMax = p.yMax;
        if (!p.step) for (int i = 0; i < 2; ++i) {
            const auto& h = p.controls[i];
            // A captured value preview may extend past the frozen vertical range.
            if (!InRange(h.x, p.xMin, p.xMax) || !std::isfinite(h.y) ||
                (!p.preview && !InRange(h.y, p.yMin, p.yMax)) ||
                !InRange(h.design.x, 0, 127) || !InRange(h.design.y, -4096, 4096)) return MMS_E_NOT_READY;
            view.controls[i] = {Local(h.design), {h.x, h.y}};
        }
        return MMS_OK;
    }
    MmsResult Check(UiClient& client, const MmsUiCurveViewV1* expected) {
        if (!Valid(expected) || !expected->curveRevision) return MMS_E_ARGUMENT;
        if (auto r = Read(client, &expected->target, expected->geometryRevision)) return r;
        // This packed value has no padding or pointers. Never use a caller's
        // range or handle positions as authoritative coordinates.
        return std::memcmp(expected, &view, sizeof(view)) == 0 ? MMS_OK : MMS_E_STALE;
    }
    int Design(double dip, int span) const noexcept {
        // Invert the same rounded pixel edges used in the pointer event.
        int px = int(dip * scale);
        if (px / scale > dip) --px;
        else if ((px + 1.0) / scale <= dip) ++px;
        return MulDiv(std::clamp(px, 0, span), 127, span);
    }
    MmsResult Hit(MmsUiGeometryPointV1 local, MmsUiCurveHitV1& out) const noexcept {
        if (!std::isfinite(local.x) || !std::isfinite(local.y)) return MMS_E_ARGUMENT;
        if (local.x < 0 || local.x >= clipX / scale || local.y < 0 || local.y >= clipY / scale)
            return MMS_E_NOT_FOUND;
        const POINT d{Design(local.x, spanX), Design(local.y, spanY)};
        MmsUiCurveHitV1 hit{Header<MmsUiCurveHitV1>()};
        if (!source.step) hit.handle = HitControl(source.valueMode, d,
            source.controls[0].design, source.controls[1].design);
        if (source.valueMode) {
            hit.value.x = view.xMin + double(d.x - kMiniFirstX) / (kMiniLastX - kMiniFirstX) * (view.xMax - view.xMin);
            hit.value.y = view.yMin + double(kMiniLastY - d.y) / (kMiniLastY - kMiniFirstY) * (view.yMax - view.yMin);
            if (!std::isfinite(hit.value.x) || !std::isfinite(hit.value.y)) return MMS_E_NOT_READY;
        } else hit.value = {double(d.x), double(127 - d.y)};
        out = hit;
        return MMS_OK;
    }
    MmsResult Locate(MmsUiGeometryPointV1 value, MmsUiGeometryPointV1& out) const noexcept {
        if (!std::isfinite(value.x) || !std::isfinite(value.y)) return MMS_E_ARGUMENT;
        if (!InRange(value.x, view.xMin, view.xMax) || !InRange(value.y, view.yMin, view.yMax))
            return MMS_E_NOT_FOUND;
        POINT d = source.valueMode ? MiniPoint((value.x - view.xMin) / (view.xMax - view.xMin),
                                                value.y, view.yMin, view.yMax)
                                   : POINT{std::lround(value.x), 127 - std::lround(value.y)};
        // An absolute frame near the signed limit can lose a fraction of
        // the original weight. Use the exact painted centre for a handle.
        if (!source.step) for (const auto& h : source.controls) {
            if (h.x == value.x && h.y == value.y) { d = h.design; break; }
        }
        const auto local = Local(d);
        if (local.x < 0 || local.x >= clipX / scale || local.y < 0 || local.y >= clipY / scale)
            return MMS_E_NOT_FOUND;
        out = local;
        return MMS_OK;
    }
};

template<class F> MmsResult WithPlot(void* context, const MmsUiCurveViewV1* view, F&& operation) {
    auto* client = static_cast<UiClient*>(context);
    if (!client || !client->registry) return MMS_E_ARGUMENT;
    return Boundary([&] {
        Plot plot;
        if (auto r = plot.Check(*client, view)) return r;
        return operation(*client, plot);
    });
}
}

bool UiCatalog::CurveCurrent(UiClient& client, const MmsUiCurveViewV1& view) const noexcept {
    return WithPlot(&client, &view, [](UiClient&, const Plot& plot) {
        return (plot.view.flags & MMS_UI_CURVE_EDITABLE) ? MMS_OK : MMS_E_NOT_READY;
    }) == MMS_OK;
}

MmsUiCurveApiV1 UiCatalog::CurveApi(UiClient& client) {
    MmsUiCurveApiV1 api{Header<MmsUiCurveApiV1>(), &client};
    api.readView = [](void* context, const MmsUiTargetRefV1* target, uint64_t revision, MmsUiCurveViewV1* out) {
        auto* c = static_cast<UiClient*>(context);
        if (!c || !c->registry || !Valid(out)) return MMS_E_ARGUMENT;
        return Boundary([&] {
            Plot plot;
            if (auto r = plot.Read(*c, target, revision)) return r;
            *out = plot.view;
            return MMS_OK;
        });
    };
    api.hitTest = [](void* context, const MmsUiCurveViewV1* view,
                     const MmsUiGeometryPointV1* point, MmsUiCurveHitV1* out) {
        if (!point || !Valid(out)) return MMS_E_ARGUMENT;
        return WithPlot(context, view, [&](UiClient&, const Plot& p) { return p.Hit(*point, *out); });
    };
    api.locate = [](void* context, const MmsUiCurveViewV1* view,
                    const MmsUiGeometryPointV1* value, MmsUiGeometryPointV1* out) {
        if (!value || !out) return MMS_E_ARGUMENT;
        return WithPlot(context, view, [&](UiClient&, const Plot& p) { return p.Locate(*value, *out); });
    };
    api.bindPointer = [](void* context, const MmsUiCurveViewV1* view, MmsHandle region) {
        if (!region) return MMS_E_ARGUMENT;
        return WithPlot(context, view, [&](UiClient& c, const Plot& p) {
            if (!(p.view.flags & MMS_UI_CURVE_EDITABLE)) return MMS_E_NOT_READY;
            return c.registry->Input().BindCurve(c, p.view, region);
        });
    };
    api.readRateState = [](void* context, MmsUiCurveRateStateV1* out) {
        auto* client = static_cast<UiClient*>(context);
        if (!client || !client->registry) return MMS_E_ARGUMENT;
        return Boundary([&] { return client->registry->Catalog().ReadCurveRateState(*client, out); });
    };
    return api;
}
} // namespace mikumikustudio::plugins
