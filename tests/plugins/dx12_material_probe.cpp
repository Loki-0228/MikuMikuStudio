#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx12_material.h>
#include <mms/dx12_depth_transfer.h>
#include <mms/dx12_sampler_defaults.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <new>
#include <tuple>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
constexpr char shader[] = R"(
struct Output { float4 color : SV_Target0; float4 motion : SV_Target1; float4 outline : SV_Target2; };
Output main(float4 position : SV_Position) {
    Output o;
    o.color = float4(1, 0, 1, 1);
    o.motion = float4(0, 0, position.z, 0);
    o.outline = 0;
    return o;
}
)";
constexpr char uniformShader[] = R"(
cbuffer Palette : register(b1) { float4 color; }
struct Output { float4 color : SV_Target0; float4 motion : SV_Target1; float4 outline : SV_Target2; };
Output main(float4 position : SV_Position) {
    Output o;
    o.color = color;
    o.motion = float4(0, 0, position.z, 0);
    o.outline = 0;
    return o;
}
)";

constexpr wchar_t controlClass[] = L"MmsDx12MaterialProbeControl";
constexpr UINT setMode = WM_APP + 74;

template <class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
MmsString Text(const char* value) { return {value, std::strlen(value)}; }

#include "dx12_raster_targets_probe.inc"
#include "dx12_depth_transfer_gpu_probe.inc"
#include "dx12_sampler_defaults_gpu_probe.inc"

struct Plugin {
    RasterTargetProbe raster;
    DepthTransferGpuProbe depthTransfer;
    SamplerDefaultsProbe samplers;
    const MmsHostV1* host = nullptr;
    MmsDx12MaterialApiV1 material{};
    MmsDx12ViewportApiV1 viewport{};
    bool carrier = false;
    ComPtr<ID3DBlob> pixelShader;
    using Key = std::tuple<UINT, UINT, D3D12_CULL_MODE, D3D12_FILL_MODE, D3D12_BLEND>;
    std::map<Key, ComPtr<ID3D12PipelineState>> pipelines;
    uint64_t generation = 0;
    uint64_t lastVideo = 0;
    HWND control = nullptr;
    unsigned mode = 0;
    bool gpuProbe = false;
    bool reject = false;
    bool logged = false;

    void Log(const char* message) const { host->log(host->context, 1, Text(message)); }
};

MmsResult MMS_CALL Select(void* value, const MmsDx12MaterialDrawV1* draw,
                          ID3D12PipelineState** replacement) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (draw->h.size < sizeof(*draw) || draw->h.major != 1 || !draw->pipeline ||
        !draw->device || !draw->deviceGeneration || !draw->material.indexCount ||
        !draw->identity.modelPath || !*draw->identity.modelPath || !draw->identity.materialName)
        return MMS_E_ARGUMENT;
    if (draw->identity.materialIndex != 0) return MMS_E_NOT_FOUND;
    if (plugin.material.requestRedraw(plugin.material.context) != MMS_E_BUSY)
        return MMS_E_FAILED;
    if (plugin.generation != draw->deviceGeneration) {
        plugin.generation = draw->deviceGeneration;
        plugin.pipelines.clear();
    }
    auto desc = *draw->pipeline;
    Plugin::Key key{desc.SampleDesc.Count, desc.NumRenderTargets, desc.RasterizerState.CullMode,
                    desc.RasterizerState.FillMode, desc.BlendState.RenderTarget[0].DestBlend};
    auto& pso = plugin.pipelines[key];
    if (!pso) {
        desc.PS = {plugin.pixelShader->GetBufferPointer(), plugin.pixelShader->GetBufferSize()};
        if (FAILED(draw->device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso))))
            return MMS_E_FAILED;
    }
    if (!plugin.logged) {
        plugin.host->log(plugin.host->context, 1, Text(plugin.reject ? "DX12 material probe rejected" : "DX12 material probe selected"));
        plugin.logged = true;
    }
    return SUCCEEDED(pso.CopyTo(replacement)) && !plugin.reject ? MMS_OK : MMS_E_FAILED;
}

