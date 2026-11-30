#pragma once

#include "dx12_viewport.h"
#include <wrl/client.h>
#include <map>
#include <tuple>

namespace mms::dx12 {
// Both scene and geometry roots expose pixel b0 as a root CBV. The source is
// the float4 snapshot in COPY_SOURCE state, never the current render target.
class DepthValueClear {
    using Key = std::tuple<DXGI_FORMAT, UINT, UINT>;
    using Blob = Microsoft::WRL::ComPtr<ID3DBlob>;
    Blob vertex_, pixel_;
    std::map<Key, Microsoft::WRL::ComPtr<ID3D12PipelineState>> pipelines_;

public:
    template<class Compile>
    HRESULT Pipeline(ID3D12Device* device, ID3D12RootSignature* root, const MmsDx12GeometrySurfaceV1& depth,
                     Compile compile, ID3D12PipelineState*& pipeline) {
        const Key key{depth.format, depth.samples.Count, depth.samples.Quality};
        auto found = pipelines_.find(key);
        if (found == pipelines_.end()) {
            constexpr char shader[] = R"(
cbuffer Value : register(b0) { float clearDepth; };
float4 Fullscreen(uint i : SV_VertexID) : SV_Position {
    return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1);
}
float ClearDepth() : SV_Depth { return clearDepth; }
)";
            if (!vertex_) vertex_ = compile(shader, "Fullscreen", "vs_5_0");
            if (!pixel_) pixel_ = compile(shader, "ClearDepth", "ps_5_0");
            D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
            state.pRootSignature = root;
            state.VS = {vertex_->GetBufferPointer(), vertex_->GetBufferSize()};
            state.PS = {pixel_->GetBufferPointer(), pixel_->GetBufferSize()};
            state.SampleMask = UINT_MAX;
            state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            state.RasterizerState.DepthClipEnable = TRUE;
            state.RasterizerState.MultisampleEnable = depth.samples.Count > 1;
            state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            state.DepthStencilState.DepthEnable = TRUE;
            state.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            state.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            state.DSVFormat = depth.format;
            state.SampleDesc = depth.samples;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> prepared;
            const auto hr = device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&prepared));
            if (FAILED(hr)) return hr;
            found = pipelines_.emplace(key, std::move(prepared)).first;
        }
        pipeline = found->second.Get();
        return S_OK;
    }

    static void Record(ID3D12GraphicsCommandList* commands, ID3D12PipelineState* pipeline, UINT pixelB0,
                       ID3D12Resource* snapshot, const MmsDx12GeometrySurfaceV1& depth, const D3D12_RECT& clip) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {snapshot, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER};
        commands->ResourceBarrier(1, &barrier);
        commands->SetGraphicsRootConstantBufferView(pixelB0, snapshot->GetGPUVirtualAddress());
        commands->SetPipelineState(pipeline);
        commands->OMSetRenderTargets(0, nullptr, FALSE, &depth.view);
        const D3D12_VIEWPORT viewport{0, 0, float(depth.width), float(depth.height), 0, 1};
        commands->RSSetViewports(1, &viewport);
        commands->RSSetScissorRects(1, &clip);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        commands->ResourceBarrier(1, &barrier);
    }
};
}
