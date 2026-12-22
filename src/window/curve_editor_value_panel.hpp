#pragma once

#include "mikumikustudio/animation_curve.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>

namespace mikumikustudio::curve_editor::value_panel {

struct Geometry {
    // The two interior control points, in absolute frames and channel units.
    std::array<double, 4> controls{};
    double first{}, last{}, startValue{}, endValue{}, low{}, high{};
};

inline bool Read(const animation_curve::Track& track, std::size_t end, Geometry& result) {
    using animation_curve::Interpolation;
    if (track.discrete || end == 0 || end >= track.keys.size()) return false;
    const auto& a = track.keys[end - 1];
    const auto& b = track.keys[end];
    const bool linear = b.interpolation == Interpolation::Linear;
    if (!linear && b.interpolation != Interpolation::Bezier) return false;

    Geometry g;
    g.first = a.frame;
    g.last = b.frame;
    g.startValue = a.value;
    g.endValue = b.value;
    const double span = g.last - g.first;
    if (!(span > 0) || !std::isfinite(a.value) || !std::isfinite(b.value)) return false;
    // Linear intervals can retain unused slopes from earlier edits.
    const double chord = b.value - a.value;
    g.controls = {g.first + a.outWeight * span,
                  a.value + (linear ? a.outWeight * chord : a.outSlope * a.outWeight * span),
                  g.last - b.inWeight * span,
                  b.value - (linear ? b.inWeight * chord : b.inSlope * b.inWeight * span)};
    if (!(g.first < g.controls[0] && g.controls[0] < g.controls[2] && g.controls[2] < g.last) ||
        !std::isfinite(g.controls[1]) || !std::isfinite(g.controls[3])) return false;

    const auto [lo, hi] = std::minmax({a.value, g.controls[1], g.controls[3], b.value});
    const double pad = lo == hi ? 1.0 : (hi - lo) * 0.14;
    g.low = lo - pad;
    g.high = hi + pad;
    if (!(g.high > g.low) || !std::isfinite(g.high - g.low)) return false;
    result = g;
    return true;
}

inline bool Apply(animation_curve::Track& track, std::size_t end, const std::array<double, 4>& controls) {
    using animation_curve::Interpolation;
    using animation_curve::Tangent;
    Geometry before;
    if (!Read(track, end, before)) return false;
    const auto [x1, y1, x2, y2] = controls;
    if (!(before.first < x1 && x1 < x2 && x2 < before.last) ||
        !std::isfinite(y1) || !std::isfinite(y2)) return false;
    std::string error;
    if (!animation_curve::Validate(track, error)) return false;
    if (controls == before.controls) return true;

    // Only the two facing handles can change. Validate the pair before
    // publishing either key, leaving the outside handles and intervals intact.
    animation_curve::Track pair{{track.keys[end - 1], track.keys[end]}};
    auto& a = pair.keys[0];
    auto& b = pair.keys[1];
    const double span = before.last - before.first;
    const bool linear = b.interpolation == Interpolation::Linear;
    const bool firstChanged = x1 != before.controls[0] || y1 != before.controls[1];
    const bool lastChanged = x2 != before.controls[2] || y2 != before.controls[3];
    if (linear || firstChanged) {
        if (x1 != before.controls[0]) a.outWeight = (x1 - before.first) / span;
        a.outSlope = firstChanged ? (y1 - a.value) / (a.outWeight * span) : (b.value - a.value) / span;
        a.tangent = Tangent::Free;
    }
    if (linear || lastChanged) {
        if (x2 != before.controls[2]) b.inWeight = (before.last - x2) / span;
        b.inSlope = lastChanged ? (b.value - y2) / (b.inWeight * span) : (b.value - a.value) / span;
        b.tangent = Tangent::Free;
    }
    b.interpolation = Interpolation::Bezier;
    Geometry after;
    if (!animation_curve::Validate(pair, error) || !Read(pair, 1, after)) return false;
    track.keys[end - 1] = a;
    track.keys[end] = b;
    return true;
}

} // namespace mikumikustudio::curve_editor::value_panel
