#pragma once
#include <cstdint>
namespace mikumikustudio {
class MMDApp;
// Counts completed editor scenes on the calling thread, excluding background
// compilation previews. An occluded swap chain can still complete a scene.
std::uint64_t CompletedEditorScenes() noexcept;
// Renders one output frame, completing only a newly started temporal history.
// Extra samples keep the same pose/time and never run the playback/physics pump.
void RenderFrameSceneForOutput(MMDApp* app);
}
