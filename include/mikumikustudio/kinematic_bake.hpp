#pragma once
#include "mikumikustudio/bone_motion_snapshot.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <memory>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace kinematic_bake {

enum class Direction { FkToIk, IkToFk };
enum class Error { None, NoChains, InvalidRig, Unrepresentable };

// Frozen motion and skeleton of the scene. An explicitly selected controller,
// effector or link selects its entire chain. Indices are native model indices.
class Sampler {
public:
    static Error Create(MMDApp&, Direction, const std::vector<int>& selectedBones,
                        std::unique_ptr<Sampler>& out);
    ~Sampler();
    const std::vector<int>& Chains() const noexcept;
    const std::vector<int>& Bones() const noexcept;
    // Same order as Bones(). Captures existing scale and physics flags.
    // The selected FK source ignores its IK controllers; the IK source follows
    // the authored IK switches. Verifies the converted pose in the native solver.
    Error Sample(int frame, std::vector<BoneMotionSample>& out) const;
private:
    struct Impl;
    explicit Sampler(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};

} // namespace kinematic_bake
} // namespace mikumikustudio
#endif
