#pragma once
#include <cstdint>

namespace mikumikustudio { class MMDApp; }

namespace mikumikustudio::timeline_press {
// Both nonzero values arm native movement. MMD publishes drag records only
// for a press on keys that were already selected before the gesture.
inline constexpr std::uint8_t existingSelection = 1;
inline constexpr std::uint8_t newSelection = 2;
// A UI thread has a single captured pointer. Track modifiers only after
// the first range sample so releasing a click cannot turn it into a box.
struct MarqueeInput {
    bool sampled = false, ctrl = false, shift = false;
};
inline thread_local MarqueeInput marqueeInput;
// Resolve repeated and collapsed rows during an explicit selection operation.
// An ordinary repaint must never apply the previous gesture's selection.
void ApplyRangeAndPaint(MMDApp*, bool select);
}
