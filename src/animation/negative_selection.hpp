#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <mms/timeline.h>
#include <cstdint>

namespace mikumikustudio {
class MMDApp;
namespace negative_frames {
// Private, synchronous host access to committed marks in storage order.
// Display, IK and parent rows at one frame each have their own mark under
// the same DISPLAY identity. No dependence on visible rows or drag offsets.
using TimelineSelectionVisitor = MmsResult (*)(void*, std::uint32_t kind,
    std::uint32_t ownerSlot, std::uint32_t index, std::int32_t frame, bool& mark);

// UI thread only. Collect marks without modifying them. Discard all on any
// failure. The caller may publish changes only after validating both signs,
// outside a drag, on the same stack and without allocation or reentry.
// References never cross a message dispatch, plugin call or storage edit.
MmsResult VisitTimelineSelection(MMDApp&, void* context, TimelineSelectionVisitor) noexcept;
// Select one active family, including off-screen and collapsed tracks.
void SelectTimelineFamily(MMDApp&, std::uint32_t kind) noexcept;
// A null model denotes the camera. Rate covers every bone in the model,
// whereas the Value panel edits just the current bone.
bool HasSelectedInterpolationKey(const MMDApp&, const unsigned char* model, int bone = -1) noexcept;
}
}
#endif
