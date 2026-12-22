#pragma once
#include "mikumikustudio/core_scene.hpp"

namespace mikumikustudio::core {
// Source pose only, before morphs, IK and physics. The caller supplies a
// frame in the author range and strictly increasing VMD keys.
BoneKey SampleBoneTrack(const std::vector<BoneKey>& keys, std::uint32_t frame);

// Only a physics endpoint requests impulses. Entries borrow the immutable
// model and retain file order because a zero-vector command clears motion.
struct WeightedImpulseMorph { const Morph* morph; float weight; };

// Overrides contain absolute skin matrices in MMD row-vector convention.
// A zero mask byte leaves the bone under animation control.
bool EvaluateBones(const Model&, const Motion&, double frame, const std::vector<Matrix>& overrides,
                   const std::vector<std::uint8_t>& mask, std::vector<Matrix>& skin,
                   std::vector<std::uint8_t>& physicsEnabled, std::string& error,
                   std::vector<WeightedImpulseMorph>* impulses = nullptr);
bool Skin(const Model&, const Motion&, double frame, Pose&, std::string& error,
          VertexSkinner* skinner = nullptr);
} // namespace mikumikustudio::core
