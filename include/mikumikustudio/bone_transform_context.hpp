#pragma once

#include <memory>

namespace mikumikustudio {
namespace mdl { struct ModelRecord; }

// Internal CPU math lease for independent bone workspaces. Create at a safe
// host boundary, then share the immutable context with evaluation tasks.
// The DLL reference and private math exports outlive every retained lease.
class BoneTransformContext final {
public:
    // Returns null when the D3DX CPU backend is unavailable or incomplete.
    // Allocation failures propagate. No graphics device is required, and no
    // global D3DX API table or host import hook is read or updated.
    static std::shared_ptr<const BoneTransformContext> Create();
    ~BoneTransformContext();
    BoneTransformContext(const BoneTransformContext&) = delete;
    BoneTransformContext& operator=(const BoneTransformContext&) = delete;

    // Direct calls through this context's retained CPU exports. The caller
    // supplies valid arrays and keeps the context alive. Matrix and quaternion
    // multiplication allow output to alias an input.
    // No global math lookup, scratch storage or allocation; concurrent calls
    // may share a const context with independent output buffers.
    void QuaternionFromMatrix(float out[4], const float matrix[16]) const noexcept;
    void MatrixFromQuaternion(float out[16], const float quaternion[4]) const noexcept;
    void MultiplyMatrix(float out[16], const float left[16], const float right[16]) const noexcept;
    bool InvertMatrix(float out[16], const float matrix[16]) const noexcept;
    void MultiplyQuaternion(float out[4], const float left[4], const float right[4]) const noexcept;

private:
    struct Impl;
    explicit BoneTransformContext(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;

    friend void BoneFrameTransformPrivate(
        mdl::ModelRecord&, unsigned char, int, unsigned char* const*, int,
        const BoneTransformContext&, bool);
    friend void BonePreparePosePrivate(
        mdl::ModelRecord&, int, const BoneTransformContext&);
};

// Executes the native five passes for ONE layer and physics channel.
// Caller preconditions: all referenced tables, indices, IK links and external
// targets are validated and alive; selector zero exists; mutable model/IK
// storage belongs to this evaluation task. External matrices must be stable
// during the call, never borrowed from concurrently edited live models.
// Hold a context lease through the call. Different workspaces may share it.
// This does not sample tracks, apply scale, run physics, schedule layers or
// freeze scene dependencies. It does not touch scale registries or probes.
void BoneFrameTransformPrivate(
    mdl::ModelRecord& ownedModel, unsigned char afterPhysics, int layer,
    unsigned char* const* ownedModelSlots, int physicsMode,
    const BoneTransformContext& context, bool ikPolesEnabled = false);

// Reset every bone's physicsOffset/physicsQuat from its registered local pose
// or supplied ikBackup, then compose the model's bone-morph offsets in native
// order. physicsMode selects the source; model.physicsMode == 2 independently
// enables bone morphs. Mode 0 is the kinematic path (not mode 1).
// Call again before each before/after-physics sweep; inheritance mutates these
// fields. No hierarchy, IK, layers, scale or simulation is run by this call.
// Caller owns and validates the model, bone and morph tables and any physics
// backup values. Invalid morph bone indices retain the native skip behavior.
// No allocations, global math tables or caches; a context lease must be held.
void BonePreparePosePrivate(mdl::ModelRecord& ownedModel, int physicsMode,
                            const BoneTransformContext& context);
// Shared native readback after all dynamic world seeds in this model are installed.
void BonePhysicsReadbackPrivate(mdl::ModelRecord&, int bone, unsigned mode,
    const BoneTransformContext&);

}  // namespace mikumikustudio
