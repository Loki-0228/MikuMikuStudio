#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <stdexcept>
#include "../src/render/d3d12_fence_wait.hpp"

namespace {
using Microsoft::WRL::ComPtr;
using mikumikustudio::WaitD3D12Fence;
using namespace std::chrono_literals;

void Require(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
    std::printf("PASS %s\n", description);
}
}

int main() {
    try {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D12Device5> device;
        ComPtr<ID3D12Fence> fence;
        Require(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
                SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
                SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))),
                "create private WARP device and fence");
        const std::unique_ptr<void, decltype(&CloseHandle)> spurious(CreateEventW(nullptr, FALSE, TRUE, nullptr), CloseHandle);
        const std::unique_ptr<void, decltype(&CloseHandle)> event(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
        Require(spurious && event, "create fence wait events");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, nullptr, 1000) == E_INVALIDARG,
                "a missing event cannot turn the bounded wait into a synchronous fence wait");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, spurious.get(), 1000) == E_FAIL,
                "a signaled event without fence completion is rejected");
        Require(SUCCEEDED(fence->Signal(1)) && WaitD3D12Fence(device.Get(), fence.Get(), 1, event.get(), 1000) == S_OK,
                "a completed fence is accepted");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 2, event.get(), 5) == HRESULT_FROM_WIN32(WAIT_TIMEOUT),
                "an unsignaled fence times out");

        const std::unique_ptr<void, decltype(&CloseHandle)> removal(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
        Require(removal && SUCCEEDED(fence->SetEventOnCompletion(UINT64_MAX, removal.get())),
                "register a device removal notification");
        std::promise<void> entering;
        auto entered = entering.get_future();
        auto wait = std::async(std::launch::async, [&] {
            entering.set_value();
            return WaitD3D12Fence(device.Get(), fence.Get(), 3, event.get(), 5000);
        });
        entered.get();
        Require(wait.wait_for(40ms) == std::future_status::timeout, "fence waiter is pending before removal");
        device->RemoveDevice();
        Require(WaitForSingleObject(removal.get(), 2000) == WAIT_OBJECT_0 && fence->GetCompletedValue() == UINT64_MAX,
                "real device removal wakes the fence with the removed sentinel");
        const HRESULT reason = device->GetDeviceRemovedReason();
        Require(wait.wait_for(500ms) == std::future_status::ready && FAILED(reason) && wait.get() == reason,
                "removal waking a pending waiter returns the device failure");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, event.get(), 1000) == reason,
                "the removed sentinel is rejected even for an earlier fence value");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
