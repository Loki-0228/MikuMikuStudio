#pragma once
#include "mikumikustudio/animation_curve.hpp"
#include "mikumikustudio/model_motion_bake.hpp"
namespace mikumikustudio::model_motion_bake {
// Absolute MMS frames. The nine local channels are translation (including the
// rest offset), Euler rotation in degrees, and scale. Empty channels bake.
struct FbxBoneCurves {
    int bone = -1;
    std::array<animation_curve::Track, 9> channels;
    bool rotationZXY = false;
};
void ExportFbx(MMDApp &, const Request &, Result &, const std::function<void(int)> &tick);
}
