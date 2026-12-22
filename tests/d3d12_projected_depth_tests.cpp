#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <mms/dx12_viewport.h>
#include <mms/dx12_depth.hpp>

#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

void Check12(HRESULT result, const char* operation) {
    if (FAILED(result)) {
        std::fprintf(stderr, "%s failed (%08x)\n", operation, static_cast<unsigned>(result));
        throw std::runtime_error(operation);
    }
}

D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                               D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return b;
}

// Use the renderer's actual attachment and PSO caches, with no application or swap chain.
struct ProjectionTest {
    struct StencilAttachment {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12DescriptorHeap> dsv;
    };
    ComPtr<ID3D12Device> device;
    UINT srvStep = 0;
    ID3D12Device* Device() { return device.Get(); }
    void Root(D3D12_ROOT_PARAMETER* parameters, UINT count, ComPtr<ID3D12RootSignature>& root) {
        D3D12_ROOT_SIGNATURE_DESC d{};
        d.NumParameters = count;
        d.pParameters = parameters;
        ComPtr<ID3DBlob> code, error;
        Check12(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &code, &error),
                "serialize depth test root");
        Check12(
            Device()->CreateRootSignature(0, code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&root)),
            "create depth test root");
    }
    ComPtr<ID3DBlob> Compile(const char* source, const char* entry, const char* target) {
        ComPtr<ID3DBlob> code, error;
        const auto hr = D3DCompile(source, std::strlen(source), "depth", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_IEEE_STRICTNESS, 0, &code, &error);
        if (FAILED(hr) && error)
            std::fwrite(error->GetBufferPointer(), 1, error->GetBufferSize(), stderr);
        Check12(hr, entry);
        return code;
    }
    void SetScriptViewport(ID3D12GraphicsCommandList* c, UINT w, UINT h) {
        const D3D12_VIEWPORT v{0, 0, float(w), float(h), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(w), LONG(h)};
        c->RSSetViewports(1, &v);
        c->RSSetScissorRects(1, &rect);
    }
