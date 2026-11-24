#pragma once
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/model.hpp"

namespace mikumikustudio::motion_reduction {
struct Tolerances {
    double position = 0.01;        // Model units, Euclidean distance.
    double angleDegrees = 0.25;    // Shortest orientation distance.
    double scale = 0.001;          // Absolute scale component error.
};
struct LegacySample {
    mdl::BoneKey key{};
    bone_scale::Matrix scale{};
    bone_scale::Curve scaleCurve = bone_scale::LinearCurve();
};
// Input samples are in strictly increasing frame order. Each supplied pose
// participates in verification, including the quantized VMD speed curves.
// Supply every integer frame for an integer-frame fidelity guarantee. The
// first row's incoming curves and all physics flag transitions are preserved.
// Output rows carry no pool links. The caller owns range splicing/export.
bool ReduceLegacy(const std::vector<LegacySample>& samples, const Tolerances& tolerance,
                  std::vector<LegacySample>& output, std::string& error);
// Complete authored tracks in, complete tracks out. Only keys inside the
// closed range are reduced. Euler lanes preserve unwrapped angles; quaternion
// mode uses the union of the rotation lanes and shortest-path orientation.
bool ReduceAuthored(const bone_curve::Tracks& source, bool quaternion, int first, int last,
                    const Tolerances& tolerance, bone_curve::Tracks& output, std::string& error);
}
