#pragma once

#include "playback_physics_samples.hpp"
#include "mikumikustudio/output_time.hpp"
#include "mikumikustudio/ported_funcs.hpp"

namespace mikumikustudio::playback_timing {

// Geometry, video and image export share one rule. Solve every fixed tick,
// retain only the bracket needed for this output, and never charge debt.
inline bool SampleFixedOutput(MMDApp& app, PhysicsSamples& samples, double rate,
                              OutputTime::PhysicsPosition position, double target, bool nearest = false) {
    auto& clock = app.PlaybackPhysicsClock();
    if (position.step < 0 || clock.step > std::uint64_t(position.step) || !samples.RestoreSimulation(app))
        return false;
    while (clock.step < std::uint64_t(position.step)) {
        const bool finalStep = clock.step + 1 == std::uint64_t(position.step);
        if (finalStep) samples.Checkpoint(app, clock.Completed(rate));
        app.PlaybackCursorSeconds() = clock.Next(rate);
        ++clock.step;
        AdvancePlaybackPhysicsTracks(&app);
        StepPlaybackPhysics(&app, 0, 1.f / rate);
        if (finalStep) samples.Complete(app, clock.Completed(rate));
    }
    if (position.onStep || nearest) return samples.Apply(app, clock.Completed(rate));
    return samples.Apply(app, target, position.fraction);
}

} // namespace mikumikustudio::playback_timing
