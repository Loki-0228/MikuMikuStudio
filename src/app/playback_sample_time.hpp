#pragma once

#include "mikumikustudio/playback_timing.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>

namespace mikumikustudio {
class MMDApp;

namespace playback_timing {
bool SampleRecordingFrame(MMDApp& app, int outputIndex);

// Carry small overruns as time, not whole skipped displays. An ordinary
// fixed pass pays them down with its unused wall-clock budget.
inline double NextBudgetDebt(double debt, double spent, double budget) noexcept {
    if (spent < budget) return (std::max)(0.0, debt - (budget - spent));
    if (spent <= budget + kPhysicsBudgetOverrunGraceSeconds) return debt;
    return (std::min)(kMaxPhysicsBudgetDebtSeconds, debt + (spent - budget));
}

// Return true when accumulated physics debt should drop due steps.
// When rendering is deferred due to a busy GPU (e.g. DXFX12 re-render),
// keep stepping physics instead of dropping steps for render stalls.
inline bool ShouldSkipForDebt(const PhysicsClock& clock, double catchUpBudget,
                              bool renderDeferred = false) noexcept {
    if (renderDeferred) return false;
    return clock.budgetDebtSeconds >= catchUpBudget;
}

// Reuse the clock readings at the end of a fixed step for both the
// scheduling decision and diagnostics. All fields are in seconds.
struct StepForecast {
    double last = 0, average = 0, remaining = 0;

    double Next() const noexcept { return (std::max)(last, average); }
    bool Stop() const noexcept { return remaining <= 0.0 || remaining < Next(); }
};

// A late wake can put the scheduled sample behind the entry wall clock.
// On a predictive stop, keep the planned skip count only while the next
// fixed tick is still in the future and the displayed time is in budget.
inline double DropSampleTarget(const PhysicsClock& clock, StepForecast stop,
                               double rate, std::uint64_t planned, double target,
                               double entryWall, double live, double maxAdvance) noexcept {
    if (!(stop.remaining > 0 && stop.Stop()) || clock.budgetDebtSeconds > 0 || live <= target)
        return live;
    const double epsilon = 4 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(live));
    const auto last = clock.step + planned;
    const double endpoint = clock.origin + double(last) / rate;
    if (endpoint >= live - epsilon || clock.origin + double(last + 1) / rate <= live + epsilon)
        return live;
    if (live - target <= maxAdvance + epsilon) return target;
    // Never present the re-anchored endpoint as a freshly solved pose.
    if (entryWall > target && entryWall < endpoint - epsilon && live - entryWall <= maxAdvance + epsilon)
        return entryWall;
    return live;
}

// The integer deadline and its fractional carry describe one instant. A
// worker completion or a busy retry must not advance just the fraction.
struct FrameSchedule {
    std::uint64_t dueUs = 0, retryUs = 0;
    double fractionUs = 0;

    void Complete(std::uint64_t tickUs, std::uint64_t completedUs, double periodUs,
                  bool finishingPlayback, bool busy) noexcept {
        if (finishingPlayback && completedUs < dueUs) return;
        retryUs = busy ? completedUs + 1000 : 0;
        // Presenting a held sample does not consume the regular evaluation,
        // even when Present returns after the deadline.
        if (finishingPlayback) return;
        const auto period = (std::max)(1000.0, periodUs);
        const bool onTime = tickUs >= dueUs && double(tickUs - dueUs) < period;
        const double delta = period + (onTime ? fractionUs : 0.0);
        const auto whole = static_cast<std::uint64_t>(delta);
        const auto next = (onTime ? dueUs : tickUs) + whole;
        if (completedUs >= next) {
            // Admit the next sample immediately, without a catch-up burst.
            dueUs = completedUs;
            fractionUs = 0;
        } else if (!busy) {
            dueUs = next;
            fractionUs = delta - double(whole);
        }
    }
};

// Recover the planned sample directly from this tick, never by accumulating
// frame deltas. A late wake may cross a physics endpoint even if the previous
// and next deadlines are exactly one simulation period apart.
inline double ScheduledElapsedSeconds(std::uint64_t elapsedMs, std::uint64_t tickUs,
                                      std::uint64_t dueUs, double fractionUs, double periodUs) noexcept {
    const double wall = double(elapsedMs) * .001;
    if (!tickUs || !dueUs || tickUs < dueUs || elapsedMs > tickUs / 1000 ||
        dueUs / 1000 < tickUs / 1000 - elapsedMs || double(tickUs - dueUs) >= periodUs)
        return wall;
    // The scheduler carries the sub-microsecond remainder across ticks.
    // Never predict a future sample or hide a pause behind a stale deadline.
    const auto lateUs = (std::max)(0.0, double(tickUs - dueUs) - fractionUs);
    const auto boundUs = (std::min)(4000.0, periodUs * .5);
    return (double(elapsedMs) * 1000.0 + double(tickUs % 1000) - (std::min)(lateUs, boundUs)) / 1.e6;
}
}

namespace updates {
double PlaybackElapsedSeconds(const MMDApp* app, std::uint64_t nowMs, std::uint64_t elapsedMs) noexcept;
}
}