HRESULT CreateBuffer(ID3D12Device& device, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state,
                     ComPtr<ID3D12Resource>& resource) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = 16;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
        IID_PPV_ARGS(&resource));
}

MmsResult MMS_CALL SelectGpu(void* value, const MmsDx12MaterialDrawV1* draw,
                            ID3D12PipelineState**) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (draw->h.size != sizeof(MmsDx12MaterialDrawV1) ||
        draw->h.major != 1 || draw->h.minor != 0 ||
        !draw->pipeline || !draw->device || !draw->deviceGeneration) return MMS_E_ARGUMENT;
    const auto& request = *draw;
    const auto& program = request.program;
    if ((program.mode != MMS_DX12_GEOMETRY_OBJECT && program.mode != MMS_DX12_GEOMETRY_OBJECT_SS) ||
        (draw->material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) || draw->identity.modelSlot != 0 ||
        draw->identity.materialIndex != 0) return MMS_E_NOT_FOUND;
    if (!draw->identity.modelPath || !*draw->identity.modelPath || !draw->identity.materialName ||
        !draw->material.indexCount || !request.gpu.assetCommands || !request.gpu.submit || !request.gpu.frameSerial ||
        plugin.material.requestRedraw(plugin.material.context) != MMS_E_BUSY) return MMS_E_FAILED;

    const auto firstOnDevice = plugin.generation != draw->deviceGeneration;
    if (firstOnDevice) {
        plugin.generation = draw->deviceGeneration;
        plugin.pipelines.clear();
    }
    auto desc = *draw->pipeline;
    if (!desc.NumRenderTargets || desc.NumRenderTargets > 4) return MMS_E_FAILED;
    const Plugin::Key key{desc.SampleDesc.Count, desc.NumRenderTargets, desc.RasterizerState.CullMode,
        desc.RasterizerState.FillMode, desc.BlendState.RenderTarget[0].DestBlend};
    auto& pso = plugin.pipelines[key];
    if (!pso) {
        desc.PS = {plugin.pixelShader->GetBufferPointer(), plugin.pixelShader->GetBufferSize()};
        if (FAILED(draw->device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso)))) return MMS_E_FAILED;
    }
    MmsDx12GeometryAssetCommandsV1 assets{};
    if (request.gpu.assetCommands(program.context, &assets) != MMS_OK || !assets.commands || !assets.retain ||
        assets.frameSerial != request.gpu.frameSerial) return MMS_E_FAILED;
    ComPtr<ID3D12Resource> upload, gpu;
    if (FAILED(CreateBuffer(*draw->device, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, upload)) ||
        FAILED(CreateBuffer(*draw->device, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, gpu))) return MMS_E_FAILED;
    constexpr float gpuColor[]{1, 0, 1, 1};
    void* mapped = nullptr;
    const D3D12_RANGE noRead{0, 0};
    if (FAILED(upload->Map(0, &noRead, &mapped)) || !mapped) return MMS_E_FAILED;
    std::memcpy(mapped, gpuColor, sizeof(gpuColor));
    upload->Unmap(0, nullptr);
    if (assets.retain(assets.lifetime, upload.Get()) != MMS_OK ||
        assets.retain(assets.lifetime, gpu.Get()) != MMS_OK) return MMS_E_FAILED;
    assets.commands->CopyBufferRegion(gpu.Get(), 0, upload.Get(), 0, sizeof(gpuColor));
    D3D12_RESOURCE_BARRIER transition{};
    transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    transition.Transition = {gpu.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
        D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE};
    assets.commands->ResourceBarrier(1, &transition);

    MmsDx12GeometryCommandV1 command{};
    command.op = MMS_DX12_GEOMETRY_SCRIPT_DRAW;
    command.colorCount = desc.NumRenderTargets;
    std::copy_n(request.script.colors, command.colorCount, command.colors);
    command.depth = request.script.depth;
    command.pipeline = pso.Get();
    constexpr float cpuColor[]{0, 1, 0, 1};
    MmsDx12GeometryUniformDataV1 uniforms{};
    uniforms.pixel = cpuColor;
    uniforms.pixelBytes = sizeof(cpuColor);
    MmsDx12GeometryUniformPatchV1 patch{gpu.Get(), 0, plugin.mode == 2 ? 4u : 0u, sizeof(gpuColor)};
    MmsDx12GeometryUniformPatchesV1 patches{{nullptr, &patch}, {0, 1}};
    const auto result = request.gpu.submit(program.context, &command, &uniforms, &patches, 1);
    if (firstOnDevice) {
        char message[192]{};
        std::snprintf(message, sizeof(message), "material 1.6 probe mode=%u generation=%llu selectedModel=%u material=%u submit=%d",
            plugin.mode, static_cast<unsigned long long>(draw->deviceGeneration), draw->identity.modelSlot,
            draw->identity.materialIndex, result);
        plugin.Log(message);
    }
    return result;
}

