#pragma once

#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/physics_bake_settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>

namespace mikumikustudio::playback_timing {

class PhysicsSamples;

inline constexpr int kTimelineFps = 30;
inline constexpr int kMinPlaybackFps = 1;
inline constexpr int kMaxPlaybackFps = 240;

// Wall-clock seconds one FrameDriver catch-up pass may spend on physics. A
// solver slower than this leaves the remaining fixed steps to the next pass,
// which is reported to external solvers as their per-step frame budget.
inline constexpr double kPhysicsCatchUpBudgetSeconds = .008;
inline constexpr double kMaxPhysicsBudgetDebtSeconds = .1;
inline constexpr double kPhysicsBudgetOverrunGraceSeconds = .0005;

struct Settings {
    int playbackFps = kTimelineFps;
    bake::Settings physics;
    bool followPlaybackFps = false;
    bool interpolate = false;
    bool displayFollowsPlaybackFps = false;
};

inline bool Valid(const Settings& settings) {
    const auto& physics = settings.physics;
    return settings.playbackFps >= kMinPlaybackFps && settings.playbackFps <= kMaxPlaybackFps &&
        bake::ValidParameters(physics) &&
        (!settings.followPlaybackFps ||
         std::int64_t(settings.playbackFps) * physics.substeps <=
             (std::numeric_limits<int>::max)() / physics.rateMultiplier);
}

inline double Speed(const Settings& settings) noexcept {
    return double(settings.playbackFps) / kTimelineFps;
}

inline double TimelineFrame(double seconds) noexcept {
    const double frame = seconds * kTimelineFps;
    const double whole = std::round(frame);
    // A frame-to-seconds round trip can place an exact key just past its
    // boundary. Preserve fractional samples outside floating-point error.
    const double tolerance = std::numeric_limits<double>::epsilon() * std::abs(frame);
    return std::abs(frame - whole) <= tolerance ? whole : frame;
}

inline int PhysicsRate(const Settings& settings) noexcept {
    const int baseRate = settings.followPlaybackFps ? settings.playbackFps : settings.physics.baseRateHz;
    std::int64_t rate = baseRate;
    for (int factor : {settings.physics.substeps, settings.physics.rateMultiplier}) {
        if (rate < 1 || factor < 1 || rate > (std::numeric_limits<int>::max)() / factor) return 60;
        rate *= factor;
    }
    return static_cast<int>(rate);
}

// The timeline always stores 30 authored frames per second. A playback FPS
// change scales authored time, while the requested physics FPS stays per
// playback/output second. Use the same authored delta for motion and physics.
inline double SimulationRate(const Settings& settings) noexcept {
    return PhysicsRate(settings) / Speed(settings);
}

// Frames at or before a reset do not prove the legacy working pose was
// captured in the current physics run. Future frames have not been sampled.
struct VisualBridgeWindow {
    double after = 0;
    double through = 0;

    bool Contains(std::uint32_t frame) const noexcept {
        return frame > after && frame <= through;
    }
};

struct PhysicsClock {
    double origin = 0;
    std::uint64_t step = 0;
    std::uint32_t windSeed = 1;
    bool initialPosePending = true;
    double lastPresentedSeconds = std::numeric_limits<double>::quiet_NaN();
    std::shared_ptr<PhysicsSamples> samples;
    bool visualSampleReady = true;
    double stepCostSeconds = 0;
    double budgetDebtSeconds = 0;

    void Reset(double canonicalSeconds) noexcept {
        *this = {};
        origin = canonicalSeconds;
#if !MMD_ORIGINAL_PROFILE
        InvalidateVisualBridge(canonicalSeconds);
#endif
    }

    double Next(double rate) const noexcept { return origin + double(step + 1) / rate; }
    double Completed(double rate) const noexcept { return origin + double(step) / rate; }

    bool PresentationDue(double seconds) const noexcept {
        return seconds != lastPresentedSeconds;
    }

    bool Due(double target, double rate) const noexcept {
        const double tolerance = 2 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(target));
        return Next(rate) <= target + tolerance;
    }

#if !MMD_ORIGINAL_PROFILE
    void InvalidateVisualBridge(double resetSeconds) noexcept {
        lastBridgeResetSeconds_ = resetSeconds;
    }

    VisualBridgeWindow VisualBridgeSamples(double rate, bool resetPending) const noexcept {
        if (initialPosePending || resetPending || step == 0) return {};
        return {TimelineFrame(lastBridgeResetSeconds_), TimelineFrame(origin + double(step) / rate)};
    }

#endif

    int NextWindRandom() noexcept {
        windSeed = windSeed * 214013u + 2531011u;
        return (windSeed >> 16) & 32767u;
    }

#if !MMD_ORIGINAL_PROFILE
private:
    double lastBridgeResetSeconds_ = 0;
#endif
};

}  // namespace mikumikustudio::playback_timing
