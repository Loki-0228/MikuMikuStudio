#pragma once
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/bone_euler_order.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <array>
#include <memory>
#include <optional>
#include <Windows.h>
#include <mms/plugin.h>
namespace mikumikustudio { class MMDApp; namespace mdl { struct ModelRecord; }
bool BoneScaleReadoutAt(MMDApp*, int bone, float out[3]);
bool BonePoseChannelAllowed(const mdl::ModelRecord&, int bone, bool rotation) noexcept;
}
namespace mikumikustudio::plugins {
class SharedHistory;
// Internal modal authoring session. Begin captures values and identity without
// holding a journal reservation. Apply revalidates after the modal loop, then
// uses the ordinary synchronous pose transaction. Does not own scene objects.
// The MMDApp must outlive this session; scene objects and bindings may change.
class BoneNumericEdit {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    BoneNumericEdit();
    ~BoneNumericEdit();
    MmsResult Begin(MMDApp&, SharedHistory&, bool quaternion = false) noexcept;
    std::array<float, 6> Values() const noexcept;
    std::array<float, 7> QuaternionValues() const noexcept;
    // Consumes the session on success, no-op or failure. No UI calls on failure.
    MmsResult Apply(const std::array<float, 6>&) noexcept;
    MmsResult ApplyQuaternion(const std::array<float, 7>&) noexcept;
    MmsResult ApplyEuler(const std::array<float, 3>& position, const std::array<float, 4>& rotation,
                         bone_euler::Order) noexcept;
private:
    MmsResult ApplyValues(const std::array<float, 6>&, const float* quaternion,
                          const bone_euler::Order* order = nullptr) noexcept;
};
// Command 300, sharing the same recursion guard for bone and camera dialogs.
bool TryEditBoundPoseNumeric(MMDApp*, HWND owner) noexcept;
// View-menu command 302 in model mode. Owns rejection and no-op while bound;
// Camera mode is routed through native_global_commands.
bool TryResetBoundBoneRotation(MMDApp*) noexcept;
enum class NativePoseAxisKind { Position, Rotation, Scale };
enum class NativePoseAxisSource { MainWindow, FloatingWindow };
struct BoneBatchInput {
    std::array<std::optional<float>, 3> position{};
    std::array<std::optional<float>, 4> rotation{};
    int scaleAxis = -1;
    float scale = 1.0f;
    bool quaternion = false;
    bool resetPosition = false;
};
bool HasBoneBatch(MMDApp&) noexcept;
int BoneReadoutIndex(const mdl::ModelRecord&) noexcept;
MmsResult ApplyBoneBatch(MMDApp&, const BoneBatchInput&) noexcept;
// Ordinary enhanced runtime: preserve the native per-model undo ring and
// handle failures without falling back to the old non-atomic writer.
bool TryResetUnboundBoneRotationAxis(MMDApp*, int axis,
    NativePoseAxisSource source = NativePoseAxisSource::MainWindow) noexcept;
bool TryResetUnboundBoneRotation(MMDApp*) noexcept;
void ApplyQuaternionPose(MMDApp*, const float* quaternion) noexcept;
// Internal migration route, enabled only by NativePoseTestBinding. True means
// this command was handled, including no-op, busy and failed edits: callers
// must not fall back to the legacy path. Camera position/rotation axes share
// the camera pose record. All readout messages run after the transaction ends.
bool TryResetBoundPoseAxis(MMDApp*, NativePoseAxisKind, int axis,
    NativePoseAxisSource source = NativePoseAxisSource::MainWindow) noexcept;
}
#endif