#include "../src/render/d3d12_native_projected_depth.inc"

    bool Supported(DXGI_FORMAT format, UINT count) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{format, count};
        Check12(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels)),
                "query MSAA support");
        return levels.NumQualityLevels != 0;
    }

    void CheckPattern(StencilAttachment& slot, UINT count, UINT quality) {
        ComPtr<ID3D12Resource> texture;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_TEXTURE2D,
                                 0,
                                 64,
                                 64,
                                 1,
                                 1,
                                 DXGI_FORMAT_R32_TYPELESS,
                                 {count, quality},
                                 D3D12_TEXTURE_LAYOUT_UNKNOWN,
                                 D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL};
        Check12(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&texture)),
                "test depth texture");
        MmsDx12GeometrySurfaceV1 source{
            texture.Get(), nullptr, {}, DXGI_FORMAT_D32_FLOAT, 64, 64, texture->GetDesc().SampleDesc};
        auto cached = StencilDepth(slot, source);
        const auto actual = cached.resource->GetDesc().SampleDesc;
        if (actual.Count != source.samples.Count || actual.Quality != source.samples.Quality)
            throw std::runtime_error("reused depth texture has a stale sample pattern");
        if (StencilDepth(slot, source).resource != cached.resource)
            throw std::runtime_error("identical sample pattern did not reuse the texture");
        Verify(source, cached);
    }
    int Run() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
            return 77;
        srvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        StencilAttachment slot;
        unsigned tested = 0;
        for (UINT count : {2u, 4u, 8u}) {
            if (!Supported(DXGI_FORMAT_D32_FLOAT, count) || !Supported(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, count))
                continue;
            for (UINT quality :
                 {0u, UINT(D3D12_STANDARD_MULTISAMPLE_PATTERN), UINT(D3D12_CENTER_MULTISAMPLE_PATTERN), 0u})
                CheckPattern(slot, count, quality);
            ++tested;
            if (projectedDepthCopies.size() != tested * 6)
                throw std::runtime_error("expected one copy pipeline per direction and sample pattern");
        }
        if (!tested)
            return 77;
        std::printf("PASS depth round trips for %u sample counts\n", tested);
        return 0;
    }
    void Verify(const MmsDx12GeometrySurfaceV1& source, const MmsDx12GeometrySurfaceV1& cached) {
        const unsigned samples = source.samples.Count;
        ComPtr<ID3D12CommandQueue> queue;
        D3D12_COMMAND_QUEUE_DESC q{};
        Check12(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "queue");
        ComPtr<ID3D12CommandAllocator> alloc;
        ComPtr<ID3D12GraphicsCommandList> list;
        Check12(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)), "allocator");
        Check12(
            device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list)),
            "list");
        ComPtr<ID3D12DescriptorHeap> ds;
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
        Check12(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&ds)), "dsv");
        auto view = ds->GetCPUDescriptorHandleForHeapStart();
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
        dsv.Format = source.format;
        dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
        device->CreateDepthStencilView(source.resource, &dsv, view);
        auto s = source;
        s.heap = ds.Get();
        s.view = view;
        ComPtr<ID3D12RootSignature> root;
        Root(nullptr, 0, root);
        const auto vs = Compile(R"(
            float4 vs(uint id : SV_VertexID) : SV_Position {
                return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
            }
        )", "vs", "vs_5_1");
        const auto ps = Compile(R"(
            float ps(float4 p : SV_Position) : SV_Depth {
                return p.z + (uint(p.x) + uint(p.y) * 64) / 65536.0;
            }
        )", "ps", "ps_5_1");
        std::vector<ComPtr<ID3D12PipelineState>> fills(samples);
        list->SetGraphicsRootSignature(root.Get());
        list->OMSetRenderTargets(0, nullptr, FALSE, &view);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        SetScriptViewport(list.Get(), 64, 64);
        list->ClearDepthStencilView(view, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        // Give every sample a distinct depth using the fixed-function sample mask.
        // The copy shader must preserve it even when all sample positions coincide.
        for (unsigned i = 0; i < samples; ++i) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC f{};
            f.pRootSignature = root.Get();
            f.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            f.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            f.SampleMask = 1u << i;
            f.SampleDesc = source.samples;
            f.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            f.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            f.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            f.RasterizerState.MultisampleEnable = TRUE;
            f.RasterizerState.DepthClipEnable = TRUE;
            f.DSVFormat = source.format;
            f.DepthStencilState.DepthEnable = TRUE;
            f.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            f.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            f.DepthStencilState.FrontFace = f.DepthStencilState.BackFace = {
                D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
            Check12(device->CreateGraphicsPipelineState(&f, IID_PPV_ARGS(&fills[i])), "fill pipeline");
            list->SetPipelineState(fills[i].Get());
            const D3D12_VIEWPORT v{0, 0, 64, 64, (i + 1) * .0625f, 1};
            list->RSSetViewports(1, &v);
            list->DrawInstanced(3, 1, 0, 0);
        }
        list->ClearDepthStencilView(cached.view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, .9375f, 3, 0,
                                    nullptr);
        CopyProjectedDepth(list.Get(), 0, s, cached);
        list->ClearDepthStencilView(view, D3D12_CLEAR_FLAG_DEPTH, .875f, 0, 0, nullptr);
        CopyProjectedDepth(list.Get(), 1, cached, s);
        // Inspect both textures so a sample permutation cannot cancel on the return trip.
        constexpr auto readState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto writeState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        const D3D12_RESOURCE_BARRIER inputs[]{Barrier(s.resource, writeState, readState),
                                              Barrier(cached.resource, writeState, readState)};
        list->ResourceBarrier(2, inputs);
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
        buffer.Width = 64 * 64 * samples * 2 * sizeof(float);
        buffer.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> result, read;
        Check12(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &buffer,
                                                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                IID_PPV_ARGS(&result)),
                "result");
        buffer.Flags = D3D12_RESOURCE_FLAG_NONE;
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        Check12(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                nullptr, IID_PPV_ARGS(&read)),
                "readback");
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable = {1, &range};
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        ComPtr<ID3D12RootSignature> compute;
        Root(params, 2, compute);
        const auto cs = Compile(R"(
            Texture2DMS<float> returned : register(t0);
            Texture2DMS<float> imported : register(t1);
            RWStructuredBuffer<float2> u : register(u0);
            [numthreads(8, 8, 1)]
            void main(uint3 p : SV_DispatchThreadID) {
                u[p.x + p.y * 64 + p.z * 4096] = float2(imported.Load(p.xy, p.z), returned.Load(p.xy, p.z));
            }
        )", "main", "cs_5_1");
        D3D12_COMPUTE_PIPELINE_STATE_DESC c{};
        c.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        c.pRootSignature = compute.Get();
        ComPtr<ID3D12PipelineState> cp;
        Check12(device->CreateComputePipelineState(&c, IID_PPV_ARGS(&cp)), "read pipeline");
        list->SetComputeRootSignature(compute.Get());
        list->SetPipelineState(cp.Get());
        list->SetComputeRootDescriptorTable(0, projectedDepthSrvs->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootUnorderedAccessView(1, result->GetGPUVirtualAddress());
        list->Dispatch(8, 8, samples);
        const D3D12_RESOURCE_BARRIER outputs[]{
            Barrier(cached.resource, readState, writeState),
            Barrier(result.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE)};
        list->ResourceBarrier(2, outputs);
        list->CopyResource(read.Get(), result.Get());
        Check12(list->Close(), "close");
        ID3D12CommandList* lists[]{list.Get()};
        ComPtr<ID3D12Fence> fence;
        Check12(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
        queue->ExecuteCommandLists(1, lists);
        Check12(queue->Signal(fence.Get(), 1), "signal");
        Check12(fence->SetEventOnCompletion(1, nullptr), "wait");
        Check12(device->GetDeviceRemovedReason(), "device");
        void* data = nullptr;
        Check12(read->Map(0, nullptr, &data), "map");
        const auto* values = static_cast<const float*>(data);
        UINT importErrors = 0, returnErrors = 0;
        for (unsigned i = 0; i < 4096 * samples; ++i) {
            const float expected = (1 + i / 4096) * .0625f + (i % 4096) / 65536.f;
            importErrors += values[i * 2] != expected;
            returnErrors += values[i * 2 + 1] != expected;
        }
        std::printf("samples=%u quality=%08x importErrors=%u returnErrors=%u total=%u\n", samples,
                    s.samples.Quality, importErrors, returnErrors, 4096 * samples);
        D3D12_RANGE range0{0, 0};
        read->Unmap(0, &range0);
        if (importErrors || returnErrors)
            throw std::runtime_error("depth sample mismatch");
    }
};
} // namespace

int main() {
    try {
        return ProjectionTest{}.Run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