MmsResult MMS_CALL RecordVideo(void* value, const MmsDx12ViewportFrameV1* frame) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (frame->isVideoExport && frame->deviceGeneration != plugin.lastVideo) {
        plugin.lastVideo = frame->deviceGeneration;
        char message[96]{};
        std::snprintf(message, sizeof(message), "material probe native video generation=%llu mode=%u",
            static_cast<unsigned long long>(frame->deviceGeneration), plugin.mode);
        plugin.Log(message);
    }
    return MMS_OK;
}

MmsResult MMS_CALL SelectExtended(void* value, const MmsDx12MaterialDrawV1* draw, ID3D12PipelineState**) {
    auto& plugin = *static_cast<Plugin*>(value);
    const bool legacy = plugin.mode == 1;
    if (draw->h.size != sizeof(MmsDx12MaterialDrawV1) || draw->h.minor != 0) {
        plugin.Log("extended script probe got the wrong material payload");
        return MMS_E_FAILED;
    }
    if (draw->program.mode != MMS_DX12_GEOMETRY_OBJECT &&
        draw->program.mode != MMS_DX12_GEOMETRY_OBJECT_SS) return MMS_E_NOT_FOUND;
    const auto context = draw->program.context;
    MmsDx12GeometryCommandV1 clear{};
    clear.op = MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR;
    clear.colorCount = 1;
    clear.colors[0] = draw->script.colors[0];
    clear.color[3] = 1;
    constexpr uint32_t count = 259;
    std::vector<MmsDx12GeometryCommandV1> commands(count, clear);
    if (draw->script.submit(context, commands.data(), count) != MMS_E_ARGUMENT ||
        draw->gpu.submit(context, commands.data(), nullptr, nullptr, count) != MMS_E_ARGUMENT) return MMS_E_FAILED;
    if (legacy) {
        clear.color[0] = 1;
        if (draw->script.submit(context, &clear, 1) != MMS_OK) return MMS_E_FAILED;
    } else {
        const auto submit = draw->submitExtended;
        if (!submit) return MMS_E_FAILED;
        commands.back().colorCount = 0;
        if (submit(context, commands.data(), nullptr, nullptr, count) != MMS_E_ARGUMENT) return MMS_E_FAILED;
        commands.back().colorCount = 1;
        if (!plugin.logged) {
            constexpr uint32_t groups = D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE / MMS_DX12_GEOMETRY_SAMPLERS + 1;
            ComPtr<ID3D12PipelineState> pipeline;
            if (FAILED(draw->device->CreateGraphicsPipelineState(draw->pipeline, IID_PPV_ARGS(&pipeline)))) return MMS_E_FAILED;
            auto action = clear;
            action.op = MMS_DX12_GEOMETRY_SCRIPT_DRAW;
            action.pipeline = pipeline.Get();
            std::vector<MmsDx12GeometryCommandV1> draws(groups, action);
            std::vector<D3D12_SAMPLER_DESC> samplers(groups);
            std::vector<MmsDx12GeometryUniformDataV1> uniforms(groups);
            for (uint32_t i = 0; i < groups; ++i) {
                auto& sampler = samplers[i];
                sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
                sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                sampler.MaxAnisotropy = 1;
                sampler.MinLOD = i / 32.f;
                sampler.MaxLOD = 16.f;
                uniforms[i].samplerMasks[1] = 1;
                uniforms[i].samplers[1] = &sampler;
            }
            if (submit(context, draws.data(), uniforms.data(), nullptr, groups) != MMS_E_MEMORY) return MMS_E_FAILED;
        }
        commands.back().color[1] = 1;
        if (submit(context, commands.data(), nullptr, nullptr, count) != MMS_OK ||
            draw->script.submit(context, &clear, 1) != MMS_E_BUSY ||
            submit(context, nullptr, nullptr, nullptr, 0) != MMS_E_BUSY) return MMS_E_FAILED;
    }
    if (!plugin.logged) {
        plugin.Log(legacy ? "retained 1.12 payload and 256-command limit" :
            "extended script accepted 259 commands after invalid tail; second submissions rejected");
        plugin.logged = true;
    }
    return MMS_OK;
}

