#pragma once
#include "mikumikustudio/animation_curve.hpp"

namespace mikumikustudio::animation_curve::preset {
// A one-shot shape owns the two handles facing this interval. Neither the
// old weights nor selection order should affect the resulting animation.
struct Shape {
    bool flatStart, flatEnd;
    std::array<double, 4> Rate() const noexcept {
        return {42., flatStart ? 0. : 42., 85., flatEnd ? 127. : 85.};
    }
    void Apply(Track& track, std::size_t end) const {
        auto& a = track.keys[end - 1];
        auto& b = track.keys[end];
        const double slope = (b.value - a.value) / (double(b.frame) - a.frame);
        a.tangent = b.tangent = Tangent::Free;
        a.outWeight = b.inWeight = 1.0 / 3.0;
        a.outSlope = flatStart ? 0.0 : slope;
        b.inSlope = flatEnd ? 0.0 : slope;
        b.interpolation = flatStart || flatEnd ? Interpolation::Bezier : Interpolation::Linear;
    }
};
}
