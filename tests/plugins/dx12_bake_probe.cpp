#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx12_material.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <tuple>

namespace {
using Microsoft::WRL::ComPtr;

constexpr char kDeformVs[] = R"(
struct Vertex {
    float3 position, normal;
    float2 uv;
    float4 additionalUv[4];
    float3 edgePosition;
    uint edgeColor;
};
StructuredBuffer<Vertex> vertices : register(t0);
cbuffer Draw : register(b0) {
    row_major float4x4 worldViewProjection : packoffset(c0);
};
float4 DeformVS(uint index : SV_VertexID) : SV_Position {
    float3 p = vertices[index].position + float3(3.0, 1.5, 0.0);
    return mul(float4(p, 1.0), worldViewProjection);
}
)";

constexpr char kColorPs[] = R"(
struct Output { float4 color : SV_Target0; float4 motion : SV_Target1; float4 outline : SV_Target2; };
Output ColorPS(float4 position : SV_Position) {
    Output o;
    o.color = float4(0.2, 0.8, 0.4, 1.0);
    o.motion = float4(0, 0, position.z, 0);
    o.outline = 0;
    return o;
}
)";

std::atomic<uint32_t> gSelectCalls{0};

template <class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
MmsString Text(const char* value) { return {value, std::strlen(value)}; }

std::string CurrentMode() {
    char buffer[64]{};
    const DWORD n = GetEnvironmentVariableA("MMS_DX12_BAKE_PROBE_MODE", buffer, sizeof(buffer));
    return n && n < sizeof(buffer) ? std::string(buffer, n) : std::string("ps_only");
}

struct Plugin {
    const MmsHostV1* host = nullptr;
    MmsDx12MaterialApiV1 material{};
    ComPtr<ID3DBlob> deformVs;
    ComPtr<ID3DBlob> colorPs;
    uint64_t generation = 0;
    using Key = std::tuple<std::string, UINT, UINT, UINT, DXGI_FORMAT, DXGI_FORMAT,
                           D3D12_CULL_MODE, D3D12_FILL_MODE, D3D12_BLEND>;
    std::map<Key, ComPtr<ID3D12PipelineState>> pipelines;
};

MmsResult MMS_CALL Select(void* value, const MmsDx12MaterialDrawV1* draw,
                          ID3D12PipelineState** replacement) {
    if (!value || !draw || !replacement) return MMS_E_ARGUMENT;
    *replacement = nullptr;
    if (draw->program.mode != MMS_DX12_GEOMETRY_OBJECT &&
        draw->program.mode != MMS_DX12_GEOMETRY_OBJECT_SS)
        return MMS_E_NOT_FOUND;

    auto& plugin = *static_cast<Plugin*>(value);
    if (plugin.generation != draw->deviceGeneration) {
        plugin.generation = draw->deviceGeneration;
        plugin.pipelines.clear();
    }
    const std::string mode = CurrentMode();
    if (mode == "none") return MMS_E_NOT_FOUND;
    gSelectCalls.fetch_add(1, std::memory_order_relaxed);
    if (mode == "hide") {
        return draw->program.submit ? draw->program.submit(draw->program.context, nullptr, 0) : MMS_E_NOT_FOUND;
    }
    if (mode == "reject_so" && draw->pipeline->StreamOutput.NumEntries != 0) {
        return MMS_E_NOT_FOUND;
    }

    auto desc = *draw->pipeline;
    if (mode == "strip_so") desc.StreamOutput = {};
    if (mode == "vs_deform" || mode == "reject_so" || mode == "strip_so") {
        desc.VS = {plugin.deformVs->GetBufferPointer(), plugin.deformVs->GetBufferSize()};
    }
    desc.PS = {plugin.colorPs->GetBufferPointer(), plugin.colorPs->GetBufferSize()};

    const Plugin::Key key{mode, desc.StreamOutput.NumEntries, desc.SampleDesc.Count,
                          desc.NumRenderTargets, desc.RTVFormats[0], desc.DSVFormat,
                          desc.RasterizerState.CullMode, desc.RasterizerState.FillMode,
                          desc.BlendState.RenderTarget[0].DestBlend};
    auto& pso = plugin.pipelines[key];
    if (!pso) {
        if (FAILED(draw->device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso))))
            return MMS_E_FAILED;
    }
    return SUCCEEDED(pso.CopyTo(replacement)) ? MMS_OK : MMS_E_FAILED;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** output) {
    *output = nullptr;
    auto* plugin = new (std::nothrow) Plugin;
    if (!plugin) return MMS_E_MEMORY;
    plugin->host = host;
    const auto result = host->queryService(host->context, Text(MMS_DX12_MATERIAL_SERVICE), 1, 0,
                                           sizeof(plugin->material), &plugin->material);
    if (result != MMS_OK) { delete plugin; return result; }
    *output = plugin;
    return MMS_OK;
}

MmsResult MMS_CALL Start(void* value) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (FAILED(D3DCompile(kDeformVs, std::strlen(kDeformVs), "dx12_bake_probe_vs", nullptr, nullptr,
                          "DeformVS", "vs_5_0", D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, 0, &plugin.deformVs, nullptr)))
        return MMS_E_FAILED;
    if (FAILED(D3DCompile(kColorPs, std::strlen(kColorPs), "dx12_bake_probe_ps", nullptr, nullptr,
                          "ColorPS", "ps_5_0", 0, 0, &plugin.colorPs, nullptr)))
        return MMS_E_FAILED;
    return plugin.material.setSelector(plugin.material.context, Select, &plugin);
}

void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* value) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (plugin.material.setSelector) plugin.material.setSelector(plugin.material.context, nullptr, nullptr);
    return MMS_OK;
}
void MMS_CALL Destroy(void* value) { delete static_cast<Plugin*>(value); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out) || major != 1 || minor) return MMS_E_VERSION;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}

extern "C" uint32_t MMS_CALL MmsDx12BakeProbeSelectCount(int reset) {
    return reset ? gSelectCalls.exchange(0, std::memory_order_relaxed)
                 : gSelectCalls.load(std::memory_order_relaxed);
}