MmsResult MMS_CALL SelectPointMip(void* value, const MmsDx12MaterialDrawV1* draw, ID3D12PipelineState**) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (plugin.logged || !draw->submitExtended ||
        (draw->program.mode != MMS_DX12_GEOMETRY_OBJECT && draw->program.mode != MMS_DX12_GEOMETRY_OBJECT_SS))
        return MMS_E_NOT_FOUND;
    D3D12_FEATURE_DATA_D3D12_OPTIONS19 caps{};
    const bool available = SUCCEEDED(draw->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS19, &caps,
        sizeof(caps))) && caps.AnisoFilterWithPointMipSupported;
    ComPtr<ID3D12PipelineState> pipeline;
    if (FAILED(draw->device->CreateGraphicsPipelineState(draw->pipeline,IID_PPV_ARGS(&pipeline)))) return MMS_E_FAILED;
    MmsDx12GeometryCommandV1 action{};
    action.op = MMS_DX12_GEOMETRY_SCRIPT_DRAW;
    action.pipeline = pipeline.Get();
    action.colorCount = draw->pipeline->NumRenderTargets;
    if (action.colorCount > std::size(action.colors)) return MMS_E_FAILED;
    std::copy_n(draw->script.colors,action.colorCount,action.colors);
    action.depth = draw->script.depth;
    D3D12_SAMPLER_DESC sampler{};
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 8;
    sampler.MaxLOD = 16;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    MmsDx12GeometryUniformDataV1 uniforms{};
    uniforms.samplerMasks[1] = 1;
    uniforms.samplers[1] = &sampler;
    const auto submit = [&](D3D12_FILTER filter) {
        sampler.Filter = filter;
        return draw->submitExtended(draw->program.context,&action,&uniforms,nullptr,1);
    };
    const auto references = [&] {
        pipeline->AddRef();
        return pipeline->Release();
    };
    const auto baseline = references();
    if (submit(static_cast<D3D12_FILTER>(0x56)) != MMS_E_ARGUMENT ||
        submit(D3D12_FILTER_COMPARISON_ANISOTROPIC) != MMS_E_ARGUMENT) return MMS_E_FAILED;
    if (references() != baseline) return MMS_E_FAILED;
    const bool expect = available && !plugin.reject;
    const auto result = submit(D3D12_FILTER_MIN_MAG_ANISOTROPIC_MIP_POINT);
    if (result != (expect ? MMS_OK : MMS_E_ARGUMENT)) return MMS_E_FAILED;
    if (!expect && submit(D3D12_FILTER_ANISOTROPIC) != MMS_OK) return MMS_E_FAILED;
    const auto retained = references();
    if (!plugin.reject && retained != baseline + 1) return MMS_E_FAILED;
    if (submit(D3D12_FILTER_ANISOTROPIC) != MMS_E_BUSY) return MMS_E_FAILED;
    char message[120]{};
    std::snprintf(message,sizeof(message),"point-mip geometry PASS OPTIONS19=%d accepted=%d reserved rejected",available,expect);
    plugin.Log(message);
    std::snprintf(message,sizeof(message),"geometry script PSO references before=%lu after=%lu",baseline,retained);
    plugin.Log(message);
    plugin.logged = true;
    return MMS_OK;
}

