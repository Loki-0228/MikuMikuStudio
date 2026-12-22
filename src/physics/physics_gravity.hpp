#pragma once
#include "mikumikustudio/global_key_layout.hpp"
#include <cmath>

class btDiscreteDynamicsWorld;
namespace mikumikustudio {
class MMDApp;
namespace playback_timing { struct PhysicsClock; }
namespace physics_gravity {
mdl::GravityKey Current(MMDApp& app);
void Step(btDiscreteDynamicsWorld& world, const mdl::GravityKey& input,
          float& timer, float seconds, playback_timing::PhysicsClock* clock);

inline mdl::GravityKey Between(const mdl::GravityKey& previous, const mdl::GravityKey& next,
                               double frame) {
    if (frame <= previous.frame || next.frame <= previous.frame) return previous;
    if (frame >= next.frame) return next;
    const double fraction = (frame - previous.frame) / (next.frame - previous.frame);
    auto sample = previous;
    sample.noise = static_cast<int>(previous.noise + std::trunc((double(next.noise) - previous.noise) * fraction));
    sample.acceleration = float(previous.acceleration + (next.acceleration - previous.acceleration) * fraction);
    for (int axis = 0; axis < 3; ++axis)
        sample.direction[axis] = float(previous.direction[axis] +
            (next.direction[axis] - previous.direction[axis]) * fraction);
    return sample;
}
}
}
