#pragma once
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/playback_timing.hpp"

namespace mikumikustudio::playback_timing {

// One tick is 1 / (30 * outputFps) seconds. An authored frame and an
// output sample are both whole numbers of ticks, even at 24 or 59 FPS.
// Callers validate the signed frame range, FPS (1..120) and playback settings.
struct OutputTime {
    std::int64_t ticks;
    int fps;

    static constexpr OutputTime AtFrame(int frame, int fps) noexcept {
        return {std::int64_t(frame) * fps, fps};
    }
    constexpr void Advance() noexcept { ticks += kTimelineFps; }
    constexpr double Seconds() const noexcept { return double(ticks) / (kTimelineFps * fps); }
    constexpr double AuthoredFrame() const noexcept { return double(ticks) / fps; }
    constexpr int FloorFrame() const noexcept { return int(ticks / fps - (ticks % fps < 0)); }

    struct PhysicsPosition {
        std::int64_t step;
        bool onStep;
        float fraction;
    };
    // Display needs the upper endpoint. The CPU model visitor requests
    // the nearest tick instead, with ties away from zero as in std::round.
    constexpr PhysicsPosition Physics(int playbackFps, int physicsHz, bool nearest) const noexcept {
        const auto divisor = std::int64_t(fps) * playbackFps;
        // Divide first so even the last supported frame at INT_MAX Hz fits.
        const auto remainder = (ticks % divisor) * physicsHz;
        const auto fraction = remainder % divisor;
        const auto step = (ticks / divisor) * physicsHz + remainder / divisor;
        const int adjustment = nearest
            ? (2 * fraction >= divisor) - (2 * fraction <= -divisor)
            : (fraction > 0);
        return {step + adjustment, fraction == 0,
            float(double(fraction < 0 ? fraction + divisor : fraction) / double(divisor))};
    }
};

// Pre-roll spans authored frames at playbackFps. Each recorded image then
// advances by 1/fps seconds, even when playback is sped up or slowed down.
inline OutputTime::PhysicsPosition RecordingPosition(std::int64_t prerollFrames, int index, float fps,
                                                     int playbackFps, int physicsHz) noexcept {
    constexpr OutputTime::PhysicsPosition invalid{-1, false, 0.f};
    if (prerollFrames < 0 || prerollFrames > 2LL * frame_limits::maximum || index < 0 ||
        !(fps >= .001f && fps <= 240.f) || playbackFps < kMinPlaybackFps ||
        playbackFps > kMaxPlaybackFps || physicsHz <= 0) return invalid;

    // Use the exact rate stored in the recording settings. For binary32
    // the numerator has at most 24 bits and the shift is at most 33.
    int numerator = int(fps), shift = 0;
    if (fps != float(numerator)) {
        int exponent = 0;
        const auto mantissa = std::frexp(fps, &exponent);
        constexpr int digits = std::numeric_limits<float>::digits;
        numerator = int(std::ldexp(mantissa, digits));
        shift = digits - exponent;
    }
    // Split whole seconds before multiplying by the simulation rate. The
    // remaining numerator fits in 64 bits even across the full signed timeline.
    const auto elapsed = std::uint64_t(index) << shift;
    const auto seconds = elapsed / numerator;
    const auto remainder = std::int64_t(elapsed % numerator);
    const OutputTime time{prerollFrames * numerator + remainder * playbackFps, numerator};
    auto position = time.Physics(playbackFps, physicsHz, false);
    constexpr auto limit = (std::numeric_limits<std::int64_t>::max)();
    if (seconds > std::uint64_t((limit - position.step) / physicsHz)) return invalid;
    position.step += std::int64_t(seconds) * physicsHz;
    return position;
}

} // namespace mikumikustudio::playback_timing