MmsResult MMS_CALL SelectOffscreen(void*, const MmsDx12OffscreenDrawV1* draw, ID3D12PipelineState**) {
    if (draw->h.minor != 0 || draw->h.size != sizeof(MmsDx12OffscreenDrawV1))
        return MMS_E_FAILED;
    if (draw->program.mode != MMS_DX12_GEOMETRY_OBJECT &&
        draw->program.mode != MMS_DX12_GEOMETRY_OBJECT_SS) return MMS_E_NOT_FOUND;
    MmsDx12GeometryCommandV1 clear{};
    clear.op = MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR;
    clear.colorCount = 1;
    clear.colors[0] = draw->script.colors[0];
    clear.color[3] = 1;
    std::vector<MmsDx12GeometryCommandV1> commands(259, clear);
    commands.back().color[2] = 1;
    return draw->submitExtended(draw->program.context, commands.data(), nullptr, nullptr,
                                static_cast<uint32_t>(commands.size()));
}

MmsResult MMS_CALL ReplayExtended(void* value, const MmsDx12ViewportFrameV1* frame) {
    auto& plugin = *static_cast<Plugin*>(value);
    MmsDx12SceneStateV1 state{};
    if (!frame->recordOffscreen || plugin.viewport.readSceneState(plugin.viewport.context, frame, &state) != MMS_OK) return MMS_E_FAILED;
    MmsDx12OffscreenPassV1 pass{};
    pass.h = Header<MmsDx12OffscreenPassV1>();
    pass.width = state.color.width;
    pass.height = state.color.height;
    pass.colorFormat = state.color.format;
    pass.depthFormat = state.depth.format;
    pass.color = state.color.view;
    pass.depth = state.depth.view;
    pass.select = SelectOffscreen;
    pass.flags = MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS | (plugin.carrier ? MMS_DX12_OFFSCREEN_PASS_CARRIER : 0u);
    pass.targets.h = Header<MmsDx12SceneTargetsV1>();
    pass.targets.colorCount = 1;
    pass.targets.colors[0] = state.color;
    pass.targets.depth = state.depth;
    pass.clearDepth = 1;
    pass.objectKind = MMS_DX12_OBJECT_ACCESSORY;
    pass.objectSlot = 0;
    return frame->recordOffscreen(frame->offscreen, &pass);
}

void MMS_CALL RetireVideo(void* value, uint64_t generation) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (generation == plugin.generation) {
        plugin.pipelines.clear();
        plugin.generation = 0;
    }
}

