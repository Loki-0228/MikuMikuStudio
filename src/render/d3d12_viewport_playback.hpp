#pragma once
#include "mikumikustudio/mmd_app.hpp"

namespace mikumikustudio {

struct ViewportPlaybackSample {
    MMDApp* app = nullptr;
    std::uint64_t scene = 0, revision = 0, physicsStep = 0;
    std::uint32_t anchorLow = 0, anchorHigh = 0;
    int frame = 0;
    double seconds = 0;

    static bool CanHold(MMDApp& current) {
        return current.PlaybackActive() && !current.FrameStepPlayback() && !current.RecordingWindow() &&
            !current.state.depthDeviceEnabled && !current.state.timelineAdvanceRequested &&
            !current.state.timelineAdvanceDue && current.PlaybackPhysicsClock().visualSampleReady;
    }

    static ViewportPlaybackSample Capture(MMDApp& current) {
        return {&current, current.SceneGeneration(), current.SceneRevision(), current.PlaybackPhysicsClock().step,
                current.PlaybackClockAnchorLow(), current.PlaybackClockAnchorHigh(), current.CurrentFrame(),
                current.PlaybackCursorSeconds()};
    }

    bool Matches(MMDApp* current) const {
        return current && app == current && CanHold(*current) && scene == current->SceneGeneration() &&
            revision == current->SceneRevision() && physicsStep == current->PlaybackPhysicsClock().step &&
            anchorLow == current->PlaybackClockAnchorLow() && anchorHigh == current->PlaybackClockAnchorHigh() &&
            frame == current->CurrentFrame() && seconds == current->PlaybackCursorSeconds();
    }
};

}  // namespace mikumikustudio
