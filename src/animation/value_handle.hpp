#pragma once
#include "mikumikustudio/animation_curve.hpp"

namespace mikumikustudio::animation_curve {
// Geometry shared by the native mini editor, numeric input and a detached
// bone handle edit. Preserve the exact operation order used for display.
inline std::array<double, 4> ValueControls(const Key& a, const Key& b) noexcept {
    const double span = double(b.frame) - a.frame;
    const double chord = b.value - a.value;
    const bool bezier = b.interpolation == Interpolation::Bezier;
    return {a.value, a.value + a.outWeight * (bezier ? a.outSlope * span : chord),
        b.value - b.inWeight * (bezier ? b.inSlope * span : chord), b.value};
}

// Edit one side only. The opposite interval of an aligned or automatic key
// must keep its stored slope. A linear interval keeps its facing chord.
inline bool SetValueHandle(Key& a, Key& b, bool outgoing, double frame, double value) noexcept {
    if (b.interpolation != Interpolation::Linear && b.interpolation != Interpolation::Bezier)
        return false;
    const double span = double(b.frame) - a.frame;
    double weight, slope;
    if (!FitHandle(span, outgoing ? b.inWeight : a.outWeight,
            outgoing ? frame - a.frame : b.frame - frame,
            outgoing ? value - a.value : b.value - value, weight, slope)) return false;
    if (b.interpolation == Interpolation::Linear)
        a.outSlope = b.inSlope = (b.value - a.value) / span;
    b.interpolation = Interpolation::Bezier;
    if (outgoing) {
        a.tangent = Tangent::Free;
        a.outWeight = weight;
        a.outSlope = slope;
    } else {
        b.tangent = Tangent::Free;
        b.inWeight = weight;
        b.inSlope = slope;
    }
    return true;
}
}
