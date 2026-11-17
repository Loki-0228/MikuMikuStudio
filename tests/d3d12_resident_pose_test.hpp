#pragma once
#include "mikumikustudio/d3d12_skinning.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include <d3d12.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

inline bool TestResidentPose(mikumikustudio::gpu::Skinning& skinning,
                             const std::vector<mikumikustudio::gpu::Vertex>& vertices,
                             std::vector<mikumikustudio::gpu::Bone> bones,
                             const std::vector<mikumikustudio::gpu::Material>& materials,
                             mikumikustudio::gpu::Parameters parameters) {
    using namespace mikumikustudio;
    using Microsoft::WRL::ComPtr;
    auto* device = skinning.Device();
    const auto check = [](HRESULT result) {
        if (FAILED(result)) throw std::runtime_error("DX12 pose fixture failed");
    };
    ComPtr<ID3D12CommandQueue> producer;
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
    check(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&producer)));
    ComPtr<ID3D12Fence> ready;
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&ready)));
    const UINT count = static_cast<UINT>(bones.size());
    const UINT stride = sizeof(gpu::Bone);
    const UINT boneBytes = count * stride;
    const auto buffer = [&](UINT bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
                            D3D12_RESOURCE_FLAGS flags) {
        D3D12_HEAP_PROPERTIES props{};
        props.Type = heap;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Flags = flags;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> resource;
        check(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state,
                                               nullptr, IID_PPV_ARGS(&resource)));
        return resource;
    };
    auto seed = buffer(boneBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                       D3D12_RESOURCE_FLAG_NONE);
    auto pose = buffer(boneBytes + count * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    void* mapped = nullptr;
    const D3D12_RANGE noRead{};
    check(seed->Map(0, &noRead, &mapped));
    std::memcpy(mapped, bones.data(), boneBytes);
    seed->Unmap(0, nullptr);

    D3D12_ROOT_PARAMETER roots[2]{};
    roots[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    roots[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    roots[1].Constants.Num32BitValues = 3;
    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = 2;
    rootDesc.pParameters = roots;
    ComPtr<ID3DBlob> blob, errors;
    check(graphics_runtime::SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
                                                  &blob, &errors));
    ComPtr<ID3D12RootSignature> root;
    check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                      IID_PPV_ARGS(&root)));
    constexpr char source[] = R"(
RWByteAddressBuffer pose : register(u0);
cbuffer Input : register(b0) { uint count, stride, initialize; };
[numthreads(64,1,1)]
void main(uint id : SV_DispatchThreadID) {
    if (id >= count) return;
    uint state = count * stride + id * 4;
    uint offset = id * stride + 13 * 4;
    precise float velocity = initialize != 0 ? 0 : asfloat(pose.Load(state));
    velocity -= 10.0 / 120.0;
    precise float position = asfloat(pose.Load(offset)) + velocity / 120.0;
    pose.Store(state, asuint(velocity));
    pose.Store(offset, asuint(position));
})";
    blob.Reset();
    check(graphics_runtime::Compile(source, sizeof(source)-1, "resident_pose_test", nullptr, nullptr,
                                   "main", "cs_5_1", D3DCOMPILE_IEEE_STRICTNESS, 0, &blob, &errors));
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipelineDesc{};
    pipelineDesc.pRootSignature = root.Get();
    pipelineDesc.CS = {blob->GetBufferPointer(), blob->GetBufferSize()};
    ComPtr<ID3D12PipelineState> pipeline;
    check(device->CreateComputePipelineState(&pipelineDesc, IID_PPV_ARGS(&pipeline)));

    ComPtr<ID3D12CommandAllocator> allocators[2];
    ComPtr<ID3D12GraphicsCommandList> lists[2];
    gpu::Ticket ticket;
    for (UINT batch = 0; batch < 2; ++batch) {
        auto& list = lists[batch];
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&allocators[batch])));
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, allocators[batch].Get(),
                                        pipeline.Get(), IID_PPV_ARGS(&list)));
        if (!batch) list->CopyBufferRegion(pose.Get(), 0, seed.Get(), 0, boneBytes);
        D3D12_RESOURCE_BARRIER transition{};
        transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        transition.Transition = {pose.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                 batch ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST,
                                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
        list->ResourceBarrier(1, &transition);
        list->SetComputeRootSignature(root.Get());
        list->SetComputeRootUnorderedAccessView(0, pose->GetGPUVirtualAddress());
        for (UINT step = 0; step < 4; ++step) {
            const UINT constants[]{count, stride, batch == 0 && step == 0};
            list->SetComputeRoot32BitConstants(1, 3, constants, 0);
            list->Dispatch((count + 63) / 64, 1, 1);
            D3D12_RESOURCE_BARRIER ordering{};
            ordering.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            ordering.UAV.pResource = pose.Get();
            list->ResourceBarrier(1, &ordering);
        }
        transition.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        transition.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        list->ResourceBarrier(1, &transition);
        check(list->Close());
        ID3D12CommandList* work[]{list.Get()};
        producer->ExecuteCommandLists(1, work);
        check(producer->Signal(ready.Get(), batch + 1));
        if (!skinning.SubmitResidentPose(vertices, {pose.Get(), count, ready.Get(), batch + 1},
                                         materials, parameters, ticket)) return false;
        if (!skinning.WaitForPoseConsumption(ticket, producer.Get())) return false;
    }
    std::vector<gpu::Output> actual, expected;
    if (!skinning.Readback(ticket, actual)) return false;
    float velocity = 0;
    for (UINT i = 0; i < 8; ++i) {
        velocity -= 10.f / 120;
        for (auto& bone : bones) bone.matrix[13] += velocity / 120;
    }
    if (!skinning.SubmitAndReadback(vertices, bones, materials, parameters, expected)) return false;
    if (actual.size() != expected.size()) return false;
    float error = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        for (UINT axis = 0; axis < 3; ++axis) {
            const auto delta = std::abs(actual[i].position[axis] - expected[i].position[axis]);
            if (!std::isfinite(delta)) return false;
            if (delta > error) error = delta;
        }
    }
    std::printf("RESIDENT_POSE substeps=8 seed_uploads=1 intermediate_readbacks=0 vertices=%zu max_error=%.9g\n",
                actual.size(), error);
    return error < 0.0001f;
}
