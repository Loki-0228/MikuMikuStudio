#pragma once

#include "mikumikustudio/graphics_runtime.hpp"
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <utility>

namespace mikumikustudio::recording_preview {

// Owned by one export renderer. Its frame fences protect the per-slot SRVs
// and its retirement fence protects the swap chain and pipeline on teardown.
class GpuPreview {
public:
    bool Active() const noexcept { return status_ == S_OK; }
    HRESULT Status() const noexcept { return status_; }

    // Append to the copy's DIRECT list, after the full-resolution capture.
    // No graphics state is consumed after this pass. Restore the source state
    // so the normal export barriers are identical with and without a preview.
    void Record(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
                ID3D12GraphicsCommandList* list, ID3D12Resource* color, unsigned slot) noexcept {
        if (FAILED(status_) || !window || GetTickCount64() < nextTick_ || IsIconic(window)) return;
        if (slot >= kSlots) return;
        if (!Active()) {
            const HRESULT result = Initialize(window, device, queue, color->GetDesc());
            if (FAILED(result)) {
                // No list references these objects yet. Release a partly
                // created chain before the caller falls back to GDI.
                *this = {};
                status_ = result;
                return;
            }
            status_ = S_OK;
        }
        nextTick_ = GetTickCount64() + 100;
        auto cpu = sources_->GetCPUDescriptorHandleForHeapStart();
        auto gpu = sources_->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += slot * sourceStep_;
        gpu.ptr += slot * sourceStep_;
        device->CreateShaderResourceView(color, nullptr, cpu);

        const UINT index = chain_->GetCurrentBackBufferIndex();
        auto rtv = targets_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += index * targetStep_;
        D3D12_RESOURCE_BARRIER barriers[2]{};
        barriers[0].Transition = {color, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
            D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
        barriers[1].Transition = {buffers_[index].Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
            D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET};
        list->ResourceBarrier(2, barriers);
        ID3D12DescriptorHeap* heaps[] = {sources_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(root_.Get());
        list->SetGraphicsRootDescriptorTable(0, gpu);
        list->SetPipelineState(pipeline_.Get());
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->RSSetViewports(1, &viewport_);
        list->RSSetScissorRects(1, &scissor_);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        for (auto& barrier : barriers)
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(2, barriers);
        pending_ = true;
    }

    // The owner reveals the initially hidden recording window outside Render.
    // A busy compositor can drop a preview without dropping the exported frame.
    void Present() noexcept {
        if (!std::exchange(pending_, false)) return;
        const HRESULT result = chain_->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (FAILED(result) && result != DXGI_ERROR_WAS_STILL_DRAWING)
            status_ = result; // Keep submitted objects alive until retirement.
    }

private:
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    static constexpr UINT kSlots = 3;
    static constexpr UINT kBuffers = 2;
    static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    HRESULT status_ = S_FALSE;
    ULONGLONG nextTick_ = 0;
    bool pending_ = false;
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12PipelineState> pipeline_;
    Ptr<ID3D12DescriptorHeap> sources_, targets_;
    UINT sourceStep_ = 0, targetStep_ = 0;
    Ptr<IDXGISwapChain3> chain_;
    std::array<Ptr<ID3D12Resource>, kBuffers> buffers_;
    D3D12_VIEWPORT viewport_{};
    D3D12_RECT scissor_{};

    HRESULT Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
                       const D3D12_RESOURCE_DESC& source) noexcept {
        RECT rect{};
        if (!GetClientRect(window, &rect) || rect.right <= 0 || rect.bottom <= 0)
            return E_HANDLE;
        // Bound both memory and fill rate. DXGI handles interactive window
        // resizes without a ResizeBuffers call or an export fence wait.
        const double scale = (std::min)({1.0, (std::min)(1280L, rect.right) / double(source.Width),
                                              (std::min)(1280L, rect.bottom) / double(source.Height)});
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = (std::max)(1u, UINT(source.Width * scale + 0.5));
        desc.Height = (std::max)(1u, UINT(source.Height * scale + 0.5));
        desc.Format = kFormat;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = kBuffers;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        viewport_ = {0, 0, float(desc.Width), float(desc.Height), 0, 1};
        scissor_ = {0, 0, LONG(desc.Width), LONG(desc.Height)};

        HRESULT hr = CreatePipeline(device);
        if (FAILED(hr)) return hr;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        heap.NumDescriptors = kSlots;
        sourceStep_ = device->GetDescriptorHandleIncrementSize(heap.Type);
        hr = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&sources_));
        if (FAILED(hr)) return hr;
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        heap.NumDescriptors = kBuffers;
        targetStep_ = device->GetDescriptorHandleIncrementSize(heap.Type);
        hr = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&targets_));
        if (FAILED(hr)) return hr;

        Ptr<IDXGIFactory4> factory;
        hr = graphics_runtime::CreateFactory2(0, IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        Ptr<IDXGISwapChain1> first;
        hr = factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &first);
        if (FAILED(hr)) return hr;
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        hr = first.As(&chain_);
        if (FAILED(hr)) return hr;
        auto rtv = targets_->GetCPUDescriptorHandleForHeapStart();
        for (UINT index = 0; index < kBuffers; ++index) {
            hr = chain_->GetBuffer(index, IID_PPV_ARGS(&buffers_[index]));
            if (FAILED(hr)) return hr;
            device->CreateRenderTargetView(buffers_[index].Get(), nullptr, rtv);
            rtv.ptr += targetStep_;
        }
        return S_OK;
    }

    HRESULT CreatePipeline(ID3D12Device* device) noexcept {
        static constexpr char shader[] = R"(
            struct Vertex { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
            Vertex VS(uint id : SV_VertexID) {
                Vertex v;
                v.uv = float2((id << 1) & 2, id & 2);
                v.pos = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
                return v;
            }
            Texture2D<float4> frame : register(t0);
            SamplerState bilinear : register(s0);
            float4 PS(Vertex v) : SV_Target {
                return float4(frame.SampleLevel(bilinear, v.uv, 0).rgb, 1);
            }
        )";
        Ptr<ID3DBlob> vs, ps, signature;
        HRESULT hr = graphics_runtime::Compile(shader, sizeof(shader) - 1, "recording_preview",
            nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, nullptr);
        if (FAILED(hr)) return hr;
        hr = graphics_runtime::Compile(shader, sizeof(shader) - 1, "recording_preview",
            nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, nullptr);
        if (FAILED(hr)) return hr;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER table{};
        table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        table.DescriptorTable = {1, &range};
        table.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy = 1;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        const D3D12_ROOT_SIGNATURE_DESC root{1, &table, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        hr = graphics_runtime::SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr);
        if (FAILED(hr)) return hr;
        hr = device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                         IID_PPV_ARGS(&root_));
        if (FAILED(hr)) return hr;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = root_.Get();
        pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pso.SampleMask = UINT_MAX;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        auto& blend = pso.BlendState.RenderTarget[0];
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
        blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.LogicOp = D3D12_LOGIC_OP_NOOP;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets = 1;
        pso.RTVFormats[0] = kFormat;
        pso.SampleDesc.Count = 1;
        return device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pipeline_));
    }
};

} // namespace mikumikustudio::recording_preview
