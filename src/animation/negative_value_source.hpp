#pragma once
#include <cstdint>
#include <memory>

namespace mikumikustudio::negative_frames {
namespace authoring { class Curves; }
// Host-private token for an incoming negative interval. Never keep a pointer
// into signed storage while a gesture or plugin callback is active.
struct ValueSource {
    std::uint64_t generation = 0;
    unsigned slot = UINT32_MAX, axis = 0;
    int bone = -1, first = 0, last = 0;
    bool selected = false;
    int pointFirst = 0, pointLast = 0;
    // A detached immutable author can outlive its registration. Distance
    // previews use its hidden projection switches and exact facing slope.
    std::shared_ptr<const authoring::Curves> complete;
    double outSlope = 0, inSlope = 0;
    bool orthographic = false;
    bool operator==(const ValueSource& x) const noexcept {
        return generation == x.generation && slot == x.slot && axis == x.axis && bone == x.bone &&
               first == x.first && last == x.last && selected == x.selected &&
               pointFirst == x.pointFirst && pointLast == x.pointLast && complete == x.complete &&
               orthographic == x.orthographic;
    }
};
}
