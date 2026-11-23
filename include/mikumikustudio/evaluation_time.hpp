#pragma once
#include "mikumikustudio/frame_limits.hpp"
#include <cmath>
#include <cstdint>
#include <numeric>

namespace mikumikustudio {
// A validated sample time. Old entry points construct only nonnegative time.
// Use the exact integer key boundary for discrete tracks.
class EvaluationTime final {
    double frame_ = 0;
    std::int32_t discrete_ = 0;
public:
    EvaluationTime() = default; // frame zero
    double Frame() const noexcept { return frame_; }
    std::uint32_t DiscreteFrame() const noexcept { return static_cast<std::uint32_t>(discrete_); }
    std::int32_t SignedDiscreteFrame() const noexcept { return discrete_; }
    static bool FromFrame(double frame, EvaluationTime& out) noexcept {
        if (!std::isfinite(frame) || frame < 0 || frame > frame_limits::maximum) return false;
        EvaluationTime value;
        value.frame_ = frame;
        value.discrete_ = static_cast<std::int32_t>(frame);
        out = value;
        return true;
    }
    // Seconds at the native 30 fps rate. Integer long division avoids overflow
    // in numerator*30 and preserves the exact side of every registered key.
    // Rejected inputs leave out unchanged, including fractions above maximum.
    static bool FromSeconds(std::int64_t numerator, std::uint64_t denominator,
                            EvaluationTime& out) noexcept {
        return numerator >= 0 && FromSignedSeconds(numerator, denominator, out);
    }
    static bool FromSignedSeconds(std::int64_t numerator, std::uint64_t denominator,
                                  EvaluationTime& out) noexcept {
        if (!denominator) return false;
        const bool negative = numerator < 0;
        const auto n = negative ? std::uint64_t(0) - std::uint64_t(numerator) : std::uint64_t(numerator);
        const auto whole = n / denominator;
        const auto remainder = n % denominator;
        constexpr auto maximum = static_cast<std::uint64_t>(frame_limits::maximum);
        if (whole > maximum / 30) return false;
        std::uint64_t discrete = whole * 30, carried = 0;
        for (unsigned i = 0; i < 30; ++i) {
            if (remainder >= denominator - carried) {
                carried -= denominator - remainder;
                ++discrete;
            } else carried += remainder;
        }
        if (discrete > maximum || (discrete == maximum && carried)) return false;
        EvaluationTime value;
        value.discrete_ = static_cast<std::int32_t>(discrete);
        const auto divisor = std::gcd(carried, denominator);
        value.frame_ = static_cast<double>(discrete) +
            static_cast<double>(carried / divisor) / static_cast<double>(denominator / divisor);
        if (negative) {
            value.discrete_ = -value.discrete_ - static_cast<std::int32_t>(carried != 0);
            value.frame_ = -value.frame_;
            if (carried) {
                // Negative authored tracks use the same continuous sampler
                // as playback. Keep rounded fractional time strictly on the
                // correct side of both neighboring keys.
                const double floor = value.discrete_;
                if (value.frame_ <= floor) value.frame_ = std::nextafter(floor, floor + 1);
                if (value.frame_ >= floor + 1) value.frame_ = std::nextafter(floor + 1, floor);
            }
        }
        out = value;
        return true;
    }
};
}
