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
#include "../src/render/d3d12_export_history.hpp"

namespace {
using Microsoft::WRL::ComPtr;
using mikumikustudio::WaitD3D12Fence;
using namespace std::chrono_literals;

void Require(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
    std::printf("PASS %s\n", description);
}
}

static void CheckExportHistory(IDXGIFactory4* factory, ID3D12Device* device, HANDLE event) {
    int projectA, projectB;
    ComPtr<ID3D12Fence> previewFence, gate, exportFence;
    const auto createFence = [&](ComPtr<ID3D12Fence>& fence) {
        return SUCCEEDED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
    };
    Require(createFence(previewFence) && createFence(gate) && createFence(exportFence), "create separate preview and export fences");
    const mikumikustudio::Dx12PreviewSubmission source{&projectA, 7, 1};
    const auto ready = [&](const void* app, UINT64 scene, ID3D12Device* target, DWORD timeout) {
        return source.Ready(app,scene,device,target,previewFence.Get(),event,timeout);
    };
    Require(!ready(&projectB,7,device,0) && !ready(&projectA,8,device,0), "reject foreign app and reopened project");
    Require(!ready(&projectA,7,nullptr,0) && !mikumikustudio::Dx12PreviewSubmission{}.Ready(
        &projectA,7,device,device,previewFence.Get(),event,0), "reject absent devices or unsubmitted preview");

    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i,&adapter) == DXGI_ERROR_NOT_FOUND) break;
        ComPtr<ID3D12Device> other;
        if (adapter && SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&other))) &&
            other.Get() != device) {
            // Use an already completed fence so device identity is the only rejection.
            ComPtr<ID3D12Fence> complete;
            Require(SUCCEEDED(device->CreateFence(1,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&complete))) &&
                    !source.Ready(&projectA,7,device,other.Get(),complete.Get(),event,0),
                    "reject a real D3D12 device on another adapter");
            break;
        }
    }

    auto buffer = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES props{}; props.Type = type;
        props.CreationNodeMask = props.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = 4; desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> resource;
        Require(SUCCEEDED(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
                IID_PPV_ARGS(&resource))), "allocate queue handoff buffer");
        return resource;
    };
    auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    auto history = buffer(D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
    auto readback = buffer(D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    constexpr UINT marker = 0xc3164892;
    void* mapped = nullptr;
    Require(SUCCEEDED(upload->Map(0,nullptr,&mapped)), "map producer seed");
    *static_cast<UINT*>(mapped) = marker;
    upload->Unmap(0,nullptr);

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ComPtr<ID3D12CommandQueue> queues[2];
    ComPtr<ID3D12CommandAllocator> allocators[2];
    ComPtr<ID3D12GraphicsCommandList> lists[2];
    for (size_t i = 0; i < 2; ++i) {
        Require(SUCCEEDED(device->CreateCommandQueue(&queueDesc,IID_PPV_ARGS(&queues[i]))) &&
                SUCCEEDED(device->CreateCommandAllocator(queueDesc.Type,IID_PPV_ARGS(&allocators[i]))) &&
                SUCCEEDED(device->CreateCommandList(0,queueDesc.Type,allocators[i].Get(),nullptr,IID_PPV_ARGS(&lists[i]))),
                "create independent producer/consumer queue and list");
    }
    lists[0]->CopyBufferRegion(history.Get(),0,upload.Get(),0,4);
    lists[1]->CopyBufferRegion(readback.Get(),0,history.Get(),0,4);
    Require(SUCCEEDED(lists[0]->Close()) && SUCCEEDED(lists[1]->Close()), "close queue handoff commands");
    ID3D12CommandList* producer[] = {lists[0].Get()};
    ID3D12CommandList* consumer[] = {lists[1].Get()};
    Require(SUCCEEDED(queues[0]->Wait(gate.Get(),1)), "gate the real preview write");
    queues[0]->ExecuteCommandLists(1,producer);
    Require(SUCCEEDED(queues[0]->Signal(previewFence.Get(),1)), "enqueue preview completion after its write");
    auto wait = std::async(std::launch::async,[&]{ return ready(&projectA,7,device,3000); });
    const bool pending = wait.wait_for(40ms) == std::future_status::timeout;
    Require(SUCCEEDED(gate->Signal(1)), "release preview submission");
    Require(pending && wait.get(), "receipt waits for in-flight preview work");
    queues[1]->ExecuteCommandLists(1,consumer);
    Require(SUCCEEDED(queues[1]->Signal(exportFence.Get(),1)) &&
            SUCCEEDED(WaitD3D12Fence(device,exportFence.Get(),1,event,3000)) &&
            SUCCEEDED(readback->Map(0,nullptr,&mapped)), "complete the independent export read");
    const UINT actual = *static_cast<const UINT*>(mapped);
    readback->Unmap(0,nullptr);
    Require(actual == marker, "export reads the exact value written on the preview queue");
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
        CheckExportHistory(factory.Get(),device.Get(),event.get());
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
