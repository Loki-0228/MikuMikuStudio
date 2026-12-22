#pragma once
#include "mikumikustudio/animation_curve.hpp"
#include <algorithm>
#include <cmath>

namespace mikumikustudio::camera_distance {
// Shared by the batch authoring service and local handle edits. Only the
// portions sampled with orthographic projection require an invertible distance.
inline bool ValidOrthoDistances(double minimum, double maximum) noexcept {
    const float nearest = float(minimum > 0 ? minimum : maximum);
    return (minimum > 0 || maximum < 0) && nearest != 0 && std::isfinite(-2.f / nearest);
}

inline bool SafeDistanceHull(const animation_curve::Key& l, const animation_curve::Key& r) noexcept {
    const double span = double(r.frame) - l.frame;
    const double a = l.value + l.outSlope * l.outWeight * span;
    const double b = r.value - r.inSlope * r.inWeight * span;
    return ValidOrthoDistances((std::min)({l.value, a, b, r.value}), (std::max)({l.value, a, b, r.value}));
}

inline bool ValidOrthoDistanceSegment(const animation_curve::Key& l, const animation_curve::Key& r, int from, int to) noexcept {
    using animation_curve::Interpolation;
    if (r.interpolation == Interpolation::Step) return ValidOrthoDistances(l.value, l.value);
    const double span = double(r.frame) - l.frame;
    double a = (double(from) - l.frame) / span, b = (double(to) - l.frame) / span;
    if (r.interpolation == Interpolation::Linear) {
        a = l.value + a * (r.value - l.value); b = l.value + b * (r.value - l.value);
        return ValidOrthoDistances((std::min)(a,b), (std::max)(a,b));
    }
    const auto bezier = [](double v0, double v1, double v2, double v3, double t) {
        const double s = 1. - t;
        return v0*s*s*s + 3*v1*s*s*t + 3*v2*s*t*t + v3*t*t*t;
    };
    const auto parameter = [&](double x) {
        if (x == 0 || x == 1) return x;
        double low = 0, high = 1;
        for (unsigned step = 0; step < 48; ++step) {
            const double middle = (low + high) / 2;
            if (bezier(0, l.outWeight, 1.-r.inWeight, 1, middle) < x) low = middle;
            else high = middle;
        }
        return (low + high) / 2;
    };
    a = parameter(a); b = parameter(b);
    const double v0 = l.value, v1 = v0 + l.outSlope*l.outWeight*span;
    const double v3 = r.value, v2 = v3 - r.inSlope*r.inWeight*span;
    const double first = bezier(v0,v1,v2,v3,a), last = bezier(v0,v1,v2,v3,b);
    double minimum = (std::min)(first,last), maximum = (std::max)(first,last);
    const auto include = [&](double t) {
        if (a < t && t < b) {
            const double extent = bezier(v0,v1,v2,v3,t);
            minimum = (std::min)(extent,minimum); maximum = (std::max)(extent,maximum);
        }
    };
    // The cubic's derivative roots cover zero crossings that would be
    // missed by checking only the submitted keys.
    const double p = v3 - 3*v2 + 3*v1 - v0, q = 2*(v2 - 2*v1 + v0), s = v1 - v0;
    if (p == 0) {
        if (q != 0) include(-s/q);
    } else if (const double discriminant = q*q - 4*p*s; discriminant >= 0) {
        const double root = -0.5*(q + std::copysign(std::sqrt(discriminant),q));
        if (root == 0) include(-q/(2*p));
        else { include(root/p); include(s/root); }
    }
    return ValidOrthoDistances(minimum,maximum);
}
}
