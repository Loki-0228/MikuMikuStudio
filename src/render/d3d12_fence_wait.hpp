#pragma once

#include <d3d12.h>
#include <dxgi.h>

namespace mikumikustudio {

inline HRESULT WaitD3D12Fence(ID3D12Device* device, ID3D12Fence* fence, UINT64 value,
                              HANDLE event, DWORD timeout) noexcept {
    if (!value) return S_OK;
    if (!device || !fence || !event || event == INVALID_HANDLE_VALUE) return E_INVALIDARG;
    const auto removed = [device] {
        const HRESULT reason = device->GetDeviceRemovedReason();
        return FAILED(reason) ? reason : DXGI_ERROR_DEVICE_REMOVED;
    };
    const auto before = fence->GetCompletedValue();
    if (before == UINT64_MAX) return removed();
    if (before >= value) return S_OK;
    const HRESULT registered = fence->SetEventOnCompletion(value, event);
    if (FAILED(registered)) return registered;
    const DWORD waited = WaitForSingleObject(event, timeout);
    const DWORD waitError = waited == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
    // Device removal also signals event. Read completion again before using
    // an allocator, staging resource or CPU result protected by the fence.
    const auto after = fence->GetCompletedValue();
    if (after == UINT64_MAX) return removed();
    if (waited == WAIT_FAILED) return waitError ? HRESULT_FROM_WIN32(waitError) : E_FAIL;
    if (after >= value) return S_OK;
    return waited == WAIT_TIMEOUT ? HRESULT_FROM_WIN32(WAIT_TIMEOUT) : E_FAIL;
}

} // namespace mikumikustudio
