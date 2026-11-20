#pragma once

#include <algorithm>
#include <cmath>

namespace mikumikustudio::physics_preview {

// Preview may discard elapsed time under load; offline sampling must never use
// this policy. Keep fixed solver ticks and preserve the authored parameters.
class Budget {
public:
    static constexpr int kMaxSteps = 16;
    static constexpr double kSeconds = .008;

    struct Plan {
        double rate;
        float seconds;
        int maxSteps;
    };

    void Reset() noexcept { *this = {}; }

    Plan Begin(int requestedRate, float elapsed) noexcept {
        if (requestedRate != requestedRate_) {
            Reset();
            requestedRate_ = requestedRate;
        }
        const double seconds = std::isfinite(elapsed) ? std::clamp(double(elapsed), 0.0, .1) : 0.0;
        // Start with one tick until this world's solver cost has been measured.
        const int capacity = stepSeconds_ > 0
            ? int(std::clamp(std::floor(kSeconds / stepSeconds_), 1.0, double(kMaxSteps))) : 1;
        const double minimum = (std::min)(60, requestedRate);
        const double target = std::clamp(capacity / (std::max)(seconds, 1.0 / 240),
                                         minimum, double(requestedRate));
        if (rate_ == 0 || target < rate_ || (unmeasured_ && stepSeconds_ > 0)) {
            rate_ = target;
            recoveryFrames_ = 0;
        } else if (target > rate_) {
            // Recover gradually after sustained headroom, avoiding rate chatter.
            if (++recoveryFrames_ >= 30) {
                rate_ = (std::min)(target, rate_ * 1.25);
                recoveryFrames_ = 0;
            }
        } else {
            recoveryFrames_ = 0;
        }
        if (stepSeconds_ > 0) unmeasured_ = false;
        return {rate_, float(seconds), capacity};
    }

    void Observe(double elapsed, int steps) noexcept {
        if (steps <= 0 || !std::isfinite(elapsed) || elapsed <= 0) return;
        const double sample = elapsed / steps;
        // React immediately to expensive ticks, but forget spikes gradually.
        stepSeconds_ = (std::max)(sample, stepSeconds_ * .9 + sample * .1);
    }

private:
    int requestedRate_ = 0;
    int recoveryFrames_ = 0;
    double rate_ = 0;
    double stepSeconds_ = 0;
    bool unmeasured_ = true;
};

}  // namespace mikumikustudio::physics_preview
