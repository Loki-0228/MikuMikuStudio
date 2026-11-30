#pragma once
#include "d3d12_fence_wait.hpp"
#include <wrl/client.h>

namespace mikumikustudio {

// Only a successfully presented viewport owner can publish a source.
// scene identifies the in-memory project, including new/open of the same path.
struct Dx12PreviewSubmission {
    const void* app = nullptr;
    UINT64 scene = 0;
    UINT64 fenceValue = 0;

    bool Ready(const void* destinationApp, UINT64 destinationScene,
               ID3D12Device* producer, ID3D12Device* consumer,
               ID3D12Fence* fence, HANDLE event, DWORD timeout) const noexcept {
        if (!app || app != destinationApp || scene != destinationScene || !fenceValue ||
            !producer || !consumer || !fence) return false;
        Microsoft::WRL::ComPtr<IUnknown> from, to;
        if (FAILED(producer->QueryInterface(IID_PPV_ARGS(&from))) ||
            FAILED(consumer->QueryInterface(IID_PPV_ARGS(&to))) || from.Get() != to.Get()) return false;
        return SUCCEEDED(producer->GetDeviceRemovedReason()) &&
            SUCCEEDED(WaitD3D12Fence(producer, fence, fenceValue, event, timeout));
    }
};

} // namespace mikumikustudio
