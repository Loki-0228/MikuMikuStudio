#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace mikumikustudio {
class MmeEffectClock {
public:
    using Clock = std::chrono::steady_clock;
    using Snapshot = std::array<float, 4>;

    const Snapshot& Update(Clock::time_point now, float timeline, bool editing, bool repeatSample = false) noexcept {
        if (initialized_ && repeatSample) return values_;

        const float wallDelta = std::chrono::duration<float>(now - previous_).count();
        const float timelineDelta = initialized_ ? timeline - values_[2] : 0.f;
        if (!initialized_ || (editing && !wasEditing_)) editStart_ = now;
        const auto time = editing ? std::chrono::duration<float>(now - editStart_).count() : timeline;
        const auto delta = !initialized_ ? 1.f / 30.f : editing || wasEditing_ ? wallDelta : timelineDelta;
        values_ = {time, delta, timeline, timelineDelta};
        previous_ = now;
        wasEditing_ = editing;
        initialized_ = true;
        return values_;
    }

    const Snapshot& Values() const noexcept { return values_; }

    void BeginFrame() noexcept { sampledFrame_ = false; }

    const Snapshot& SampleFrame(Clock::time_point now, float timeline, bool editing) noexcept {
        // A DX12 failure can retry the same scene on DX9. Keep that frame's delta.
        if (sampledFrame_) return values_;
        sampledFrame_ = true;
        return Update(now, timeline, editing);
    }

private:
    Clock::time_point previous_{}, editStart_{};
    Snapshot values_{};
    bool initialized_ = false, wasEditing_ = false, sampledFrame_ = false;
};

inline MmeEffectClock& HostMmeEffectClock() noexcept {
    static thread_local MmeEffectClock clock;
    return clock;
}

class MmeOutputEffectClock {
public:
    const MmeEffectClock::Snapshot& Sample(MmeEffectClock::Clock::time_point now, float timeline,
                                           std::int32_t outputFrame) noexcept {
        // BeginScene carries the last editor or playback sample into the first output frame.
        // All sub-samples and backend retries for that output share the same four values.
        if (!previousOutput_ || *previousOutput_ != outputFrame) {
            values_ = HostMmeEffectClock().Update(now, timeline, false);
            previousOutput_ = outputFrame;
        }
        return values_;
    }

    const MmeEffectClock::Snapshot& Values() const noexcept { return values_; }

private:
    MmeEffectClock::Snapshot values_{};
    std::optional<std::int32_t> previousOutput_;
};

inline MmeOutputEffectClock& HostMmeOutputEffectClock() noexcept {
    static thread_local MmeOutputEffectClock clock;
    return clock;
}
}
