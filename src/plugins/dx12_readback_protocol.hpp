#pragma once
#include <mms/dx12_readback.h>

namespace mikumikustudio::plugins {

// Pure protocol only: the backend must provide the stated queue/fence proofs.
class Dx12ReadbackProtocol {
    enum class Gpu { recorded, unfenced, submitted, copiedFence, safe };
    Gpu gpu_ = Gpu::recorded;
    uint64_t fence_ = 0;
    uint32_t state_ = MMS_DX12_READBACK_RECORDED;
    MmsResult result_ = MMS_E_NOT_READY;
    int32_t gpuResult_ = 0;
    bool quarantined_ = false, handle_ = true, owner_ = true;
public:
    uint32_t State() const noexcept { return state_; }
    MmsResult Result() const noexcept { return result_; }
    int32_t GpuResult() const noexcept { return gpuResult_; }
    bool Queryable() const noexcept { return owner_ && handle_; }
    bool NeedsCpuCopy() const noexcept {
        return gpu_==Gpu::copiedFence && state_==MMS_DX12_READBACK_SUBMITTED && Queryable();
    }
    bool CanDropGpuObjects() const noexcept {
        return gpu_==Gpu::safe || (gpu_==Gpu::copiedFence && !NeedsCpuCopy());
    }
    bool KeepsTicketCharge() const noexcept { return handle_ || !CanDropGpuObjects(); }
    uint32_t Flags() const noexcept {
        return (!CanDropGpuObjects() && gpu_!=Gpu::copiedFence ? MMS_DX12_READBACK_GPU_PENDING : 0u) |
            (quarantined_ ? MMS_DX12_READBACK_QUARANTINED : 0u) |
            (state_==MMS_DX12_READBACK_READY ? MMS_DX12_READBACK_CPU_BYTES : 0u);
    }
    bool Executed() noexcept {
        if (gpu_!=Gpu::recorded) return false;
        gpu_=Gpu::unfenced; return true;
    }
    bool NotSubmitted(MmsResult reason=MMS_E_NOT_READY) noexcept {
        if (gpu_!=Gpu::recorded) return false;
        gpu_=Gpu::safe;
        if (state_!=MMS_DX12_READBACK_CANCELLED) { state_=MMS_DX12_READBACK_NOT_SUBMITTED; result_=reason; }
        return true;
    }
    bool Signaled(uint64_t fence) noexcept {
        if (gpu_!=Gpu::unfenced || quarantined_ || !fence) return false;
        gpu_=Gpu::submitted; fence_=fence;
        if (state_!=MMS_DX12_READBACK_CANCELLED) state_=MMS_DX12_READBACK_SUBMITTED;
        return true;
    }
    bool SignalFailed(int32_t failure) noexcept {
        if (gpu_!=Gpu::unfenced || quarantined_ || failure>=0) return false;
        quarantined_=true; gpuResult_=failure;
        if (state_!=MMS_DX12_READBACK_CANCELLED) { state_=MMS_DX12_READBACK_FAILED; result_=MMS_E_FAILED; }
        return true;
    }
    bool FenceCompleted(uint64_t completed, bool deviceHealthy) noexcept {
        if (!deviceHealthy || gpu_!=Gpu::submitted || completed==UINT64_MAX || completed<fence_) return false;
        gpu_=Gpu::copiedFence; return true;
    }
    bool Copied(bool deviceHealthy) noexcept {
        if (!deviceHealthy || !NeedsCpuCopy()) return false;
        state_=MMS_DX12_READBACK_READY; result_=MMS_OK; gpu_=Gpu::safe; return true;
    }
    bool CopyFailed(MmsResult reason, int32_t gpuError=0) noexcept {
        if (!NeedsCpuCopy() || reason==MMS_OK) return false;
        state_=MMS_DX12_READBACK_FAILED; result_=reason; gpuResult_=gpuError; gpu_=Gpu::safe; return true;
    }
    void Cancel() noexcept {
        if (state_==MMS_DX12_READBACK_RECORDED || state_==MMS_DX12_READBACK_SUBMITTED || state_==MMS_DX12_READBACK_READY) {
            state_=MMS_DX12_READBACK_CANCELLED; result_=MMS_E_CANCELLED;
        }
    }
    void Release() noexcept { Cancel(); handle_=false; }
    void RetireOwner() noexcept { Release(); owner_=false; }
    // Call only after real GetDeviceRemovedReason failure, not logical retirement.
    bool DeviceLost(int32_t failure) noexcept {
        if (failure>=0) return false;
        if (gpu_==Gpu::safe) return true;
        gpu_=Gpu::safe; quarantined_=false;
        gpuResult_=failure;
        if (state_!=MMS_DX12_READBACK_CANCELLED) { state_=MMS_DX12_READBACK_DEVICE_LOST; result_=MMS_E_FAILED; }
        return true;
    }
    // A separate successful signal on the SAME queue, completed while healthy.
    // It only permits reclamation. A failed request never becomes READY.
    bool UnfencedDrainCompleted(uint64_t completed, uint64_t required, bool sameQueue, bool deviceHealthy) noexcept {
        if (!sameQueue || !deviceHealthy || !required || completed==UINT64_MAX || completed<required ||
            gpu_!=Gpu::unfenced || !quarantined_) return false;
        gpu_=Gpu::safe; quarantined_=false; return true;
    }
};

struct Dx12ReadbackRecordingKey {
    uint64_t owner=0, recording=0, generation=0, serial=0;
    ID3D12GraphicsCommandList* commands=nullptr;
    bool Matches(uint64_t currentOwner, bool callbackActive,
                 ID3D12GraphicsCommandList* currentCommands, const MmsDx12ReadbackScopeV1& scope) const noexcept {
        return owner && owner==currentOwner && callbackActive && commands && commands==currentCommands &&
            recording && recording==scope.recording && generation && generation==scope.deviceGeneration &&
            serial && serial==scope.frameSerial;
    }
};
} // namespace mikumikustudio::plugins