LRESULT CALLBACK ControlProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    } else if (message == setMode) {
        if (wParam > 2) return MMS_E_ARGUMENT;
        auto& plugin = *reinterpret_cast<Plugin*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        const auto result = plugin.material.setSelector(plugin.material.context,
            wParam ? SelectGpu : nullptr, wParam ? &plugin : nullptr);
        if (result != MMS_OK) return result;
        plugin.mode = static_cast<unsigned>(wParam);
        return plugin.material.requestRedraw(plugin.material.context);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

MmsResult StartGpuProbe(Plugin& plugin) {
    const auto* host = plugin.host;
    if (host->queryService(host->context, Text(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(plugin.viewport), &plugin.viewport) != MMS_OK)
        return MMS_E_UNSUPPORTED;
    auto result = plugin.viewport.setVideoExportEnabled(plugin.viewport.context, 1);
    if (result != MMS_OK) return result;
    result = plugin.viewport.setCallbacks(plugin.viewport.context, RecordVideo, RetireVideo, &plugin);
    if (result != MMS_OK) return result;
    const auto module = GetModuleHandleW(nullptr);
    WNDCLASSW control{};
    control.lpfnWndProc = ControlProc;
    control.hInstance = module;
    control.lpszClassName = controlClass;
    if (!RegisterClassW(&control)) return MMS_E_FAILED;
    plugin.control = CreateWindowExW(0, controlClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, module, &plugin);
    if (!plugin.control) {
        UnregisterClassW(controlClass, module);
        return MMS_E_FAILED;
    }
    plugin.Log("material GPU probe ready");
    return MMS_OK;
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
    wchar_t version[16]{};
    if (GetEnvironmentVariableW(L"MMS_TEST_DX12_POINT_MIP_PROBE", version, 16)) {
        plugin.reject = wcscmp(version,L"legacy")==0;
        return plugin.material.setSelector(plugin.material.context, SelectPointMip, &plugin);
    }
    if (GetEnvironmentVariableW(L"MMS_TEST_DX12_SAMPLER_DEFAULTS_PROBE", version, 16))
        return plugin.samplers.Start(*plugin.host, wcscmp(version, L"absent") == 0);
    if (GetEnvironmentVariableW(L"MMS_TEST_DX12_DEPTH_TRANSFER_PROBE", version, 16))
        return plugin.depthTransfer.Start(*plugin.host, wcscmp(version, L"absent") == 0);
    if (GetEnvironmentVariableW(L"MMS_TEST_DX12_RASTER_TARGETS", version, 16))
        return plugin.raster.Start(*plugin.host, plugin.material, version);
    if (GetEnvironmentVariableW(L"MMS_TEST_DX12_EXTENDED_SCRIPT", version, 16)) {
        plugin.mode = wcscmp(version, L"legacy") == 0 ? 1 : 2;
        if (plugin.host->queryService(plugin.host->context, Text(MMS_DX12_VIEWPORT_SERVICE), 1,
                0, sizeof(plugin.viewport), &plugin.viewport) != MMS_OK)
            return MMS_E_FAILED;
        if (wcscmp(version, L"offscreen") == 0 || wcscmp(version, L"carrier") == 0) {
            plugin.carrier = wcscmp(version, L"carrier") == 0;
            if (plugin.viewport.setCallbacks(plugin.viewport.context, RecordVideo, RetireVideo, &plugin) != MMS_OK) return MMS_E_FAILED;
            if (plugin.carrier && plugin.viewport.setObjectCarrierFilter(plugin.viewport.context,
                [](void*, const wchar_t*, const MmsDx12SceneObjectV1* objects, uint32_t count, uint8_t* consumed) -> MmsResult {
                    for (uint32_t i = 0; i < count; ++i)
                        if (objects[i].kind == MMS_DX12_OBJECT_ACCESSORY && objects[i].slot == 0)
                            consumed[i] = MMS_DX12_CARRIER_CONSUME | MMS_DX12_CARRIER_KEEP_GEOMETRY;
                    return MMS_OK;
                }, &plugin) != MMS_OK) return MMS_E_FAILED;
            return plugin.viewport.setPreprocess(plugin.viewport.context, ReplayExtended, &plugin);
        }
        return plugin.material.setSelector(plugin.material.context, SelectExtended, &plugin);
    }
    plugin.reject = GetEnvironmentVariableW(L"MMS_TEST_DX12_MATERIAL_REJECT", nullptr, 0) != 0;
    plugin.gpuProbe = GetEnvironmentVariableW(L"MMS_TEST_DX12_MATERIAL_GPU", nullptr, 0) != 0;
    const char* source = plugin.gpuProbe ? uniformShader : shader;
    if (FAILED(D3DCompile(source, std::strlen(source), "material probe", nullptr, nullptr,
                          "main", "ps_5_1", 0, 0, &plugin.pixelShader, nullptr))) return MMS_E_FAILED;
    if (plugin.gpuProbe) return StartGpuProbe(plugin);
    return plugin.material.setSelector(plugin.material.context, Select, &plugin);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* value) {
    auto& plugin = *static_cast<Plugin*>(value);
    if (plugin.control) {
        DestroyWindow(plugin.control);
        plugin.control = nullptr;
        UnregisterClassW(controlClass, GetModuleHandleW(nullptr));
    }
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
