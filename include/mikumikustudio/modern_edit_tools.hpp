#pragma once

#include <mms/plugin.h>
#include <cstdint>

namespace mikumikustudio {
class MMDApp;
namespace plugins {
class SharedHistory;

struct BoneKeyAdjustment {
    float positionDelta[3]{0.0f, 0.0f, 0.0f};
    float rotationDeltaQuat[4]{0.0f, 0.0f, 0.0f, 1.0f};  // (x, y, z, w)
};

struct CameraKeyAdjustment {
    float eyeDelta[3]{0.0f, 0.0f, 0.0f};
    float targetDelta[3]{0.0f, 0.0f, 0.0f};
    float distanceDelta = 0.0f;
    int32_t fovDelta = 0;
};

struct ExternalParentTransferRequest {
    int32_t childSlot = -1;
    int32_t targetParentSlot = -1;
    bool transferCurrent = true;
    bool transferKeys = true;
};

struct ExternalParentTransferResult {
    uint32_t currentUpdated = 0;
    uint32_t keysUpdated = 0;
    uint32_t skippedUnmatched = 0;
    uint32_t skippedCycle = 0;
};

// Batch-adjust all currently selected bone keyframes on `modelSlot` as a single
// undoable/redoable SharedHistory transaction. Returns MMS_OK with *outCount = 0
// when no keys are selected or the delta is a no-op.
MmsResult ApplySelectedBoneKeyAdjustment(MMDApp& app, SharedHistory& history,
                                         unsigned modelSlot,
                                         const BoneKeyAdjustment& adj,
                                         uint32_t* outCount = nullptr) noexcept;

// Batch-adjust all currently selected camera keyframes as a single
// undoable/redoable SharedHistory transaction.
MmsResult ApplySelectedCameraKeyAdjustment(MMDApp& app, SharedHistory& history,
                                           const CameraKeyAdjustment& adj,
                                           uint32_t* outCount = nullptr) noexcept;

// Transfer external parent references of `req.childSlot` to same-named bones on
// `req.targetParentSlot` (both active BoneOrderEntry links and DisplayKey
// selectorStates pools) as a single undoable/redoable SharedHistory transaction.
MmsResult TransferExternalParent(MMDApp& app, SharedHistory& history,
                                 const ExternalParentTransferRequest& req,
                                 ExternalParentTransferResult* out = nullptr) noexcept;

// Bone-scoped variant used by the external-parent dialog (SelectNavDlg):
// updates a single `orderIndex` (both active BoneOrderEntry and all allocated
// DisplayKey::selectorStates[orderIndex] entries) to an explicit target
// `{targetModelSlot, targetBoneIndex}` (allowing -1 for none/ground) as a
// single undoable/redoable SharedHistory transaction.
MmsResult TransferBoneExternalParentKeys(MMDApp& app, SharedHistory& history,
                                         unsigned childSlot, uint32_t orderIndex,
                                         int32_t targetModelSlot, int32_t targetBoneIndex,
                                         ExternalParentTransferResult* out = nullptr) noexcept;

}  // namespace plugins
}  // namespace mikumikustudio
