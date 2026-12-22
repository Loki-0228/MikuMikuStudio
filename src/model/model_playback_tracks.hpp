#pragma once
#include "mikumikustudio/playback_timing.hpp"

namespace mikumikustudio {
// Reports transitions in the playback cursors and active bytes while walking
// the keys. Only the owning app decides whether to publish a new snapshot.
bool AdvanceModelPlaybackTracks(unsigned char* model, double seconds, int physicsMode,
                                bool visualOnly, playback_timing::VisualBridgeWindow bridge);
}
