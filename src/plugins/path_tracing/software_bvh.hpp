#pragma once

#include "BvhResetBounds.h"
#include "BvhFindBounds.h"
#include "BvhMakeKeys.h"
#include "BvhSortTile.h"
#include "BvhMergeKeys.h"
#include "BvhMakeLeaves.h"
#include "BvhMergeNodes.h"

struct SoftwareBvh {
    static constexpr UINT leafSize = 4;
    static constexpr UINT tileSize = 256;
    static constexpr UINT nodeStride = 24;
    static constexpr UINT triangleStride = 48;
    enum Stage : size_t { Reset, Bounds, Keys, Tile, Merge, Leaves, Nodes, StageCount };

    ComPtr<ID3D12RootSignature> root;
    std::array<ComPtr<ID3D12PipelineState>, StageCount> pipelines;
    ComPtr<ID3D12Resource> bounds, keys, nodes, triangles;
    uint64_t builtRevision = 0;
    UINT builtTriangleCount = 0;

    struct Constants {
        UINT count, padded, vertexStride, materialCount;
        UINT sortLevel = 0, sortStride = 0, nodeLevel = 0, gridWidth = 0;
        UINT materialStride = sizeof(Material);
        UINT sparse = 0;
    };
    static constexpr UINT wordCount = sizeof(Constants) / sizeof(UINT);

    void Initialize(ID3D12Device* device) {
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants.Num32BitValues = wordCount;
        const D3D12_ROOT_PARAMETER params[] = {
            constants,
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 2),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 3),
        };
        root = MakeRoot(device, params, ARRAYSIZE(params));
        const D3D12_SHADER_BYTECODE shaders[] = {
            {BvhResetBoundsBytecode, sizeof(BvhResetBoundsBytecode)},
            {BvhFindBoundsBytecode, sizeof(BvhFindBoundsBytecode)},
            {BvhMakeKeysBytecode, sizeof(BvhMakeKeysBytecode)},
            {BvhSortTileBytecode, sizeof(BvhSortTileBytecode)},
            {BvhMergeKeysBytecode, sizeof(BvhMergeKeysBytecode)},
            {BvhMakeLeavesBytecode, sizeof(BvhMakeLeavesBytecode)},
            {BvhMergeNodesBytecode, sizeof(BvhMergeNodesBytecode)},
        };
        static_assert(ARRAYSIZE(shaders) == StageCount);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        for (size_t i = 0; i < StageCount; ++i) {
            desc.CS = shaders[i];
            Check(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipelines[i])));
        }
    }

    MmsResult Record(ID3D12Device* device, const MmsDx12ViewportFrameV1& viewport, Slot& slot, uint64_t revision) {
        const auto& frame = viewport;
        const UINT count = slot.packedIndexCount / 3;
        if (!count || frame.indexCount > UINT_MAX / sizeof(uint32_t) ||
            frame.vertexCount > UINT_MAX / frame.vertexStride) return MMS_E_ARGUMENT;
        UINT padded = leafSize;
        while (padded < count) padded <<= 1;
        const UINT leaves = padded / leafSize;
        const bool rebuild = !revision || revision != builtRevision || count != builtTriangleCount;
        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto readable = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto* commands = frame.commands;
        const auto* previousNodes = nodes.Get();
        const auto* previousTriangles = triangles.Get();
        if (rebuild) {
            EnsureUav(device, bounds, 6 * sizeof(UINT));
            EnsureUav(device, keys, UINT64(padded) * 2 * sizeof(UINT));
            EnsureUav(device, nodes, UINT64(leaves) * 2 * nodeStride);
            EnsureUav(device, triangles, UINT64(padded) * triangleStride);
        }
        for (auto* resource : {nodes.Get(), triangles.Get()}) {
            const auto result = frame.retain(frame.lifetime, resource);
            if (result != MMS_OK) return result;
        }
        if (rebuild) {
            IUnknown* resources[] = {bounds.Get(), keys.Get(), root.Get()};
            for (auto* resource : resources) {
                const auto result = frame.retain(frame.lifetime, resource);
                if (result != MMS_OK) return result;
            }
            for (const auto& pipeline : pipelines) {
                const auto result = frame.retain(frame.lifetime, pipeline.Get());
                if (result != MMS_OK) return result;
            }

            if (builtTriangleCount) UavBarrier(commands, nullptr);
            if (builtTriangleCount && nodes.Get() == previousNodes) Transition(commands, nodes.Get(), readable, uav);
            if (builtTriangleCount && triangles.Get() == previousTriangles) Transition(commands, triangles.Get(), readable, uav);
            commands->SetComputeRootSignature(root.Get());
            commands->SetComputeRootShaderResourceView(1, frame.vertices->GetGPUVirtualAddress());
            commands->SetComputeRootShaderResourceView(2, frame.indices->GetGPUVirtualAddress());
            commands->SetComputeRootShaderResourceView(3, slot.materials->GetGPUVirtualAddress());
            commands->SetComputeRootUnorderedAccessView(4, bounds->GetGPUVirtualAddress());
            commands->SetComputeRootUnorderedAccessView(5, keys->GetGPUVirtualAddress());
            commands->SetComputeRootUnorderedAccessView(6, nodes->GetGPUVirtualAddress());
            commands->SetComputeRootUnorderedAccessView(7, triangles->GetGPUVirtualAddress());
            Constants args{count, padded, frame.vertexStride, viewport.materialCount};
            args.sparse = slot.packedIndexCount != frame.indexCount;
            const auto dispatch = [&](Stage stage, UINT work, ID3D12Resource* barrier) {
                const UINT groups = (work + tileSize - 1) / tileSize;
                args.gridWidth = std::min(groups, 32768u);
                commands->SetPipelineState(pipelines[stage].Get());
                commands->SetComputeRoot32BitConstants(0, wordCount, &args, 0);
                commands->Dispatch(args.gridWidth, (groups + args.gridWidth - 1) / args.gridWidth, 1);
                if (barrier) UavBarrier(commands, barrier);
            };
            dispatch(Reset, 1, bounds.Get());
            dispatch(Bounds, count, bounds.Get());
            dispatch(Keys, padded, keys.Get());
            dispatch(Tile, padded, keys.Get());
            for (args.sortLevel = tileSize * 2; args.sortLevel <= padded; args.sortLevel <<= 1) {
                for (args.sortStride = args.sortLevel / 2; args.sortStride >= tileSize; args.sortStride >>= 1)
                    dispatch(Merge, padded / 2, keys.Get());
                dispatch(Tile, padded, keys.Get());
            }
            dispatch(Leaves, leaves, nodes.Get());
            for (args.nodeLevel = leaves / 2; args.nodeLevel; args.nodeLevel >>= 1)
                dispatch(Nodes, args.nodeLevel, nodes.Get());
            Transition(commands, nodes.Get(), uav, readable);
            Transition(commands, triangles.Get(), uav, readable);
            builtRevision = revision;
            builtTriangleCount = count;
        }
        const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto handle = slot.textures->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T(lightDescriptorBase + 2) * step;
        D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        desc.Buffer.NumElements = leaves * 2;
        desc.Buffer.StructureByteStride = nodeStride;
        device->CreateShaderResourceView(nodes.Get(), &desc, handle);
        handle.ptr += step;
        desc.Buffer.NumElements = padded;
        desc.Buffer.StructureByteStride = triangleStride;
        device->CreateShaderResourceView(triangles.Get(), &desc, handle);
        return MMS_OK;
    }
};
